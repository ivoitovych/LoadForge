# Journal fragment 43 — a stop during the isolation re-runs, and the emergency grace

**Written:** 2026-12-17 12:00 UTC
**Work item:** ROADMAP item 38 (`docs/research/signals-outside-the-run-2026-12-17-0417-UTC.md`, brief items 1 to 3) and the gap recorded in `docs/journal/37-ceiling-review-fixes.md`: re-runs put load on the machine with nothing reading a temperature.
**Branch:** `feature/stop-during-isolation`, from `feature/ended-by`.

## Part A: what is done

- The signals stay caught until the re-runs are over (`src/main/cli.cpp`). `StopSignals::first_after_the_run(already)` looks once for a signal past the ones the run handled and, when it finds one, gives the signals back their default action, so a second signal ends the controller.
- `isolate_findings` takes a `StopAsked` and looks at it before each finding; `RealRerunner` looks at it before a re-run and between its 100 ms polls, and ends the child (SIGKILL) when a signal came. A finding whose ladder was under way keeps what it had; every wrong result still waiting says `not performed: the re-runs were interrupted by SIGINT`.
- `RunReport::late_signal` holds the signal. The exit code is the shell's 130 or 143 below a finding (5), as for a signal during the run (`signal_asked`). The result is still written (`conclude` runs; it gives the signals back first, so the milliseconds of the writing keep the default action as before). `ended_by` keeps the run's own cause and says it in the words: `; then the re-runs were interrupted by SIGINT`. The per-worker `termination` does not name it: those workers were not stopped by it.
- A signal in the last moment of the run (after the controller's last look, before the handlers were released) is the same case: it is looked for once before the findings are repeated, and a clean run exits 130 or 143 for it instead of 0.
- The journal is ended before the re-runs, as before: its end is the run's, and a run is what it records.

## Part A: where the brief was corrected

### D1. A second field, not `stop_signal`

The brief says to set `report.stop_signal` from the late signal. That field says the workers were stopped by it, and `to_run_result` writes that into every worker's `termination` and `ended_by.code = signal`. A signal that came during the re-runs stopped no worker. `late_signal` is a field of its own, read by the exit code and by the words of `ended_by`.

### D2. Option D (blocking the signals around the write) is not taken; the write keeps the default action

The writing of the result is milliseconds and the file is renamed into place, so nothing is lost by the default action; a signal blocked there would be delivered later than the user pressed it. Left as the brief ranks it: the lowest.

### D3. The pipe is read by the re-runner and by `isolate_findings`, with one predicate

The brief names the wait in `rerun.cpp`. The wait is a loop of 100 ms polls, so the predicate is looked at once a poll; no new descriptor is polled. Both look at the same object, whose answer is kept once it is a signal.

## Part A: can a re-run child outlive the controller?

No, read in `src/platform/process.cpp` (`WorkerLauncher::become_worker`): the child sets `PR_SET_PDEATHSIG` with SIGKILL before it execs and re-checks its parent afterwards, as a worker does, and the re-runner starts its child through the same launcher. A second signal during the re-runs has the default action and ends the controller, and the child goes with it. Not tested by killing a real controller; the kill of a stalled re-run by a stop is tested with real processes (`IsolationLadder.ASignalDuringAReRunThatNeverEndsEndsItAtOnceAndMarksTheRest`, a re-run that sleeps a minute, ended after 1.5 s, no child left to wait for).

## Part A: the ceiling during the re-runs

The question: the re-runs start fresh load in processes the controller's watch does not reach. After a run the ceiling ended, they are not started at all (37). After a run that ended in the ordinary way they are, with nothing reading a temperature.

What a re-run costs: one unit of one workload in one process, pinned to one CPU (a rung), at most three rungs a finding, 16 findings a worker, 60 s a re-run at most; in the measured case 35 ms for a four-worker one-unit run. The exposure is bounded by 16 x 3 x 60 s per worker, and in practice by seconds.

| # | Option | What it needs | Capability removed | Evidence |
|---|---|---|---|---|
| A | Hold the ceiling over the re-runs with the same watch | The watch reads the timeline, which only the sampler fills (34a D1: one reader of the sources). A round between the polls of the re-runner would be that same sampler (`Rig::sampler()`), called from the wait loop, with the clock of the run, a fresh `TemperatureWatch`, and a timeline that has room for the rounds (it is sized for the run, and a full timeline refuses the round). The re-runner would need a hook (`StopAsked` could carry it) and a way to say "the ceiling" and not a signal | none | feasible without a second sampler: the rig and its sampler outlive the run in `cli.cpp`. The costs are the timeline capacity (the refusal ends the watch: unwatched is a stop) and the new clock reading. About 100 lines and a test of each unwind |
| B | Refuse to start a rung when the last reading is at or above the ceiling, re-read between rungs | The same sampler round between rungs, plus the same timeline room | none | the same needs as A at a coarser grain; it protects less than A (a re-run of 60 s is not watched) and costs the same |
| C | Skip the isolation whenever a ceiling is set and the re-runs cannot be watched | nothing | the isolation of every run with a ceiling, which is the question of whether a wrong result reproduces on a fresh process: the part of a finding the tool exists to give | rejected: it removes a capability to protect against a case (a machine within a few degrees of its ceiling at the end of a run) that is rare and bounded |
| D | Leave it and document it | nothing | none | what 37 did |

**Taken: a check before the first re-run, and the rest recorded.** When a ceiling is set and the run's last temperature reading is at or above it, no re-run starts, and each wrong result says why (`hot_at_the_end`: a `TemperatureWatch` over the finished timeline, whose baseline is the run's last round, reads exactly that, with no new reading, no second sampler and no timeline room). It removes the isolation only where the machine is at its ceiling already, which is the case where adding load is least defensible, and it needs nothing from the re-runner. Options A and B are not rejected: they are what remains, and the numbers that would decide them (how close to the ceiling a machine is at the end of a run, and how long a re-run takes on the owner's machines) come from the hardware validation script. They need the timeline room and a round from the re-runner's wait; this change does not carry them.

A machine just below its ceiling is still not protected during the re-runs: `docs/safety.md` says so.

## Part A: traps

- `StopSignals::first()` returns the first signal ever received, including the one the run handled. A late signal is the first one past the count the run handled (`first_after_the_run(already)`), or a run stopped by SIGINT would have reported a late SIGINT.
- `TemperatureWatch` looks at the last point of each series. Asked about an earlier round it finds none and reads nothing, so `hot_at_the_end` is the last round only, by construction.
- A watch built with a blind allowance of zero reports "unwatched" as its baseline; the check asks for a reading and gives the allowance no limit, and answers only for a reading.

## Part B: the emergency grace

**What is done.** `Grace::emergency_stop_ns` (default `kDefaultEmergencyStopNs`, 2 s), `StopReason` (deadline, signal, ceiling) and `first_grace_ns(Grace, StopReason)`: the ceiling gets the shorter of `stop_ns` and the emergency grace, the others get `stop_ns`. Each worker carries the first grace of the cause that asked (`Tracked::first_grace_ns`); `escalation_due` is given a grace with that value. A ceiling crossing that comes while an earlier request's grace is still running cuts what is left of it to the emergency grace. Nothing else changes: the kill grace, the second signal, the signal path, the run's `stop_ns` bound that `explore` sizes its trials by.

**Evidence and number.** The research page's measurements (stops of 171 ms at most, a 1.5 s unit under ThreadSanitizer, the 11.3 s worst case measured to 0.1 s) bound the number from below and above. 2 s is more than ten times the longest measured stop, more than the slowest unit measured, and a fifth of the grace a verifying run has. It is one named constant with its reasoning beside it, and `docs/safety.md` section 2 says what would change it: the stop latency per workload on the slowest machine to be validated, four times the largest last exit when that is above 500 ms.

**Where the brief was corrected.**

- The brief names the enum `StopCause`; that name is the temperature stop's (`kReached`, `kUnwatched`). The new one is `StopReason`.
- The brief sets the grace once, at the request. A crossing after the deadline's or a signal's request would then wait out the long grace on a machine that is at its ceiling; the grace left is cut when the crossing is seen (`ACrossingWhileTheDeadlinesGraceIsRunningShortensWhatIsLeftOfIt`).
- The formula in `docs/safety.md` is `first grace + kill grace + two ticks` from the controller's look: 11.2 s, 6.2 s and 2.2 s for the deadline and a signal, and 3.2 s for a verifying run's ceiling stop. The brief's 11.3 s counts the sample in front of it, which only the ceiling has and which `--sample-interval` no longer lets grow past 1 s when a ceiling is set (37).

**Tests.** Fake clock: the SIGTERM of a ceiling stop comes at the emergency grace, not the run's; the deadline's and a signal's keep the run's; an emergency grace longer than the run's shortens nothing; a crossing during the deadline's grace cuts it; the worst case from the request to the last SIGKILL is asserted for the ceiling and the deadline (`OrchestrationTemperatureTest`, `OrchestrationStopSignalTest`, `FirstGraceTest`). Real processes: workers that ignore the stop and SIGTERM are gone within the emergency and kill graces after a crossing, with the run's own grace at two minutes (`TemperatureSupervision.WorkersThatIgnoreTheStopAre...`).

**Left.** The number itself, for the owner's machines. A configuration key for the grace (option F of the page) is not added: nobody knows a value worth setting.
