# Reaction plan: external reviews of 2026-12-17 (pull requests 107 and 114)

**Written:** 2026-12-17 04:20 UTC

## What these reviews are

- [review-response-2026-12-17-0355-UTC.md](review-response-2026-12-17-0355-UTC.md): the review of #107, the temperature ceiling (three findings, each P1).
- [review-response-2026-12-17-0405-UTC.md](review-response-2026-12-17-0405-UTC.md): the review of #114, the graceful stop on SIGINT and SIGTERM (three P1 and three P2). This plan answers its findings 2 and 3, which are the same two defects as #107 findings 2 and 3 for the second cause of a stopped run. Its findings 1, 4, 5 and 6 are answered in [reaction-plan-external-review-2026-12-17-0510-UTC.md](reaction-plan-external-review-2026-12-17-0510-UTC.md).

The reviewer says its findings are read from the source and not reproduced. Each was therefore treated as a claim: reproduced on the unchanged code with a test that fails, or disproved, before any fix. The failing tests were committed first (the commit "Failing tests for the three findings of the review of the temperature ceiling"); their output is quoted below.

Verdicts: CONFIRMED (holds as stated), PARTLY, REJECTED.

## #107 finding 1: the sampling interval is not tied to the ceiling

**Verdict: CONFIRMED.**

Control flow: `Run::enforce_temperature` returned at once while `sampling_.last_round_ns == temperature_checked_ns_`; `take_round` makes a round only when `sample_interval_ns` has passed; `sample_interval_of` (cli.cpp) accepts any interval up to the longest run; the only other round is the forced one at the deadline. The documents assumed 1 s: `docs/safety.md` §1 said "up to one sample interval (1 s by default)", and D5 of journal 34a sized the 10 s blind allowance as "ten sampling intervals".

Reproduction (`OrchestrationTemperatureTest`, fake clock and a scripted thermal source, 5 s run, `sample_interval_ns` 60 s, ceiling 85 C):

```
ALongSampleIntervalDoesNotBlindTheCeilingToACrossing   (baseline 45 C, then 95 C)
  Expected: (stop.at_ns) < (3000 * kMs), actual: 5000000000 vs 3000000000
  deadline reached was told: the crossing was seen only at the deadline's forced round
ALongSampleIntervalDoesNotHideTheLossOfEverySensor     (baseline 60 C, then no sensor; blind allowance 50 ms)
  Expected: (temperature_stop->at_ns) < (3000 * kMs), actual: 5000000000 vs 3000000000
```

Both stops came at the 5.000 s deadline, with the workers at full load for the whole run, and the banner said "enforced". (A first version of these tests ended in `std::out_of_range` from the fake, because the crossing came in the tick of the deadline and the test's workers were released twice; that is the same defect seen from the fixture's side, and the fixture now releases once.)

Options:

