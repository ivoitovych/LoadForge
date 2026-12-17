# Research: why a run ended, and the verdict of a stopped run

**Written:** 2026-12-17 04:16 UTC
**Tree:** `origin/main` at `b2c0fb7`.
**Question owner:** `docs/journal/34a-temperature-ceiling.md` D8, `docs/journal/34b-graceful-stop.md` D6, ROADMAP items 43 and 47.
**Status:** research. Nothing in `src/` or `tests/` was changed.
**Where this page lives:** `docs/research/`. CONTRIBUTING and ADR 0001 say nothing about where such pages belong; a new directory keeps them apart from `docs/journal/` (what was decided while building) and `reviews/` (audits of the tree).

## 1. The question as it stands in the tree

Two questions were left open with the same cause.

1. Should the result carry a run-level reason for the end (`ended_by`)? Today it does not.
   `RunResult` (`src/controller/results/result.hpp`, `kSchemaVersion = 3`) holds `schema_version, mode,
   elapsed_ns, fingerprint, capabilities, signature, workloads, workers, observers, verdict`. It holds no
   requested duration and no reason. The facts exist in `RunReport`: `temperature_stop`, `stop_signal`,
   `stop_forced` (`src/controller/report.hpp:228-236`) and are dropped when `to_run_result` builds the result.
   Stop text is appended to each worker's `termination` instead (`src/main/outcome.cpp:28-36`; 34a D8 (c)).
2. Should a stopped run's verdict be `incomplete`? Today `derive_verdict`
   (`src/controller/results/verdict.cpp`) looks at the checks only: findings, then incomplete (no workload,
   a check not performed, an unchecked tally, a worker whose fate is not clean, a blind error counter), then
   corrected errors, then clean. A run stopped by SIGINT after 3 s of 60 s, with every unit checked and every
   worker exited with 0, is `verdict: clean` and exits 130. The ceiling's stop is `verdict: clean` and exits 7.
   The console prints the reason on the line under the verdict (`src/main/run_result.cpp:126-138`).

An independent reviewer's opinion of 2026-12-17: a "structured run-level termination reason separate from the
verification verdict (clean verification of completed work is not completion of the requested run)".

## 2. Evidence

### 2.1 What the code does now, every place that reads the cause of the end

| Place | What it does | Pointer |
|---|---|---|
| exit code | ranking 5 (findings), 7 (ceiling), 4, 130/143 (signal), 3, 6 (incomplete with a verified worker), 0 | `src/main/outcome.cpp:64-80`; README; `docs/safety.md` §6 |
| console | `verdict: <words>`, then `ended by the temperature ceiling: ...` or `the run was stopped by SIGINT: its exit code is 130` | `src/main/run_result.cpp:126-138` |
| result files | worker `termination` text only; no run-level member; `schema_version` first | `src/main/outcome.cpp:28-36`; `docs/result-schema.md` |
| journal | the controller appends an entry at the stop with the phase `ceiling 90 C reached: <sensor>` or `stopped by SIGINT`, then `done`; `Ending` (`kEmpty, kTerminated, kUnterminated, kTornTail, kCorrupt`) says how the **journal** ended, not the run | 34a D9; 34b D6; `src/controller/journal/format.hpp` |
| `explore` | `ControllerTrialRunner` turns both stops into `TrialFault::kRun`: the trial has no score | `src/main/trial_runner.cpp:416-427` |
| `explore` report and exit | the search "was stopped by SIGINT", exit 128+n | `src/main/explore_command.cpp:601,726` |
| a run that ends because every worker left | not stated anywhere as a reason; the loop ends when no worker is live (`live_ == 0`, `orchestration.cpp`) | not determined whether the report can say it; the brief makes it a code of its own |

A run's `incomplete` today therefore means "nothing was found, and something was not checked or did not finish".
A killed worker produces it: the frozen-worker run of the stop-grace page ended `verdict: incomplete`, exit 130.

### 2.2 What the project's own documents committed to

