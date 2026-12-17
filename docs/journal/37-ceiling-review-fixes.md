# Journal fragment 37 — the findings of the outside review of the ceiling and the graceful stop

**Written:** 2026-12-17 04:30 UTC
**Work item:** the review of #107 (`reviews/review-response-2026-12-17-0355-UTC.md`) and findings 2 and 3 of the review of #114 (`reviews/review-response-2026-12-17-0405-UTC.md`); verdicts and evidence in `reviews/reaction-plan-external-review-2026-12-17-0420-UTC.md`.
**Branch:** `fix/ceiling-review-findings`, from `main` at `a327d76`.
**Change:** `src/controller/{orchestration,temperature}.*`, `src/main/{outcome,trial_runner,explore_command,cli}.*`; tests; `README.md`, `docs/{safety,architecture,telemetry-sources}.md`. No contract header and nothing under `tests/contracts/`.

## What is done

- With a ceiling the controller takes a round at least every second whatever `--sample-interval` says (`RunOptions::temperature_cadence_ns`, `controller::sampling_interval_ns`), judges the "no sensor read for N s" allowance on its tick as well as on a round (`TemperatureWatch::starved`), sizes the timeline for the interval it keeps, and says so in the banner.
- A run the ceiling or a signal ended does not run the isolation ladder: each wrong result says "not performed" and why; exit 5 and the finding are kept.
- A trial that the ceiling or a signal ended keeps what it had found: `ControllerTrialRunner::cut_short_finding()`, said by the command, which exits 5.

## Established by experiment

### A fake that releases the workers twice hides the failure it was written to show

The first reproduction of the long interval ended in `std::out_of_range: map::at` from the fake system calls, not in a late stop. With no round until the deadline, the crossing was found in the tick of the deadline, so the test's workers were released at "deadline reached" and again at "temperature ceiling". The fixture's `leave()` is now idempotent. The lesson is that an unexpected exception in a reproduction is an answer about the fixture first: it says nothing about the claim until it is gone.

### With the signals installed the first pipe numbers in the fake are the self-pipe's

A test that delivered a worker's record frame to descriptor 200 under `StopSignals` wrote it into the signal pipe, and the run read the first byte of the frame as a signal number and exited 195. Descriptor 200 and 201 are the self-pipe; the first worker's record pipe is 202. Two constants in the tests say so.

### A crossing in the tick of the deadline

A crossing seen in the tick of the deadline is still the run's (34a D6). That is why the long-interval reproduction ended at exactly 5.000 s with exit 7 and not as a clean run: the forced round at the deadline is the only round after the baseline when the interval is 60 s.

## Decisions

### D1. Bound the cadence of the rounds; do not refuse the interval

Options and evidence are in the reaction plan (refuse, bound the cadence, a second thermal reader). Chosen: bound it, at 1 s. Rejected: refusing, because it removes a capability to save a number nobody can defend, and the ceiling would still be unprotected in every caller that does not go through the command line's parser. Rejected: a thermal-only round, because the sampler is the only reader of a source (34a D1) and its contract is frozen.

The price is in the open: a run that asked for a long interval to keep the timeline small gets more points. The capacity bound of the timeline is for 10 Hz over five hours; 1 Hz is a tenth of it.

**Traps.** The banner note is built in named strings, not in one expression of temporaries (journal 1.13). `sampling_.interval_ns` is what the report says and what `take_round` uses; `options_->sample_interval_ns` is only what was asked. Callers that size a timeline must ask `sampling_interval_ns(options, config)`, not the option: `cli.cpp` and `trial_runner.cpp` do. The settle phase of `explore` has its own interval and is not under the ceiling (no load is running).

### D2. Judge the allowance on the tick

`TemperatureWatch::starved(now_ns, elapsed_ns)`: no sensor has answered for longer than the allowance as of now. On a tick with no new round the controller asks it; with a new round `observe` already says the same for a round that read nothing. The text for a sensor that answered the last round is "no sampling round was taken" (nothing went wrong with the sensor; no round asked); for one that did not answer it is that sensor's own reason. It is a backstop: with the cadence in force a round comes every second, and it ends a run only for a sampler that stalls or a caller that lifts the cap (`temperature_cadence_ns` of the interval).

