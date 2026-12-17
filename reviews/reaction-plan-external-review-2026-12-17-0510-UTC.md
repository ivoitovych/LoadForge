# Reaction plan: external review of #114, the graceful stop (findings 1, 4, 5 and 6)

**Written:** 2026-12-17 05:10 UTC

The review: [review-response-2026-12-17-0405-UTC.md](review-response-2026-12-17-0405-UTC.md). Its findings 2 and 3 (isolation after the operator's stop; a finding lost with a cut-short trial) are the same defects as #107 findings 2 and 3 and were fixed together with them; their verdicts, evidence and design are in [reaction-plan-external-review-2026-12-17-0420-UTC.md](reaction-plan-external-review-2026-12-17-0420-UTC.md). This plan answers the other four.

Every finding is a claim until a test fails on the unchanged code. The four failing tests were committed first ("Failing tests for four findings of the review of the graceful stop"); their output is quoted. The machine was loaded (load average 13 to 19 on 4 cores) while they ran; none of the four is timing dependent: each uses the fake of the system calls and a scripted clock.

## F1 [P1]: a signal that interrupts the wait of the last live tick is lost

**Verdict: CONFIRMED.**

`RealSyscalls::poll_readable` answers EINTR as "nothing ready" (journal 34b). `Run::poll_and_drain` read the signals' pipe only when the signals' own descriptor came back readable, so an interrupted wait (the handler has written its byte) skipped it; `tick()` then reaped, `live_` reached 0 and `finish()` copied an empty `stop_signal_`; `stress` released the pipe.

Reproduction (`OrchestrationStopSignalTest.ASignalThatInterruptsTheWaitOfTheTickTheLastWorkerLeavesIsNotLost`; the fake gained `interrupt_next_poll_of(n)`, the next poll of n descriptors answers all false as the real wrapper does on EINTR; the byte is in the pipe and both workers are gone in the same tick):

```
orchestration_stop_signal_test.cpp:192: Expected equality of these values:
    result.value().stop_signal   Which is: (nullopt)    expected: (2)    (and the same with 15)
orchestration_stop_signal_test.cpp:194: told("SIGINT received: stop requested")  Actual: false
```

Options: (a) absorb the pipe after every wait, ready or not (one more nonblocking look a tick: `StopSignals::absorb` polls the one descriptor with a zero timeout and reads when it is readable); (b) make `poll_readable` report EINTR as an error the loop retries; (c) absorb only when the wait answers all false. (b) changes a platform wrapper that 34b tested against the kernel, and still would not close the window between the wait's end and the reap; (c) is (a) with a condition that does not hold for the byte written just after a ready answer. Chosen: **(a)**, as the reviewer asks (an explicit last look before the reap). The window after the reap stays what 34b D2 said it is. Cost: a zero-timeout poll a tick (every 100 ms by default).

## F4 [P2]: any failed trial is rewritten as "ended by the signal" when a signal is pending

**Verdict: CONFIRMED.**

`Execution::measure` asked the callback after a failed trial and, with a signal pending, returned "ended by the signal" whatever the trial said. `Execution::run` then returned a report for every error while `stopped_` was set. A runner that failed of something unrelated (telemetry stopped, a worker that could not be reaped) in the same moment lost its diagnostic and the search ended 130 or 143 as if it had been stopped cleanly.

Reproduction (`Run.ATrialThatFailsForItsOwnReasonWhileASignalIsPendingKeepsItsDiagnostic`, runner fails with "telemetry stopped during the trial: capacity" while the callback reports SIGINT):

```
search_test.cpp:995: Value of: result.has_value()   Actual: true   Expected: false
a fault the signal did not cause is not the signal's
```

Options: (a) a new `TrialFault::kStopped`: a change of the frozen enum and of every switch over it; (b) a bool on `TrialError` that the runner sets when the signal is the whole reason; (c) keep the rewrite and append the original text to the message. (c) still reports exit 130 for a fault that is not the signal's and the reviewer asks for a typed distinction. Chosen: **(b)**: `TrialError::cancelled`, default false, additive (existing brace initialisers compile). The controller runner sets it for a trial whose run was stopped by the signal and for the settle wait's stop; it does not set it when the ceiling also ended the trial, and every other failure says false.

Precedence, written down: a trial that failed of its own reason while a signal is pending **is that failure** (`explore` fails, exit 3) and its message says that a stop signal was also pending; a trial the signal ended is the stop (report, 130 or 143). The signal asks for the end of the search either way and no further trial is run; the question is only which fact the operator reads, and a hidden failure (a worker that could not be reaped) is the one that must not be hidden. The exit-code ladder is unchanged: 3 is below 130 only when the stop explains it.

## F5 [P2]: the forced closing round of a signal is not held against the ceiling

**Verdict: CONFIRMED.**

`Run::stop_for_signal` takes a forced round (the close of the load phase) after the tick's own `enforce_temperature`; if that round read at or above the ceiling and the last worker left in the same tick, no later tick looked, and the run was reported as the signal's only (130, not 7).

Reproduction (`...ACrossingInTheRoundTheSignalClosesIsTheRunsEvenIfTheLastWorkerLeaves`; scripted source 60 C then 95 C, no round of its own before the signal's, ceiling 85 C):

```
orchestration_stop_signal_test.cpp:227: Value of: result.value().temperature_stop.has_value()   Actual: false   Expected: true
```

Chosen: the closing round is part of the stop transaction: after `take_round` the controller calls `enforce_temperature` at once. A crossing there asks for the stop itself through the ceiling's own path (event, journal phase `ceiling ...`, one request to the workers); `stop_for_signal` then does not mark the phase or ask a second time, and it leaves the ceiling's journal phase in place, since 7 outranks the signal. Rejected: a second look in `finish()`, which would judge a round after the workers are gone (the deliberately unwatched one) and could not stop anything.

## F6 [P2]: the console says "its exit code is 130" when the process exits with something else

**Verdict: CONFIRMED.**

`summary_text` printed `kExitSignalBase + signal` while `conclude_run` chooses the code afterwards: a finding makes it 5, the ceiling 7, a result that cannot be written 4.

Reproduction (`StressSignal.AResultThatCannotBeWrittenOutranksTheSignalsCode`, extended): the run exits 4 and the console says

```
cli_stop_signal_test.cpp:125: Value of: contains(out.str(), "its exit code is 130")   Actual: true   Expected: false
```

The research brief for the run-level reason (`docs/research/ended-by-and-the-verdict-of-a-stopped-run-2026-12-17-0416-UTC.md`) replaces this clause too (its item 4: a line that says how the run ended, with the elapsed time, not a code). Options: (a) print the final code once, after the output operations; (b) print the reason only. (a) cannot be done inside `summary_text` (the code depends on writing the files, which comes after) and would add a line to every run's output; (b) is what the brief proposes. Chosen: **(b)**: `the run was stopped by SIGINT` with no code; the code is the process's to give (`docs/safety.md` says so). The structured `ended_by` field and the `run: ended by ...` line are the schema change of the next task and are not done here.

## Tests

`OrchestrationStopSignalTest.ASignalThatInterruptsTheWait...` (both signals), `...ACrossingInTheRoundTheSignalCloses...`, `Run.ATrialThatFailsForItsOwnReason...`, the existing `Run.ATrialThatFailsAfterTheSignalAsked...` now sets `cancelled`, the trial runner's signal, settle and ceiling cases assert `cancelled`, `SummaryTextTest.ARunASignalStoppedSaysSoAndNamesNoExitCode`, `StressSignal` (exit 4 and the console), and the real-process `graceful_stop_test` expects no code in the console.

## Not done

- The structured run-level reason (`ended_by`) and the `run:` line: the next task.
- A signal after the last look before the reap and before the pipe is released, and during the setup, the re-runs and the result writing (34b D2).
- Nothing was run on ARM64 or on hardware.
