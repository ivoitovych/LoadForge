# Journal fragment 39 — why a run ended: `ended_by`, schema version 4

**Written:** 2026-12-17 09:00 UTC
**Work item:** the brief of `docs/research/ended-by-and-the-verdict-of-a-stopped-run-2026-12-17-0416-UTC.md` (option D with E), answering `docs/journal/34a-temperature-ceiling.md` D8 and `docs/journal/34b-graceful-stop.md` D6.
**Branch:** `feature/ended-by`, from `fix/signal-review-findings` (it builds on the change that took the exit code off the summary line).
**Change:** `src/controller/results/{result.hpp,document.cpp}` (contract: schema 4), `src/controller/{report.hpp,orchestration.cpp}`, `src/main/{outcome,run_result,trial_runner}.*`; tests; `docs/result-schema.md`, `docs/safety.md`, `README.md`.

## What is done

- `RunResult` carries `requested_duration_ns` and `ended_by { code, words, signal, forced, at_ns, sensor, celsius, ceiling_c, blind_ns }`; `kSchemaVersion` is 4. The verdict, its derivation, the exit codes and the per-worker `termination` text are untouched.
- The console prints `run: ended by <words> (<n> s requested)` above `verdict:` for every run; it replaces the two lines that followed the verdict for a ceiling stop and a signal.
- The report records when the deadline was reached and when the first signal was taken up (`RunReport::deadline_at_ns`, `stop_signal_at_ns`), so that the first cause in time can be told.
- The CSV needed no change: its rows follow the tree, so the members are `ended_by.code` and so on.

## Where the brief was corrected

### D1. `workers_gone` is the absence of every cause, not `elapsed < requested`

The brief says to set the code from `elapsed_ns < requested_duration_ns` with no stop recorded. A run whose last worker leaves 1 ms before the deadline, or whose stop takes the grace period and ends after the requested time, would be told apart by a threshold that means nothing. The controller knows: the tick that reaches the deadline is one place in `Run::tick`, and the report now says so (`deadline_at_ns`). `workers_gone` is a report with no deadline, no signal and no ceiling.

### D2. The signal had no time in the report; the deadline had none either

`at_ns` for a signal and "the first cause in time" need both. They are two additive optional members of `RunReport`, set where the stop is requested (`Run::tick`, `Run::stop_for_signal`). At a tie the ceiling wins, then the signal, then the deadline: the same order as the exit codes, so the code of `ended_by` and the exit code do not point at different causes.

### D3. The explore trial's two checks collapse to `ended_early`, not to `code != deadline`

The brief says to replace them with one `ended_by.code != deadline` check. That would also make a trial whose workers all left early (`workers_gone`) a cut-short trial, and a trial without a score is a change of behaviour nobody asked for. The two checks are now one function, `ended_early(report)`, the ceiling or a signal, which `finish_run` already used; `workers_gone` stays what it was.

### D4. The words are the producer's sentence

`words` is built in `to_run_result` from the report (`ended_by_of`), like a worker's `termination`: the results library does not learn the ceiling's or the signals' vocabulary, and the sentence the console prints and the result stores are the same bytes. When more than one cause occurred the later ones follow in the words ("; then also SIGINT, 14.000 s into the run") and in nothing else.

### D5. The deadline line is printed for every run

The brief says a signal or the ceiling add the elapsed time; the line itself is printed for every run, deadline included ("run: ended by the deadline (60.000 s requested)"), so that its absence is never a message and a reader of the console learns where to look.

## Left as the brief left it

- The per-worker suffix stays one more version, and is not removed.
- ROADMAP items 43 and 47 are not edited by this change (the roadmap is updated in the change that lands this one).