### D3. Skip the isolation after a stop; keep the finding and 5

Options: (a) skip with a stated reason; (b) guard the re-runs. Chosen (a). The reasons: a re-run is fresh load outside the ceiling's watch and, after the stop, outside the signal handling (released before the isolation, 34b D2) and in a session of its own (`setsid`), so neither a hot machine nor an operator's second Ctrl-C reaches it. (b) needs a guard that does not exist (see below) and for a signal an answer to "what does Ctrl-C do during a re-run", which is the open edge of 34b.

The reason is carried in `FindingReport::not_isolated`, which the console prints; the result schema has no field for it (the same limit as 34a D8), and `isolation: null` is what every other not-isolated reason leaves. Only wrong results get the reason; a check that was not made is not isolated for another reason and is not rewritten.

### D4. The finding of a cut-short trial goes out through the runner, not the search

Options: an unscored `TrialOutcome` of findings; a field in `TrialError` with the search turning it into a report; a side channel on the runner (as `worker_exit_code()` is). Chosen: the side channel. The explore contract (`trial.hpp`) and the search's report stay as they are; the command combines the two at the end. Rejected the first because it cannot end the search for the ceiling and puts a window that was cut short through the scoring path; rejected the second because it changes a contract to carry a fact only the command needs.

The corrected-error verdict is not carried: it is derived from counters over the load window, and a cut-short trial's window is not the one asked for. Only wrong results the workers sent are.

### D5. What is NOT answered: the ceiling during the isolation after an ordinary run

The reviewer's "consider enforcing the configured ceiling during isolation after otherwise normal runs" is a real gap. Worst case today: 16 findings x 3 rungs x 60 s a worker, one process at a time, with nothing reading a temperature. What would close it: keep the rig alive through the isolation; before each rung take a round and refuse the rung at or above the ceiling (outcome "not performed", the reading in the reason); give the re-runs an answer to Ctrl-C. Each is a piece of design and a test of its own, and none is a safety regression of this change. `docs/safety.md` says the re-runs are not under the ceiling.

## The other four findings of the review of #114 (reaction plan of 05:10 UTC)

### D6. Look at the signals' pipe after every wait

`poll_and_drain` takes the stop signals after every wait of the tick, ready or not. `poll_readable` answers EINTR as "nothing ready", so the descriptor's own readiness is not the evidence that no signal came. The fake gained `interrupt_next_poll_of(n)` to say so in a test. **Trap:** the number of descriptors is how the test names the outer wait (the channels and the signals' pipe); the one-descriptor polls of `absorb` and of the per-worker look do not match it.

### D7. The closing round of a signal is held against the ceiling inside the stop

`stop_for_signal` calls `enforce_temperature` straight after its forced round, and skips its own mark and request when the ceiling asked already. The journal keeps the ceiling's phase over "stopped by SIGINT". A crossing there is 7, which outranks 130 and 143.

### D8. A failed trial is the signal's only when the runner says so

`TrialError::cancelled` (additive, false by default). The search keeps a trial's own failure when a signal is pending and says the signal was pending; only a trial the signal ended (`cancelled`) is the stop. Rejected: a new `TrialFault` (the enum is the contract; every consumer switches over it); keeping the rewrite and appending the old text (the exit code would still be the signal's for a fault that is not).

### D9. The console names the reason of a stop and no exit code

`the run was stopped by SIGINT`, with no `its exit code is N`: the code is decided after the summary is printed. The text in 34b above is the earlier wording. The structured reason is the next task (`docs/research/ended-by-and-the-verdict-of-a-stopped-run-...`), which also keeps this line's direction.

## Open

- The three questions the reviewer answers (an emergency grace; a run-level termination reason; exclusions): recorded as input in the reaction plan, unchanged.
- The review of #110: queued after this.
- ARM64 and real hardware were not run.
