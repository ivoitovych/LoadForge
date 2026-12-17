# Journal fragment 42 — the weekly mutation sweep: statistics, platform, primitives, worker, workloads

**Written:** 2026-12-17
**Change:** tests under `tests/unit`, behaviour-preserving rewrites in `src/` (below), and four entries in `tools/mutation-allowlist.txt`, all in `workloads/particles`. Shards covered: `statistics` (2 survivors), `platform-isa` (1), `primitives-atomic` (2), `primitives-simd` (1), `worker-executor` (1), `workloads-particles` (32), `workloads-dense_linear` (5), `workloads-compression` (2), `workloads-monte_carlo` (1). No mutant exposed dead or wrong code.
**Evidence:** the logs of the sweep of 2026-12-14, and a local replay of each shard with Mull 0.34.2: one `tools/mutation-gate.py` run per shard with its scope and the shard's own test programs. The workload shards ran with `--test-arg=--gtest_fail_fast`. After the last change each shard ends with 0 unexplained and 0 stale; the particles shard with 4 allowed.

## The pattern in particles (32 survivors)

Twenty-two of the thirty-two were in `spec.hpp`: the constants of the error bound (gamma, E, T_pc). A change to one operator of them moves a value by a few units in the last place, which no verdict shows, so no test asserted the values; the tests only used them as tolerances. They are now pinned exactly (`spec_test.cpp`), to values worked out apart from the code in binary64 and checked against exact rational arithmetic (agreement to 5e-16 relative). The same holds for `gamma` of dense linear (5 survivors there). Two things were found on the way. A `const double` local whose initialiser is a constant expression is evaluated by the compiler, so its operators are never run and no test can reach a mutant in them; E's three locals are plain `double` (marked for the linter) so that they are computed where the test can see them. And `w_max` carried a factor `1.0 + 2^-53`, which is exactly 1 in binary64 (the tie rounds to even), so `*` as `/` there is the identity; the factor is gone, with a comment.

The other ten were loops and comparisons of the kind that follow.

## Killed by a test

- **A sum compensated by the smaller operand (statistics).** The slope is of the deviations from the mean. With the mean added instead the slope is mathematically the same, because the centred times sum to zero, and only a mean far larger than the spread shows it: five readings near 1e15 rising 1000 per second give 1000 to 1e-9 against 999.32.
- **The lowest CPUID leaf that has leaf 7 (platform-isa).** A machine whose highest leaf is exactly 7 now has its paths.
- **A word past the last slot (atomic).** The sharded test looks past the last slot for a word the run must not zero or count.
- **The first value outside the ISA enumeration (simd).** It is in no set, whether built by `with` or listed.
- **A generator that writes past its unit (particles, dense linear, monte carlo).** The input is generated into a prefix of a longer buffer with a poison tail, and the tail must be as it was.
- **An input of exactly the match-find limit (compression).** It is not searched, so the table is left untouched; one byte more clears it.

## Equivalent as written: rewritten so the mutant cannot exist (JOURNAL §2.28)

Each is behaviour-preserving for the reason given.

- **`abs(sum) >= abs(value)` (statistics).** For operands of equal size both orders give 0. It is written as the minimum and maximum by magnitude with a projection, so there is no comparison of ours to turn.
- **`++generation_` (worker-executor).** An increment and a decrement are not told apart by anything, as the counter is only compared for change. It is one bit flipped per run. Behaviour is preserved because `run` returns only when every thread has taken the run's value, so no thread is a flip behind; the argument of claim 4 in the file is amended to say so.
- **A loop bound one too far in the handoff (atomic).** It is an iota range.
- **The prefix sum of the cell counts (particles).** `std::exclusive_scan`: the extra cell the mutant included is overwritten at the end by the shift that follows.
- **The padding of the coordinate arrays (particles).** `ranges::fill` of the last `kMaxLanes` entries.
- **`count * sizeof(T)` in the typed span (particles).** It only sized a `subspan`, whose bounds are not checked in this build; the pointer is the same.
- **The clamp of a coordinate to its cell (particles).** `max(0, v)` is 0 for a negative and for NaN, as the test it replaces was.
- **`gap(offset)` (particles).** `max(abs(offset) - 1, 0)`.
- **The blocks of the lane kernel (particles).** An iota over the number of blocks, and the tail mask applied to every block (for a full block every lane passes it).
- **The end of the compression generator (compression).** The position is clamped to the size, so the loop ends on equality; what the extra pass of the old loop did was only to draw.
- **A match search for inputs up to 12 bytes (compression).** Not rewritten: a test holds that the table is untouched.

## Allowlist: four entries, all in particles

1. **`grid.cpp` `used >= limit` and `gap(dx)^2 < limit - used`.** Each differs from its mutant only when a sum of squared gaps is exactly c^2, a cell exactly at the cutoff. For c in {1, 2, 4} no such sum exists. The test `NoDecompositionPutsACellExactlyAtTheCutoff` checks every offset of every decomposition, so a decomposition added later fails there, where it can be decided.
2. **`kernel_scalar.cpp` and `lane_kernel.hpp`, `t <= 0` as `t < 0`.** They differ only at t = 0, where q = 4, the differences are finite, w is +0, and each term is +-0; an accumulator that starts at +0 is never -0, so adding +-0 changes no bit. Skipping nothing, as `max(t, 0)` would, was tried for the scalar kernel and fails the kernel's bit-exact test for a difference that overflows to infinity, where `0 * inf` is NaN).
