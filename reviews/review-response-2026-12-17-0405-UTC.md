# Independent review response, pull request #114: the graceful stop on SIGINT and SIGTERM

- **Received:** 2026-12-17 04:05 UTC, on the pull request, state COMMENTED.
- **Reviewed:** commit `aa09b63435d5a25fed6dc92a58a25687b9591690` (already merged).
- **Method, as the reviewer states it:** static reading of the source; no tests were executed by the reviewer.
- **Reaction:** [reaction-plan-external-review-2026-12-17-0510-UTC.md](reaction-plan-external-review-2026-12-17-0510-UTC.md) (findings 1, 4, 5, 6) and [reaction-plan-external-review-2026-12-17-0420-UTC.md](reaction-plan-external-review-2026-12-17-0420-UTC.md) (findings 2, 3). The text below is the review as received, unaltered.

## Independent retrospective code review

Reviewed original head `aa09b63435d5a25fed6dc92a58a25687b9591690` (already merged). The self-pipe design, PID guard across fork, nonblocking handler writes and reuse of the stop ladder are sensible. I agree with the general first-signal/second-signal policy. GitHub reports six successful workflow runs (ci, coverage, sanitizers, portability, licensing and release-static). I did not independently execute the tests.

**Recommendation: follow-up fixes.** Three P1 and three P2 findings are attached to the relevant added lines. The important distinction is between cancellation as an independent fact and cancellation as the sole cause of termination. In particular, the controller must not lose a signal during its final live poll, a stopped command must not launch isolation work, and a stopped explore trial must not erase a hardware finding already recorded in that trial. Additional issues concern preserving independent trial failures, checking the signal-triggered closing thermal sample, and avoiding contradictory exit-code text.

I read the D2/D5 decisions and the new controller, CLI and search tests. I am not treating the explicitly acknowledged default handling during setup/result writing or the post-last-reap window itself as a new finding. The proposed regressions cover combinations and timing boundaries that are not established by the reported green coverage. Some findings share the underlying issues identified in my review of #107; these are the new cancellation interactions.

Design follow-up: retain the ordinary graceful first stop and immediate second stop, but use a structured run/trial termination reason independent of verification verdict and operational failures. I would prioritize fixing cancellation propagation and preserving evidence over changing grace durations. Review is static, not a claim of runtime reproduction; I did not audit every documentation-only change or check whether subsequent main commits already fix these issues.

6 inline comments
--- INLINE FINDING 1 at src/controller/orchestration.cpp line 988 (line numbers are of the reviewed PR head, not of main)

**[P1] A signal delivered during the last live poll can be lost before reaping.** `RealSyscalls::poll_readable()` deliberately returns an all-false readiness vector on EINTR. If SIGINT interrupts the poll while the last worker exits (or is already waitable), this condition skips the self-pipe even though the handler has written a byte. `tick()` then calls `reap()`, `live_` becomes zero, and `finish()` copies an empty `stop_signal_`; `stress` closes the pipe. This is not just D2's acknowledged window *after* the last reap: the signal arrived while the controller was still supervising workers. Check the self-pipe nonblocking after every poll, including EINTR, before reaping; define an explicit final cancellation observation boundary. Regression: inject a signal byte, make the outer poll return all-false, and make the final worker waitable in that same tick; expect the signal to be reported and its exit code preserved.

--- INLINE FINDING 2 at src/main/cli.cpp line 1032 (line numbers are of the reviewed PR head, not of main)

**[P1] Do not restart workloads after a user requested cancellation.** The controller catches SIGINT/SIGTERM and stops the workers, but this path unconditionally proceeds to `after_isolation()` (line 1054). That function invokes `isolate_findings()` whenever there is a wrong result, and `RealRerunner` spawns fresh workers. Thus a user pressing Ctrl-C (even twice) after a finding can see new load start, with the signal diversion already removed. D2 acknowledges that signals *during* isolation have default behavior, but this is a different case: isolation starts despite an already recorded cancellation. Skip/defer isolation if `report.stop_signal` is set, retain the original findings and exit 5, and explicitly mark the isolation as not performed due to cancellation. Test a finding followed by a first and a forced second signal, and assert no rerunner invocation. This also complements the analogous thermal-stop issue in #107.

--- INLINE FINDING 3 at src/main/trial_runner.cpp line 416 (line numbers are of the reviewed PR head, not of main)

**[P1] Preserve findings from the interrupted trial itself.** Returning `TrialFault::kRun` here bypasses `assemble_result()` and `outcome.verdict`. `Execution::measure()` then classifies that failure as cancellation and discards it. A wrong result (or a corrected hardware error detectable in the trial telemetry) recorded before SIGINT in the *same* trial can consequently disappear from the search report, yielding 130 instead of the promised higher-priority 5. Existing tests that a previously completed finding survives a later stop do not cover this. Carry independent cancellation and fault evidence out of the trial, don't score the partial window, stop the search, and keep the finding/exit-5 priority. Add a scripted trial with a finding and signal in the same report. The equivalent temperature-stop path in #107 has the same underlying problem.

--- INLINE FINDING 4 at src/explore/search.cpp line 187 (line numbers are of the reviewed PR head, not of main)

**[P2] Cancellation is not proof of the cause of an arbitrary trial failure.** This branch rewrites *any* failed trial as signal cancellation if the callback sees a pending signal, even when the runner returned an independent fault (e.g. failure to reap/terminate a worker, telemetry failure or a temperature stop). In particular a cleanup failure concurrent with SIGINT can be represented as a successful graceful cancellation with its diagnostic discarded. Keep a typed cancellation outcome (or separate stop metadata) distinct from unrelated trial errors; preserve both diagnostics when they coexist and explicitly define precedence. Test an independently failing runner plus a simultaneous signal, separately from a runner that actually stopped because of the signal.

--- INLINE FINDING 5 at src/controller/orchestration.cpp line 1016 (line numbers are of the reviewed PR head, not of main)

**[P2] Evaluate the forced closing temperature round before the last worker can be reaped.** The signal path takes a forced sample after the tick's normal `enforce_temperature()` call, then requests Stop, returns to `tick()` and reaps. If the forced round observes a crossing (or sampling refusal) and the workers exit in that same tick, no next tick checks it; `finish()` copies the old `temperature_stop_`. This can produce a signal-only outcome despite the recorded thermal crossing and the 7 > 130/143 precedence. Unlike the intentionally unwatched post-reap sample, this round is explicitly the close of the active load phase. Evaluate it as part of the stop transaction, avoiding duplicate stop/phase writes. Test a scripted closing round crossing with same-tick last reap.

--- INLINE FINDING 6 at src/main/run_result.cpp line 136 (line numbers are of the reviewed PR head, not of main)

**[P2] Don't print a final exit code that is not necessarily the exit code.** `summary_text()` claims 130/143, but `conclude_run()` computes the actual code using findings and temperature precedence (5/7), and writing results can subsequently change it to 4. A run with a finding and SIGINT will print `its exit code is 130` and exit 5. Prefer reporting the stop reason without claiming an exit code, or print the final selected code once after all output operations. Extend the existing output-failure test and add a combined finding/temperature + signal case to verify the text does not contradict the process status.

0 conversation comments
