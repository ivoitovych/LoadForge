# Journal fragment 45 — `selftest` reads the cache-line size

**Written:** 2026-12-17 15:00 UTC
**Work item:** the question left open in `docs/journal/34e-selftest.md` ("Cache-line size"); the research page `docs/research/selftest-cache-line-size-2026-12-17-0418-UTC.md`, option E.
**Branch:** `feature/selftest-cache-line`, from `main`.
**Change:** `src/main/selftest_command.{hpp,cpp}`, `tests/unit/main/selftest_command_test.cpp`, `tests/unit/controller/machine_tree.hpp` (an accessor for the root), `README.md`, ROADMAP.

## What is done

- `selftest` takes the machine's topology snapshot (`machine_line_bytes`, best effort) and the size `stress` would use (`line_bytes_of`, already shared through `main/cli.hpp`). A known size goes into every check's `WorkloadArgs::line_bytes`; otherwise 64 is used.
- One line above the checks says which: `cache line: N bytes (from the topology)` or `cache line: 64 bytes (assumed: this machine reports none; \`loadforge stress\` would refuse)`.
- The exit code is as before: 0, 8, 1, 2. A snapshot that fails, or a machine that reports no size, is the assumed case and not a failure; it keeps 34e's reason (a container where `stress` would refuse can still be self-tested).
- `--selftest-digest` does not use the value (no change).

## Decisions

### D1. The line is always printed, not only when assumed

The brief puts the note in the verdict text only when assumed. A line that says what was used on every machine lets a record of a run (a pasted selftest) show the size beside its results, which the hardware validation needs for the machines that report 128 or 256; one extra line costs nothing.

### D2. `machine_line_bytes` takes the sysfs root

So a test can point it at a tree of its own (`MachineTree`), including one with no cache directories and one that does not exist, the three outcomes the brief lists. `selftest_command` passes the real root.

## Not done

- The experiment of the page (`cat .../coherency_line_size` on each machine to be validated, with `selftest` and a short `stress`), which only the owner's machines can settle.