1. Refuse an interval longer than some bound when a ceiling is set (the reviewer's first route). Removes a capability (a long interval with a ceiling), needs a number chosen by taste, and needs the same refusal in three places (stress flags, configuration file, explore, and the controller API as the reviewer notes).
2. Bound the cadence of the rounds themselves (the second route): with a ceiling the controller takes a round at least every `temperature_cadence_ns`, whatever the interval asked for. Nothing is refused and the ceiling holds in every caller of `Controller::run` at once, because the one place that schedules rounds is the controller. Costs: more points than the operator asked for; the sampler is the only prober and cannot take a thermal-only round (`telemetry/sampler.hpp`, frozen), so every source is read at the faster rate.
3. A second, thermal-only reader on a tick of its own. Rejected without more: the sampler is the only reader of a source (journal 34a D1) and the reading that stops the run must be the reading in the report.

Chosen: **2**, with 1 s as the bound (the command line's default interval and the interval the documents already assumed), and two additions that the reviewer asks for in either case:

- the allowance is judged on the controller's tick, not only when a round arrives (`TemperatureWatch::starved`): no round for longer than `temperature_blind_after_ns` while a ceiling is set ends the run as unwatched, with the detail "no sampling round was taken". This is the backstop for a sampler that is slow or a caller that lifts the cap.
- the timeline is sized for the interval that is kept (`controller::sampling_interval_ns`, used by `stress` and by every trial of `explore`), the banner says `sampling every 1s, not the 1m asked for`, and `observers.sample_interval_ns` in the result files is the interval kept.

Evidence on cost: the timeline's own design bound is "a five-hour run at 10 Hz over 64 series" (`src/telemetry/timeline/bounded_timeline.hpp`), ten times the rate this change allows, and the capacity is a bound and not a reservation. The sampler's cost is measured in every report (F17); the default run already pays it every second.

Tests added: the two above (now passing), `WithACeilingNoRoundIsLongerApartThanTheCadenceAndTheBannerSaysSo`, `AnIntervalShorterThanTheCadenceOrNoCeilingIsKeptAsAsked`, `TheIntervalTheTimelineIsSizedForIsTheOneThatIsKept`, `RoundsThatDoNotComeEndTheRunAsUnwatchedOnTheTick`, the two `TemperatureWatchTest` cases for `starved` (boundary at exactly the allowance, and the reason of a sensor that was gone), and the options comparison.

Not addressed: a ceiling-aware cadence faster than 1 s (hardware evidence would be needed to say a number); the first grace question (D6).

## #107 finding 2 and #114 finding 2: isolation after a stopped run

**Verdict: CONFIRMED for both causes.**

`after_isolation` ran `isolate_findings` whenever `wrong_result_count(report) != 0`, with no look at `temperature_stop` or `stop_signal`. `RealRerunner::rerun` forks a fresh worker (`WorkerPool::spawn`); each `become_worker` calls `setsid`, so a re-run is outside the terminal's Ctrl-C and outside the ceiling's watch, and the signal diversion has been released by then (`stop.release()` in cli.cpp, journal 34b D2). A re-run is limited to 60 s (`RerunOptions::timeout_ns`), three rungs a finding, up to 16 findings a worker.

Reproduction (`FinishRun`, a report with one wrong result):

```
AWrongResultFollowedByTheCeilingIsNotRepeatedAndKeepsItsCode
  outcome_test.cpp:221: rerunner.asked  Which is: 1  expected 0   "no fresh load after the machine reached its ceiling"
AWrongResultFollowedByASignalIsNotRepeatedAndKeepsItsCode   (SIGINT and SIGTERM)
  outcome_test.cpp:238: rerunner.asked  Which is: 1  expected 0
```

Options: (a) skip the ladder with an explicit not-performed reason, finding and exit 5 kept; (b) run it under the same guard. (b) needs a guard that does not exist: a sampler alive after the run and a decision per rung, and for a signal a re-run that the operator's second Ctrl-C can end (the diversion is released). Chosen: **(a)**. For a ceiling stop the machine is by definition at its limit or blind; for a signal the operator asked for the load to stop. Each wrong result gets `not_isolated` = "not performed: the run was ended by the temperature ceiling, and a re-run would start load the ceiling does not watch" or "...the run was stopped by SIGINT, and a re-run would start load nobody asked for"; the reporter is told (`isolation_finished`) so the console prints that line per finding; exit 5 and the finding are untouched (the test runs both signals, the second with a forced stop). Capability removed: none that was available, since the isolation is a report about a fault, can be had by running again, and was never promised after a stop. The result files hold `isolation: null` as for every other reason not to isolate (the `Finding` contract has no field for the reason; the workers' `termination` already says the run was ended by the ceiling or the signal).

The reviewer's side question, "enforce the configured ceiling during isolation after otherwise normal runs": **not done, and the evidence is that it is a real gap but not the same one.** The re-runs after an ordinary run are not under any watch: worst case 16 findings x 3 rungs x 60 s a worker, one process at a time. The run before them was held under the ceiling to its last round, and each re-run is one unit on one or a few cores, which is less load than the run was. A guard needs (1) the rig kept alive through the isolation, (2) a round before each rung and a refusal to start it at or above the ceiling, marked not performed with the reading, (3) the same for a signal arriving in that window, which is journal 34b's open edge. That is a design with its own tests and it is the natural next step; it is written in docs/journal/37 and docs/safety.md says plainly that the re-runs are not under the ceiling.

Tests added: the two above (now passing).

## #107 finding 3 and #114 finding 3: a trial a stop ended loses its finding

**Verdict: CONFIRMED for both causes.**

`ControllerTrialRunner::run` returned `refuse(TrialFault::kRun, ...)` for `report.stop_signal` and for `report.temperature_stop` before `assemble_result`, with the report (and the wrong results in it) dropped. The search turns that into exit 3 (ceiling) or, with the signal pending, "ended by the signal" and 130/143 (`Execution::measure`). The documents promise 5 for a finding.

Reproduction (`TrialRunnerCeiling.AWrongResultFoundBeforeTheCeilingEndedTheTrialIsNotLost`: a verified worker whose record pipe holds a wrong result when the thermal source reads 70 C at ceiling 70):

```
trial_runner_test.cpp:984: Value of: contains(outcome.error().detail, "1 wrong result(s)")  Actual: false
the trial was ended by the temperature ceiling: level.reading 0 (test) read 70.0 C, at or above the ceiling of 70 C, 0.010 s into the run
```

(That the report held the wrong result is shown by the same fixture after the fix: the finding is counted from the report of the same run.)

Options for carrying the finding out of a trial that has no score:

1. Return a `TrialOutcome` with verdict findings and an empty signature. Works for a signal (the search then marks the candidate, the next `measure` sees the signal), but not for the ceiling, which must also end the search; and it puts an unscored outcome through the scoring contract.
2. Add a field to `TrialError` and teach the search to turn it into a report. Changes the frozen explore contract and the search's report, for a case the command can handle itself.
3. A side channel on the runner, the way `worker_exit_code()` already is, read by the command after the search. Touches no contract. The search still stops (the trial fails, kRun) and still reports what it measured before the trial, with no score for the cut-short one.

Chosen: **3**. `ControllerTrialRunner::cut_short_finding()` is set when the stopped trial's report held wrong results ("trial probe had found 1 wrong result(s) before it was ended, and that is the outcome"); the detail of the failure also says it. `run_explore` prints the finding (on stderr for a search a signal stopped, which otherwise prints a report that does not mention the trial) and returns **5**, which outranks 3 and 130/143, as for `stress`. No score, no later candidate (`trials_started()` stays 1, tested). Corrected errors counted from the timeline are not looked at: the window of a cut-short trial is not the one that was asked for.

Tests added: `TrialRunnerCeiling.AWrongResultFoundBeforeTheCeilingEndedTheTrialIsNotLost` (now passing and asserting the finding), `ATrialTheCeilingEndsWithNothingWrongLeavesNoFinding`, `TrialRunnerSignal.AWrongResultFoundBeforeTheSignalIsNotLostWithTheTrial` (both signals), `ATrialASignalEndsWithNothingWrongLeavesNoFinding`, `ExploreSignals.AWrongResultFoundBeforeTheSignalIsTheOutcomeAndSaidSo` (exit 5, finding on stderr, one trial) and `ExploreCeiling.AWrongResultFoundBeforeTheCeilingEndedTheTrialIsExitFiveAndNoTrialFollows`.

## The reviewer's three opinions on the open design questions (input, not findings)

1. A bounded emergency-specific grace for the ceiling stop (document and test the worst-case stop latency), over D6's single grace. Recorded for the open question in journal 34a D6 and 34b D3; nothing changed. The change above does not touch the grace.
2. A structured run-level termination reason, separate from the verification verdict ("clean verification of completed work is not completion of the requested run"). This is the open question of 34a D8 and 34b D6; it is the next task on this code. The reviewer repeats it in #114.
3. Exclusions of sensors deferred until hardware evidence, then explicit and visible (34a D2). Nothing changed.

## What is not done

- #114 findings 1, 4, 5 and 6: see the plan of 05:10 UTC. The #110 review: queued.
- The ceiling during the isolation after a run that ended in the ordinary way (above).
- A signal arriving during setup, the re-runs or the result writing keeps its default action (34b D2).
- Nothing here was run on ARM64 or on real hardware.
