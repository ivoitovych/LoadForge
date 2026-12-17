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
- **`++generation_` (worker-executor).** An increment and a decrement of a counter that is only compared for change cannot be told apart by any test, so the counter is one bit flipped by each run. The proof that one bit is enough follows.

  *State.* `generation_` is a bool, written only by `run()` and read by the workers, always under `mutex_`. A worker keeps its own `seen`, the value it last acted on. A worker takes a run when `generation_ != seen` (and `stopping_` is false), and leaves its wait loop only on that condition, tested under `mutex_`.

  *Invariant I(k).* When `run()` for run k returns, every worker's `seen` equals the value `generation_` took in run k, and every worker has added exactly one to `done_` for run k.

  *Why it holds.* (1) `run()` sets `done_ = 0`, flips `generation_`, notifies, and then waits on `finished_` until `done_ == workers_.size()` (the `while (done_ != workers_.size())` loop, under `mutex_`). It cannot return earlier. (2) A worker adds one to `done_` only after leaving its wait loop, which needs `generation_ != seen`, and it sets `seen = generation_` in the same critical section, before it unlocks to run its indices. So the one addition per worker is preceded by `seen` being set to run k's value. (3) After adding, the worker returns to the wait loop with `seen == generation_`, so it does not add again until the next flip. (4) `done_` reaches `workers_.size()` only when each of the `workers_.size()` workers has added once: no worker adds twice in one run by (3), so none is missing. Hence I(k) at the return of `run()`.

  *No thread is ever two flips behind.* Run k+1 flips `generation_` only after run k returned (the pool has one caller at a time, as before this change). By I(k) every worker's `seen` is run k's value, so after the flip `generation_ != seen` for every worker, and each takes run k+1. A bool would fail only if a worker's `seen` were the value from run k-1 when run k+1 flips (the bit would then have returned to it), and I(k) rules that out.

  *The first run.* A worker sets `seen = generation_` in the critical section in which it reports (`worker.reported = true` and `seen` are under one hold of `mutex_`), and the factory returns only after it has waited on `reported_` for every worker, which needs `mutex_`. So when the first `run()` can be called every worker has `seen == false` (the initial value) and is in its wait loop or about to enter it, with the lock released only inside `wait`. The first flip makes `generation_ == true != seen`.

  *A spurious wake-up.* The wait is `while (generation_ == seen && !stopping_) wait(lock)`: a wake-up with neither condition changed re-tests it and waits again, and does not touch `done_`.

  *A wake-up that the flip and `stopping_` both cause, and shutdown.* The destructor sets `stopping_` under `mutex_` and notifies all, with no run in progress (it is called by the owner of the pool, and `run()` is blocking). A worker leaves on `stopping_` before it tests `generation_`, and a worker that is already outside its wait loop (none is, with no run in progress) would see `stopping_` at its next test. A `run()` with `count == 0` returns before touching any state, so it flips nothing.

  *What is not claimed.* Two threads calling `run()` at once were not supported before this change and are not now (`done_` and the task fields are shared). The change does not alter this.

  The unit, integration and soak tests of the executor were also run under ThreadSanitizer (see the report of this change for the counts).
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
