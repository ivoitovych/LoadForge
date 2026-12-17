# Journal fragment 40 — two tests that each failed once

**Written:** 2026-12-17 05:15 UTC
**Change:** `tests/unit/main/cli_schedule_test.cpp` (one assertion removed), `tests/supervision/control_test.cpp` (a failure message), `docs/ROADMAP.md` item 39
**Closes:** the first of the two; the second is not explained (below).

Two tests each failed once in CI in October and passed on a re-run, and neither failure's output was kept: `CliJournal.ARunWritesItAndTheNextOneSaysHowItEnded` (#114) and `ControlOverRealWorkers.ADutyCycleMakesOneWorkerDoLessThanItsNeighbour` (#115). JOURNAL §4.23 and §4.25 record that such a failure has repeatedly been a defect or a test that asserts what the machine moves.

## 1. `CliJournal.ARunWritesItAndTheNextOneSaysHowItEnded`: explained, fixed in the test

**What it assumes.** Two one-second runs of `compression`, one worker, through the real controller in the test process (`stress_test`, real `/sys`, so the telemetry is sampled inline in the controller's loop). It asserts exit 0, the replay says "ended cleanly", and that the journal holds entries with the phases `run`, `stop` and `done`. Assumptions about time: that the controller's tick sees the deadline (so that it writes the `stop` entry) and that a worker is still running then.

**Mechanism.** The `stop` entry is written only by the controller's tick when it sees `elapsed >= duration` (`orchestration.cpp:667-679`). A verified worker also ends by itself at the same duration, on its own clock, which started a few milliseconds before the controller's mark (the controller's clock starts at the last worker's launch). When the worker leaves first and the controller's next tick finds it gone, the loop ends on "no worker live" and the journal is `run` then `done`, with no `stop`. Nothing is wrong with that run (exit 0, "1 of 1 worker(s) completed", journal ended cleanly); the assertion asks for an entry the code does not promise.

**Evidence.** The real binary with the test's arguments (`stress --test compression --duration 1s --workers 1 --footprint 1MiB --journal J`, then `loadforge journal J`), release build, machine at load 13 to 16 (`uptime` 05:03 start, 05:07 end), 200 repetitions, every exit code written down: all 200 exited 0 with `run`, `done` and "ended cleanly"; **16 of 200 had no `stop` entry**. One such run, console:

```
[0.000 s] spawned 1 worker(s): pids 10833
[0.979 s] worker 0 (pid 10833): exited with code 0
run ended after 1.037 s: 1 of 1 worker(s) completed
journal j.lfj: ended cleanly; 2 entries
  t=0.0s phase "run" workload compression workers 1 alive 0 stale
  t=1.0s phase "done" workload compression units 1136 workers 0 alive 0 stale
```

The worker left at 0.979 s of the controller's clock, before the controller's tick at the deadline: no "deadline reached" line. The test itself (a debug build in a larger binary) was not run 200 times: that target is the whole unit-test binary; the assertion that fails is a property of the controller's journal, which the real binary shows directly. A stall of the whole process for 1.3 s right after the spawn (SIGSTOP and SIGCONT) did not remove the `run` entry: the first tick writes it before it reads the deadline.

**The 500 ms blocking read** (some AWS hosts, one hwmon file) does not cause it, and makes the failure rarer: a tick that blocks for more than the rest of the second finds `elapsed >= duration` with the worker already gone, and writes `stop` before anything else.

**Fix.** The test now asserts `run` and `done` and "ended cleanly", and not `stop`, with the reason in a comment. The code is right: a run whose worker finished at its own deadline has nothing to stop. The same assertion in `M5Binary.AMixedRunRotates...` (`tests/integration/m5/binary_test.cpp:87`) is unsound in the same way for a worker that ends by itself, but a 7 s mixed run with two workers wrote `stop` in 25 of 25 runs here; it is left as it is and named here so that a failure of it is read with this section.

## 2. `ControlOverRealWorkers.ADutyCycleMakesOneWorkerDoLessThanItsNeighbour`: not reproduced

**What it assumes.** Two raytrace workers over 1.8 s; at 100 ms worker 0 is told to run 15% of every 100 ms (`SetDuty`, `duty.cpp`: wall-clock windows); it asserts that worker 0 computed strictly fewer units than worker 1 (`EXPECT_LT`). The run uses no sampler (`RunOptions::sampler` is not set in `run()` of the test), so the 500 ms blocking read cannot have reached it. Assumptions, ranked by what could move them:

| # | Assumption | Would it break it | Evidence |
|---|---|---|---|
| 1 | A unit is much shorter than the duty period. A busy window starts a slice of at least one unit (`verified_run.cpp`, `slice(now, position.remaining_ns)`), so the slowed worker does about one unit per period whatever the window; the neighbour does 1800/U. At a unit of 100 ms or more the two are equal | yes, deterministically | debug build, this machine at load 15: 171 units in 3 s on one worker, 17 ms a unit, so about 100 units against about 17: a margin of 5. A sanitizer build is slower; its unit time was not measured (no sanitizer build here) |
| 2 | The neighbour is not starved more than the slowed worker | only if its CPU is shared by about eight others while the slowed worker's is not | taskset to one CPU with six busy loops: 12 of 12 passed |
| 3 | The `SetDuty` command reaches the worker well before the run ends (the step is at 100 ms, the run 1800 ms) | a controller stall of more than 1.7 s would leave worker 0 unslowed; no sampler in this test, so only a stalled process | not tried |
| 4 | Both workers start together | a late start of worker 1 by a second would lower its count | not tried |

**Evidence.** The test binary (`loadforge_supervision_tests`, debug) run alone 200 times, exit codes in a file: **0 failures in 200**, load 15 to 16 at both ends (05:07 and 05:13), five other builds running. With six busy loops and the test pinned to one CPU: 0 in 12. It could not be made to fail here. The test is not changed except for a failure message that prints both counts and the 100 ms rule above, so that the next failure says which assumption it was.

**What to keep next time.** The CI job name, its runner image version and the line from the test log (now carrying both unit counts); `uptime` at the start of the job; for a sanitizer job, the time one unit takes (`loadforge stress --test raytrace --footprint 2MiB --duration 3s --workers 1`, "progress N").

**Ranked.** Assumption 1 is the most plausible cause on a slow or sanitizer job, then a stall (3); the AWS blocking read is excluded for this test, and the machine's load alone did not do it in 200 runs.

## State

Item 39: the first test explained and fixed (a test asserting an event the code does not promise); the second not reproduced in 212 runs and given a message that will say what happened.
