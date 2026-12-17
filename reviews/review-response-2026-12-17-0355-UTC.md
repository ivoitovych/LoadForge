# Independent review response, pull request #107: the temperature ceiling

- **Received:** 2026-12-17 03:55 UTC, on the pull request, state COMMENTED.
- **Reviewed:** commit `b01092f69510ceb8489878392a1b03fc6dfdf07c` (already merged).
- **Method, as the reviewer states it:** static reading of the source; no tests were executed by the reviewer.
- **Reaction:** [reaction-plan-external-review-2026-12-17-0420-UTC.md](reaction-plan-external-review-2026-12-17-0420-UTC.md). The text below is the review as received, unaltered.

## Independent retrospective code review

Reviewed original PR head `b01092f69510ceb8489878392a1b03fc6dfdf07c` (already merged). The basic design is sound: a single timeline as the source of truth, baseline admission, per-sensor transition reporting, and reuse of the existing stop ladder. I would retain D1–D5's overall direction. GitHub reports six successful workflow runs (ci, coverage, sanitizers, portability, licensing, release-static); I did not independently execute the tests or validate physical hardware.

**Recommendation: follow-up fixes before relying on this ceiling as an operational safeguard.** Three P1 findings are attached to the relevant lines: (1) unbounded sampling cadence undermines both the ceiling and the 10 s blind allowance, (2) post-run isolation may restart unmonitored load after a thermal stop, and (3) a thermal stop masks candidate findings in explore. These are control-flow findings from the original PR and surrounding source, not reproduced runtime failures. They are distinct from the explicitly accepted D2 sensor-selection policy and D6 grace trade-off.

On the open design questions: I favor a bounded emergency-specific grace (document and test the worst-case stop latency); a structured run-level termination reason separate from the verification verdict (clean verification of completed work is not completion of the requested run); and deferring exclusions until hardware evidence, then making them explicit and visible. D6's deliberate treatment of post-deadline crossings and the final post-reap sample is understood, not a finding here.

This is a COMMENT review, not a request to change an already-merged PR. I have not audited every documentation-only change, executed tests locally, or checked whether subsequent main-branch commits already address these issues.

--- INLINE FINDING 1 at src/controller/orchestration.cpp line 1248 (line numbers are of the PR head b01092f, not of main)

**[P1] Bound the thermal watchdog independently of a user-selected telemetry interval.** `enforce_temperature()` returns here until a new round exists, and `take_round()` schedules rounds using `sample_interval_ns`. Both CLI parsers accept intervals far longer than the 10 s blind allowance (e.g. `--sample-interval 60s`). A 30 s run can therefore start at 45 C, lose all sensors or cross 90 C immediately, and continue for its entire duration before the next forced round. The advertised ceiling is still marked enforced. Reject a sampling interval incompatible with the safety policy (including controller API callers), or cap the actual sampling cadence and size the timeline accordingly; also evaluate freshness on controller ticks rather than only when a new round arrives. Add deterministic tests for a long interval with a crossing and with complete sensor loss. The existing strict `>` boundary in D5 is a separate intentional choice.

--- INLINE FINDING 2 at src/main/outcome.cpp line 28 (line numbers are of the PR head b01092f, not of main)

**[P1] Do not launch unmonitored isolation workloads after a thermal stop.** A run with a wrong-result finding and `temperature_stop` still reaches `run_stress()` → `after_isolation()` (outcome.cpp:94–106) → `isolate_findings()` → `RealRerunner::rerun()` (rerun.cpp:63–116). The rerunner spawns a fresh workload outside the controller's temperature watch; the journal has already been closed. This can put load back on a machine that just hit the ceiling or whose sensors are unreadable. Keep the original finding and exit-code-5 precedence, but skip/defer the isolation ladder on a thermal stop, with an explicit not-performed reason, or put isolation under the same safety guard. Regression: a wrong result followed by a thermal stop must retain the finding and exit 5 without invoking the rerunner. Also consider enforcing the configured ceiling during isolation after otherwise normal runs.

--- INLINE FINDING 3 at src/main/trial_runner.cpp line 366 (line numbers are of the PR head b01092f, not of main)

**[P1] Preserve hardware findings when a trial also hits the ceiling.** This new early return executes before `assemble_result()` and before `outcome.verdict` is populated. A candidate that produces a wrong result and then crosses the ceiling becomes only `TrialFault::kRun` (exit 3); its actual finding is lost to the explore verdict path. This conflicts with the documented explore exit 5 for findings and the reasoning in D7 that a hardware finding is more important than a thermal stop. Reject scoring the truncated trial and stop the search as D10 intends, but retain/report the finding and propagate exit 5 when both conditions occur. A regression should combine a real/scripted finding and the thermal stop in the same trial, assert no score or subsequent candidate, and assert the finding remains visible.