- `docs/result-schema.md` "Versioning": `schema_version` is the first member of every rendering; "a reader of a
  result **refuses a version it does not know**". Version 2 and version 3 each added fields and each bumped.
  So an additive member is still a bump: a reader written for 3 must not guess at 4.
- `docs/safety.md` §6 and the README: "the exit code and that line outrank the verdict". The documents
  already tell the user that `clean` is not the whole story for a stopped run.
- 34a D8 and 34b D6 recorded both questions and made neither change, because `RunResult` and the verdict are
  contracts (ADR 0004; "VerdictContract").
- Readers of `run.json` in the tree: none outside tests (`grep` for `run.json` in `src/`: the writer and the
  `--output-dir` message). Compatibility therefore concerns the owner's scripts and the files already
  written, not code in this repository.

### 2.3 How comparable tools separate the two

| Tool | Finding | Source read |
|---|---|---|
| stress-ng | The exit status describes the stressors' state and the harness (0 success, 2 a stressor failed, 5 a stressor killed by an unexpected signal, 7 metrics untrustworthy), separate from any wish to run for the whole time. A stop by SIGINT or SIGALRM is not itself an exit status. | the manual, `stress-ng.1`, upstream master, through a summarising fetch tool |
| memtest86+ | `maxpasses` ends the run with a final log line; Escape exits the test and reboots: a stop is an action, not a result. The machine-readable log has an event type per line. | README |
| mprime/Prime95, stressapptest, fio, y-cruncher, HPL | not found or not checked (see the stop-grace page, §2.5) | |

The comparison is thin. What it does show is that no tool reads a verification result and a stop reason as one
value; stress-ng's separate codes are the nearest example.

### 2.4 Is `incomplete` a verdict or a separate axis

`incomplete` is a statement about the **checks**: the harness could not tell. A stopped run whose units were
all checked and passed is not that: every unit that ran was verified and clean. What is missing is time, not
verification. Merging the two would make `incomplete` mean two things (a check not performed; a run cut
short) and `exit 6` ("a check not performed") would no longer say which. The cost of keeping them apart is
that a reader of the verdict alone is misled; that is a presentation problem, and the cure is to put the
reason beside the verdict in every rendering, not to change what the verdict says.

## 3. Options

| # | Option | Cost | Breaks | Reversible | Forecloses |
|---|---|---|---|---|---|
| A | Do nothing | none | a script reading `run.json` sees `clean` for a run cut at 3 s | yes | nothing |
| B | A stopped run's verdict becomes `incomplete` (change `derive_verdict`) | a verdict contract change; exit code 6 for verified workers would then also mean "stopped" unless ranking is kept | every consumer of `incomplete` that reads it as "a check could not be made"; the 130/143/7 ranking already outranks it | yes, but results written under it stay | a verdict that says only what was checked |
| C | A fifth verdict, `stopped` | verdict contract, CSV and JSON, exit mapping | a reader of four verdicts; "findings" found before the stop must still win, so `stopped` sits below findings and above `corrected_errors`, which hides corrected errors | no, once written | a clean four-value axis |
| D | Separate axis: add `requested_duration_ns` and a run-level `ended_by`; the verdict is unchanged; schema version 4 | one struct, two writers, schema document, tests; a bump | nothing already written; readers written for 3 refuse 4 (by design) | additive; a field can be dropped at the next version | nothing |
| E | D, and a console line above the verdict | one line | nothing | yes | nothing |
| F | D and E, and replace the per-worker `termination` suffix with the run-level member | removes a duplicate | scripts reading the suffix | yes at the next version | the suffix; keep it for one version |

## 4. Conclusion

