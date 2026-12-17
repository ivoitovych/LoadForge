# Research: should `selftest` read the cache-line size

**Written:** 2026-12-17 04:18 UTC
**Tree:** `origin/main` at `b2c0fb7`.
**Question owner:** `docs/journal/34e-selftest.md` ("Cache-line size: the check uses 64 and does not read the topology ... Open if the owner wants it read"), ROADMAP "Standing items".
**Status:** research. Nothing in `src/` or `tests/` was changed. `docs/research/` is the place for such pages (CONTRIBUTING and ADR 0001 name none).

## 1. The question as it stands in the tree

`selftest` builds `worker::WorkloadArgs` without setting `line_bytes` (`src/main/selftest_command.cpp:136-150`),
so the field keeps its default of 64 (`src/worker/entry.hpp:98`). `stress` does the opposite: it computes the
machine's line size from the topology, the largest `coherency_line_size` of any cache
(`line_bytes_of`, `src/main/cli.cpp:454-461`, used at `cli.cpp:961`), and **refuses to start** when none reports
one: "the machine's cache-line size is not known ... refusing to assume one" (`src/controller/plan.cpp:122`;
the test `cli_test.cpp:786` states "the topology's, never an assumed 64").

Every other 64 in the tree is a default that is overwritten by a run (`verification/runner.hpp:307`,
`checksum/compare.hpp:80`, `record.hpp:370`, `worker/entry.hpp:98`). So `selftest` is the one command that runs
the verified path with an assumed size.

## 2. Evidence

### 2.1 What the line size is used for

| Use | Where | Effect of a wrong value |
|---|---|---|
| layout of the working set: each slot's input and output rounded up to the line, the mapping padded by one line | `verification/integrity/layout.cpp:53-80` | slots are packed on a different stride; with one thread no sharing is created or removed. With several threads a smaller assumed line than the real one could place two threads' slots in one real line (false sharing): speed changes, not correctness |
| alignment of each slot's start | `integrity/slice_runner.cpp:121` | as above |
| the line size recorded in the control words and in every error record | `slice_runner.cpp:462`, `record/codec.cpp:107` | the record says "64-byte cache lines" (`record/render.cpp:144`) |
| classification of a failing record: single bit, multi-bit in a word, within a cache line, across cache lines | `record.hpp:267-278` | a flipped pair of bits 64 bytes apart is "across lines" with 64 and "within a line" with 128. **Only the words change.** |
| the golden digest of `--selftest-digest` | `src/verification/golden/golden.cpp`: no use of `line_bytes` (searched) | none |

A **passing** selftest has no failing record and no classification; its pass or fail does not depend on the
value. A **failing** selftest prints the first lines of a record on the check's line and the whole record
under `--verbose`; there the classification could be wrong on a machine whose lines are not 64 bytes.

### 2.2 Which machines differ

| Machine | Line size | Evidence |
|---|---|---|
| this VM (x86-64, four cache indexes) | 64 in all four (`coherency_line_size` read for index0 to index3) | measured |
| x86-64 in general | 64 (Intel and AMD cores); some parts fetch 128 bytes as a pair of lines | general knowledge, not checked in a source |
| Apple M-series, IBM POWER, IBM Z, Fujitsu A64FX | 128 or 256 | general knowledge, not checked in a source |
| arm64 with firmware or a kernel that publishes no cache attributes | the file is absent; `line_bytes` is `std::nullopt` (`topology/cache.cpp:54-60,184`: "absent is a reading, not a failure"); `stress` refuses; `selftest` today runs | `cache.cpp`; the tests of the topology |

The project's own documents name ARM64 as the machine the owner will validate on
(`docs/journal/34-release-1-0.md:54`: "ARM64 is the comparison that matters"). Whether the owner's ARM64
machines publish the file is **not determined**; the experiment is
`cat /sys/devices/system/cpu/cpu0/cache/index*/coherency_line_size` on each.

### 2.3 What topology code already reads

