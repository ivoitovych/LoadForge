# Research: a signal before the run, after the run, and in the last tick

**Written:** 2026-12-17 04:17 UTC
**Tree:** `origin/main` at `b2c0fb7`.
**Question owner:** `docs/journal/34b-graceful-stop.md` D2 and "What is not done", ROADMAP item 38.
**Status:** research. Nothing in `src/` or `tests/` was changed. `docs/research/` is where such pages live (CONTRIBUTING and ADR 0001 give no place).

## 1. The question as it stands in the tree

`stress` catches SIGINT and SIGTERM from just before `Controller::run` (`src/main/cli.cpp:1025-1032`) to the
moment `run` returns (`stop.release()`, `cli.cpp:1043`). Outside that span the default action applies and
ends the process at once, exit 130 or 143 from the shell. 34b D2 chose that and listed three gaps:

| Window | Where | State of the signal |
|---|---|---|
| W1 setup | process start to `stop.install()` (machine read, telemetry probed, journal opened) | default action |
| W2 last tick | after the last tick's look at the pipe, before `release()` | caught, byte written, never read: dropped |
| W3 re-runs | `after_isolation` → `isolate_findings` → `RealRerunner` (`cli.cpp:1065`, `outcome.cpp:101`) | default action |
| W4 writing | `conclude_run` → `summary_text`, `write_results` (`result_files.cpp:47-82`) | default action |

`end_journal` (`cli.cpp:1056`) runs **before** W3 and W4: the journal then says "ended cleanly". `explore`
keeps the pipe for the whole search (`explore_command.cpp:808`) and is outside this question.

## 2. Evidence

### 2.1 How long each window is

Release build, 4-vCPU VM with no sensors, load average 3 to 14 (`uptime`) during the measurements.

| Window | Length | How known |
|---|---|---|
| W1 | **23 ms** from process start to the handlers installed (136 successful `openat` and 267 failed probes, under `strace -f -ttt`, which slows it); first worker cloned 14 ms after the install. A SIGINT sent 20 ms after start, without `strace`, already gave a graceful report ("SIGINT received" at run clock 0.002 s, whole process 61 ms). | measured: `strace` of `stress --test sort --duration 1s --journal j --output json --output-dir out` |
| W1 on a large machine | grows with the number of sysfs files read (CPUs, cache indexes, hwmon chips, thermal zones; the topology and the sensor probe). 34b D2 says "can take a second on a slow machine". | not measured: needs a many-CPU or slow machine; the experiment is the same `strace -ttt` with the install call as the mark |
| W2 | one tick at most (100 ms, `interval_ns`), in practice the few milliseconds between the last reap and the release | derived from `Run::loop`; 34b "What is not done" |
| W3 | **zero** with no finding (`after_isolation` skips it when `wrong_result_count == 0`, `outcome.cpp:104`); with findings, up to `isolation_limit` (16) findings, up to three rungs each, each re-run up to 60 s (`RerunOptions::timeout_ns`, `rerun.hpp:64`). One re-run of one unit is about the cost of a process start plus a unit: 35 ms start to finish for a four-worker one-unit run. | derived from the code; one re-run's cost measured; a finding cannot be made without fault injection, which this audit did not run |
| W4 | **about 5 ms** from the handlers released (1.094 s) to `exit_group` for a one-second run: write `run.json.partial`, fsync, rename, fsync of the directory | measured with `strace -ttt` |

Isolation therefore ranges from nothing to 16 × 3 × 60 s = 48 minutes by the bounds, and about 2 s in the
case of a single flaky unit with three cheap rungs. The 60 s cap is the stuck-re-run bound.

### 2.2 What is lost in each window

| Window | Report | Journal | Result files | Exit code | Other |
|---|---|---|---|---|---|
| W1 | none (no run) | opened and holding no entry, or not yet created; replays as empty or unterminated | none | 130/143 by the shell | no worker exists: nothing to stop. **Nothing measured is lost.** |
| W2 | already printed | terminated; `stop_signal` unset | written | the run's own (0 on a clean run) | the user pressed Ctrl-C and got a normal end with exit 0; no measurement is lost |
| W3 | `run_finished` already printed with the findings (`Run::execute`), so the user saw them | terminated: "ended cleanly" | **not written**: no `run.json`, no CSV | 130/143 by the shell | the isolation outcome (reproduced, clean, not performed) and the summary text are lost; the journal's claim of a clean end hides it. A re-run child may outlive the controller: not determined (the workers set `PR_SET_PDEATHSIG`, `docs/safety.md` "The controller dying"; whether the re-run launcher does is the thing to read in `rerun.cpp`) |
| W4 | partly printed | terminated | the destination is the old file or the new one (rename); `.partial` may remain and the next write removes it (`result_files.cpp:51`) | 130/143 | with a result writer interrupted at the fsync the new file is lost, the old one is intact |

W3 is the one that costs the user something real: a run that found a wrong result, which is the reason the
tool exists, loses the step that says whether the finding reproduces on a fresh process, and the result
files, because the user pressed Ctrl-C during a step that can last a minute.

### 2.3 What the project's documents committed to

34b D2 rejected installing at the start of the command with the reasons "a Ctrl-C then waits in the pipe until
the run begins and stops it at once, a run that starts only to be stopped; and a signal during the re-runs
would have to be read by something". Both are about the **start**. For the end the sentence is "nothing reads
the pipe after the run".
`docs/safety.md` "Ctrl-C and SIGTERM" ends: "What is not caught: a signal before the workers are about to
start ... and one after the run has been reported (the isolation re-runs, the writing of the results) has the
default action". The README and `docs/safety.md` §6 already state it, so W1, W3 and W4 are documented
limits, not surprises.