**Strong: D with E; keep F for the version after.** `incomplete` stays about the checks (§2.4). The
reason a run ended and the time it was asked to run become fields of their own beside the verdict, in the result and on the console.
The deciding facts: a bump is the project's own rule for any change (§2.2), no code in the tree reads
`run.json`, the per-worker text stays for one version, and nothing already written is invalidated.
B and C are rejected because they change a contract and merge two statements; they are not foreclosed
(they can be taken at version 5 if the owner prefers them after seeing D's output).

**What stays with the owner:** only the wording, if there is a preference: the code names in the brief
(§5) and the console line. The experiment that would settle a preference: print the proposed console line for a run stopped by SIGINT, the ceiling, and a signal during the
stop, and read it as someone who sees only that output.

## 5. Implementation brief

**Schema (`docs/result-schema.md`, version 4).** Add two members after `elapsed_ns` and before `verdict`:

```
requested_duration_ns   unsigned            what the run was asked for (config.run.duration)
ended_by                { code, words, ... }   mirrors verdict { code, words }
  code: "deadline" | "signal" | "temperature_ceiling" | "temperature_unwatched" | "workers_gone"
  signal             unsigned | null        the signal number, when code is "signal"
  forced             bool                   a second signal killed the workers at once
  at_ns              unsigned | null        into the run (the controller's elapsed time), for the two temperature codes and "signal"
  sensor             string | null          temperature_ceiling only: "thermal.core 3 (hwmon:coretemp)"
  celsius            number | null          the reading that crossed
  ceiling_c          unsigned | null
  blind_ns           unsigned | null        temperature_unwatched only
```

`workers_gone` is the case where the run ended because no worker was left before the deadline; check
`Run::tick`'s exit on `live_ == 0` and set the code from the report (`elapsed_ns < requested_duration_ns`
with no stop recorded). The CSV needs no new column: it has one row per leaf of the document tree
(`schema_version, field, value, status, reason, source_path, detail, remediation`), so the members appear
as `ended_by.code`, `ended_by.words`, and so on. Bump `kSchemaVersion` to 4 (`result.hpp:50`), say in the
Versioning paragraph what 4 adds, keep the line that readers refuse an unknown version.

**Code.**
1. `src/controller/results/result.hpp`: add `struct EndedBy` (an enum `EndCode`, the fields above, `describe(EndedBy)` giving the words) and `RunResult::requested_duration_ns`, `RunResult::ended_by`. Do not touch `derive_verdict`.
2. `src/main/run_result.cpp` (`to_run_result`): fill both from `RunReport` (`temperature_stop`, `stop_signal`, `stop_forced`, `elapsed_ns`) and from the configuration's duration.
   The code order when several apply: the temperature stop and the signal are both recorded if both occurred; `code`
   is the first cause in time (`at_ns`); keep the later one in the words.
3. `src/controller/results/document.cpp` (JSON built near line 548; the CSV follows the document tree): the two members.
4. `src/main/run_result.cpp` `summary_text`: print `run: ended by <words>` above `verdict:`; for a signal or the ceiling add
   `(<elapsed> of <requested>)`. Keep the two existing lines under the verdict for one version, or fold them into the new line and update the tests that match them.
5. Keep `src/main/outcome.cpp:28-36` (the per-worker suffix) and the exit-code ranking unchanged.
6. `src/main/trial_runner.cpp:416-427`: replace the two special cases by one `ended_by.code != deadline` check that keeps today's two messages; the exit-code path in `explore_command.cpp` is unchanged.

**Tests.** `tests/unit/main/run_result_test.cpp` (the three codes, the two together, `workers_gone`, `deadline`);
`tests/unit/main/outcome_test.cpp` (exit codes unchanged); `tests/unit/main/trial_runner_test.cpp` (still `kRun`);
`tests/unit/reporters/console_test.cpp`; the JSON and CSV tests under `tests/integration/reporters` (the new
members, the version 4 line, the CSV rows, and that a reader of 3 refuses it); `tests/supervision/graceful_stop_test.cpp` and
`temperature_test.cpp` (a real stop writes `ended_by` and the verdict is still `clean` when every unit was checked).

**Documents.** `docs/result-schema.md` (version, members, and one paragraph: "`ended_by` says why the run
stopped; `verdict` says what was checked"); `docs/safety.md` §6 and the README (the verdict and the end are two
statements); `docs/journal/` a fragment; ROADMAP items 47 and 43; 34a D8 and 34b D6 get a pointer
to the fragment, as their questions are answered.