`topology/cache.cpp` reads `coherency_line_size` per cache index into `Cache::line_bytes`
(`std::optional<std::uint32_t>`), and `stress` reduces them with `line_bytes_of`. A failure to read
anything other than absence is a failure with a name (`read_optional_count`). `selftest` does not call the
topology at all today; 34e's reason: "reading /sys would make the command fail on a container where stress itself would refuse".

### 2.4 What goes wrong when it is wrong

| Case | What the user sees today |
|---|---|
| a machine with a 64-byte line | nothing wrong |
| a machine with 128 or 256 and a passing selftest | a pass: correct, but it says nothing about whether `stress` can start there |
| the same, failing | classification words may be off (above); the record says "64-byte cache lines", which is false |
| a machine that publishes no line size | selftest passes, `stress` refuses at once with the reason: the user learns it at the first `stress`, not before. A selftest that told them would be the better order |

## 3. Options

| # | Option | Cost | Breaks | Reversible | Forecloses |
|---|---|---|---|---|---|
| A | Do nothing | none | the three cases above | yes | nothing |
| B | Read the topology best effort; use its size when known, 64 labelled "assumed" otherwise; never fail because of it | topology snapshot in `selftest` (a few ms), one output line | nothing: a topology read failure does not change the exit code | yes | nothing |
| C | Read it, and refuse when unknown (as `stress`) | same | the 34e reason: a selftest on a container where `stress` would refuse now fails; "not trustworthy for a hardware verdict" means something different | yes | running `selftest` on those machines |
| D | A `--line-size N` option that overrides | small | none | yes | adds a public option nobody asked for |
| E | B, plus a check line "cache line: 64 bytes (from cache index3)" or "assumed, the machine does not report one: stress would refuse" | B + a line | none | yes | nothing |

## 4. Conclusion

**Moderate: E.** It keeps 34e's reason (the command does not fail where `stress` would refuse), removes the
fabricated fact from a failing record (the record carries the real size when known) and gives the user the one piece of
news that matters, that `stress` will refuse, before they start it. It costs a topology read and one line.
C is rejected on 34e's own ground. D is not needed. A is safe: the effect of the assumption is on wording only,
and a passing selftest is unchanged (§2.1); that is why the strength is moderate, not strong: the harm of A is small.

**What stays with the owner:** whether the extra line is wanted (a preference); and which of their machines
report what, which only their hardware settles. The experiment: on each machine to be validated run
`cat /sys/devices/system/cpu/cpu0/cache/index*/coherency_line_size`, then `loadforge selftest` and
`loadforge stress --test sort --duration 2s`, and record the three results together (item 44's scripts should
capture them; see §5).

## 5. Implementation brief

1. `src/main/selftest_command.cpp`: before the checks, take the topology snapshot the way `stress` does (the code
   that builds `snapshot` at the start of the stress path in `cli.cpp`; reuse it, do not read `/sys` by hand) and call
   `line_bytes_of` (move it from `cli.cpp:454` to a header both include, e.g. `src/main/machine.hpp`). A failure of the
   snapshot or a size of 0 gives `line_bytes = 64` and the note "cache line: 64 bytes (assumed: this machine reports none; `loadforge stress` would refuse)".
   A known size gives "cache line: N bytes (from the topology)". Set `args.line_bytes` in `oracle_check` (line 136-150) and
   any other `WorkloadArgs` or `RunnerSetup` the file builds.
2. The exit code does not change: 0, 8, 1, 2 as in 34e. The note goes above the first check line and into the
   verdict text only when assumed.
3. `--selftest-digest` stays as it is (it does not use the value).
4. Tests: `tests/unit/main/selftest_command_test.cpp` (find the existing selftest tests): a fake filesystem with 128-byte lines → the line says 128 and
   the workloads receive 128; a fake with no `coherency_line_size` → "assumed", still exit 0; a topology failure → "assumed", still exit 0.
5. Documents: `docs/journal/34e-selftest.md` (the bullet "Cache-line size" gets a pointer to a fragment), the README selftest
   paragraph, ROADMAP item 43; no schema change.
6. For item 44 (hardware validation): record `coherency_line_size` for every cache index with each machine's results.