The independent reviewer's second finding is related: re-runs after a thermal stop restart load on a machine
that was cut short for heat; a separate change is making that skip or defer them. Whatever it decides, W3 only
exists when isolation runs.

### 2.4 Comparable tools

stress-ng: SIGINT terminates stressors and cleans up temporary files (manual); nothing is said about a signal during result output. memtest86+: not
applicable (no process). The rest: not checked (stop-grace page §2.5). No comparison bears on W1 to W4.

## 3. Options

| # | Option | Cost | Breaks | Reversible | Forecloses |
|---|---|---|---|---|---|
| A | Do nothing; keep the documented limits | none | W3 loses a finding's isolation and the files | yes | nothing |
| B | Install at the start of the command (34b's rejected option), covering W1 | one move | a Ctrl-C in W1 is deferred until the run starts and then stops it, or the setup polls the pipe in every probe loop: a user waits up to a second for a Ctrl-C that today works at once; nothing is lost in W1 now | yes | immediate exit in setup |
| C | Keep the handler through W3: the re-run step reads the pipe between re-runs and while waiting for one; on a signal the remaining findings are marked not isolated ("interrupted by SIGINT"), the results are still written, and the exit code is 130/143 | the `StopSignals` object outlives `after_isolation`; `isolate_findings` takes a "stop asked?" predicate; the re-run's wait polls the pipe | the claim "a re-run is one process to the end" | yes | W3 default action |
| D | Block SIGINT and SIGTERM around W4 (`sigprocmask`), then unblock: a signal that comes during the write is delivered after it | one new seam call (`src/platform/syscalls.hpp` has `sigaction` calls only); a mask is inherited across `fork`, harmless here: no child is made in W4 | a Ctrl-C waits ≤ 5 ms | yes | nothing |
| E | After `release()`, read the pipe once without waiting; a byte sets `report.stop_signal` | five lines | nothing | yes | W2 as it is |
| F | Release the handler at the first signal seen in W3, so a second signal has the default action | one call | nothing | yes | the escape hatch is kept |

## 4. Conclusion

**Strong: W1 stays as it is.** Nothing is lost there (no worker, no measurement) and the default action is
the fastest answer; B costs the user the immediate Ctrl-C to fix a loss that does not exist. Document W1 as
settled (34b D2's reasons stand).
**Strong: C with F is worth doing.** W3 loses the one thing the tool must not lose, it is the only window that can
be long (seconds to minutes), and the cure is additive. **Strong: E**, as it costs five lines and makes the
exit code agree with what the user did. **Moderate: D**; W4 is 5 ms and the destination file is never half
written (rename), so D is cheap insurance, not a repair; it is the lowest priority and can wait for
a seam call to exist for another reason.
Order by value: C+F, E, D, then the documents.

**What stays with the owner:** nothing the evidence cannot settle. The one measurement not made here is W1 on a
machine with many CPUs and sensors; if it is above one second there, W1 is still not worth covering, but the
documents should say "up to N s".

## 5. Implementation brief

1. `src/main/cli.cpp` (the stress path, lines 1043-1066): move `stop.release()` to after `after_isolation` returns; keep
   `end_journal` where it is. After the run returns, read the pipe once without waiting
   (`StopSignals::poll()`, or the accessor the controller uses) and, if a byte is there and
   `report.stop_signal` is unset, set it from the byte (option E).
2. `src/main/outcome.cpp` `after_isolation`: take a `std::function<std::optional<int>()> stop_asked`.
   `isolate_findings` (`src/controller/isolate.{hpp,cpp}`) calls it before each finding and before each rung; on a signal it
   stops and marks every finding it did not isolate with `RerunOutcome::kNotPerformed` and the detail
   "interrupted by SIGINT". It sets `report.stop_signal` if the run's own report did not carry one.
   `conclude()` is then called as usual: `summary_text` and `write_results` run, the exit code ranking in
   `outcome.cpp:64-80` gives 130/143 below findings (5).
3. `src/controller/rerun.cpp` (`RealRerunner`): the wait for the child's result polls the stop pipe's read end
   with the descriptor it already polls; on a byte it kills the child (SIGKILL) and answers `kNotPerformed`.
   Read `rerun.cpp` first to confirm where the wait is; if it is a blocking wait with a timeout, the bound
   without this step is one re-run (35 ms typical, 60 s at most) and the step can be left out.
4. At the first signal seen after the run, call `stop.release()` (option F): a second signal then has the default action.
5. Option D, if taken: add `block_stop_signals()` and `unblock_stop_signals()` to `Syscalls`
   (`src/platform/syscalls.hpp`, `real_syscalls.cpp`, the fakes), call them around `write_results` in `conclude_run`.
6. Tests: a fake `Rerunner` that raises the stop on its second call (`tests/unit/main/outcome_test.cpp`): three findings, the
   second isolation sees the stop, the third is not performed, the result is still written, the code is 130; a
   real-binary test in `tests/supervision/graceful_stop_test.cpp` with a fault-injected finding (the existing
   `faulty_worker` catalogue, `tests/supervision/faulty_worker.cpp`) and SIGINT during the re-run: `run.json` exists and the
   unisolated finding says so; a fake `Syscalls` test that W2's byte is read and gives the code.
7. Documents: `docs/safety.md` "Ctrl-C and SIGTERM" (the last paragraph: W1 and W4's limits; W3 covered),
   README exit-code table, `docs/journal/` a fragment closing 34b D2's "not done", ROADMAP item 38. No schema
   change; if the page on `ended_by` is taken, a signal in W3 uses `ended_by.code = signal` with `at_ns` after the run.
