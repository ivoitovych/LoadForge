# Journal fragment 36 — the weekly mutation sweep, verification module

**Written:** 2026-12-17
**Change:** tests under `tests/unit/verification` and `tests/oracle/verification`; `tools/mutation-allowlist.txt`. No source under `src/` changed: no mutant in these shards exposed dead or wrong code.
**Evidence:** the logs of the sweep of 2026-12-14 (48 surviving mutants in 14 shards of `verification`), and a local replay of each shard with Mull 0.34.2 (`mull-runner-18`, LLVM 18, the pinned release): one build with the Mull plugin over `src/verification/`, one `tools/mutation-gate.py` run per shard with that shard's scope and the shard's own test programs (`tools/mutation-shard.py unit-targets`).

## What was missing, by kind

**1. A boundary asserted from one side only (nine mutants, `<=` against `<`).** The oracles' tolerance tests breach the bound at (1 + 2^-20) T and hold it at (1 - 2^-20) T, the specification's own pair, and so never ask what happens at T. A comparison `residual <= T` written `residual < T` passes both. Where the exact residual can be made exactly T the tests now hold it there: stencil, fft (bin) and particles by an input whose exact result is zero (so the residual is the output entry itself), the floor `kMinTolerance` for a particle with no neighbour; the record codec's text limit by a field of exactly 1024 bytes; compression's block length by exactly `compress_bound`. The same reading applies to a count (`size > limit`) and to a name table's first entry of the second half (`element < kMatrixEntries` for B[0][0]).

**2. A sample that is a function of the index, tested only as a function.** `sampled_particles`, `sampled_bins` and `sampled_cell` were tested for being sorted, distinct, repeatable and spread. Replace `mix(i) % span` by `mix(i) / span`, or a `+` by a `-` in the stride, and every one of those still holds: it is another function of the index. The consequence is real, though: the sample says which particles, bins and cells a failure can be found among, so a change to it changes verdicts. Each is now pinned for three indices by values worked out apart from the code (the formula in the specification's words, in Python, with the splitmix64 finaliser).

**3. An oracle reading past its evidence.** A loop bound one too far reads one element beyond the unit (stencil `cell <= n*n`, particles `e <= 3n`, `other <= n` in the direct sum). The evidence is a span; the buffer behind it may hold more. The tests now give a span over a longer buffer whose next double would refuse the unit (outside the box, above 1) or add a neighbour, and require the verdict of the shorter evidence. For the stencil's window loader, whose extra read is only into a padding that nothing uses, the value cannot tell, so the test places the grid before an unreadable page (`mmap` + `PROT_NONE`, in the test) and a read of one cell more is a signal.

**4. The aligned start of a mapping, and the slot stride of an input.** The slice runner finds the line inside its one line of slack: `(start + line - 1) & ~(line - 1)`. Written with `+ 1`, a page-aligned start loses one line of slack and every address shifts by a line, and the tests, which check only that addresses are line-aligned and that the output slots are one stride apart, cannot tell. The new test shows each unit's input and output to the oracle through a scripted answer and requires the first input at the page-aligned start and the slots of both one stride apart. `slot * input_stride` as `slot / input_stride` is the input counterpart of a test that existed for the outputs only.

**5. A scratch size nobody gave to a workload that wanted one.** `record_golden` hands the workload `scratch_bytes * threads`. The golden mock had no scratch (plan field 0), and 0 * n = 0 / n. The mock now takes a scratch size and remembers what `compute` was given.

**6. A parser that reads one byte past a view.** `golden::Parser::keyed` tests `line[key.size()] != ' '` after `line.size() <= key.size()`. With `<` for `<=` the bare key at the end of the text reads the byte after the view. A view cut from a longer text, whose next byte is the space, shows it.

**7. The rounding steps of a derived multiplier.** `residual::tolerance` rounds K = 2g/(1-g) up by eight units in the last place; a ninth was accepted by every test because the bound test allows 24 u. At magnitude 1 and no products the result is K itself, so eight steps are read off it.

## Allowlisted, with the derivation in the file

Nineteen entries, each a mutant that changes no value. They are of five kinds: a loop bound whose extra pass is overwritten or is padding (`control_state.cpp:34`, the stencil sweep, the graph oracle's two); a comparison whose two sides agree at the one point they differ (`crc64`, stencil lines 55 and 56, fft 44, sparse 115 and 41, `slice_runner` 57, particles 86, monte_carlo 84); an extra pass that repeats a pass already made (monte_carlo 51, 59:68 — `sampled_batch(index, 4)` is `sampled_batch(index, 0)` modulo 64 batches); a read that lands on a fixed value the checks before it required (sparse 63); and an unreachable candidate in a loop over copies (`control_state.cpp:165`). Two of them need the reader's care, because the mutant is undefined behaviour and not merely redundant: `control_state.cpp:34` shifts by 64 and the graph pair read or write one element past an array into the next member. What makes them equivalent is that nothing that is read afterwards depends on what was written; if the layouts of `Scratch` or `Bytes` change, they are to be revisited.

## Not killed, and why (see the report; options recorded here)

Where the exact residual cannot be made equal to the tolerance, `residual <= T` against `<` cannot be told apart by an input:

* `fft_oracle.cpp:149` (Parseval). The residual is a difference of two doubles near 64 a, a multiple of 2^-46 for the impulse; T = 64 a F (1 + 2^-36) is 8247.000000128 steps for radix 2 (8292.0000001 for radix 4), off the grid by 1.3e-7 of a step. Tried: bisection over the one perturbed bin, in the last bin and in an early one: the residual goes from 8246 to 8248 steps and never lands on T.
* `sparse_oracle.cpp:170` and `:178`, `monte_carlo_oracle.cpp:59:22`, `adaptive_mesh/oracle.cpp:203`. The same kind: a tolerance that is a product of rounded factors is not on the residual's grid (monte_carlo: T = r 2^-38, a multiple of ulp(r) only for r with 38 trailing zero bits in its mantissa; adaptive_mesh: `((g c')/(1-g)) * slack`).

Options: (a) allowlist them as not reachable, with the grid argument; (b) a testability change, `within_tolerance(residual, limit)` exposed by each oracle's header and tested at the boundary directly. (b) kills them honestly and costs one small function per oracle; (a) excuses a mutant that is not equivalent, only unreachable by inputs. Chosen for this branch: neither yet; they are left open and listed in the report, because (b) changes sources and the manager may want one decision for all five. Recommendation: (b).

Also open: `graph_oracle.cpp:33` (`byte <= 8` in `store_double`): the extra store lands in the first byte of the next double, which is stored next, except after the last one, where it writes one byte past `Scratch::expected`, the last member. A test that places a `Scratch` flush against an unreadable page and calls `compute_expected_output` would kill it, in the manner of the stencil's.

## Traps

* Mull compiles a mutant into every binary that links the file, and `tools/mutation-gate.py` takes the union of kills over the unit's test programs, so a test in `tests/fault_injection` or `tests/oracle` kills a mutant of `src/verification/oracle/...` as well as one in `tests/unit`. A replay of one shard has to build all of them (`unit-targets`).
* `mull-runner` needs its `--report-dir` to exist; its error is the last line after the progress bar.
* A sampled-bins style test written against a rule worked out from the code is the code again. The three rows pinned here were computed in Python from the formula as the header states it, not read from a run.
* Exact equality on a floating-point residual is reachable only when the expected value is exactly representable (zero, one): the tests use an impulse or an empty neighbourhood for that reason.
