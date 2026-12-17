# Journal fragment 35 — the weekly mutation sweep: why 18 of its 70 units could not finish

**Written:** 2026-12-17 05:00 UTC
**Change:** `tools/mutation-gate.py` (`--collect`, the empty executable, the timeouts), `tools/mutation-shard.py` (`runs`), `tools/mutation-slices.txt` (new), `.github/workflows/mutation.yml`, `src/controller/results/{CMakeLists.txt,build_flags.hpp.in,fingerprint.cpp}`, `tests/unit/main/{cli_test,cli_schedule_test}.cpp`, `tests/tools/test_tooling.sh`

The `mutation` workflow has failed on `main` every week since 2026-10-26. Of 70 units, 18 failed for a reason that is not a surviving mutant, and a survivor could not be read from any of them. The logs of the run of 2026-12-14 were read, each failure reproduced on a 4-core machine with the pinned Mull 0.34.2 (the same `mull-runner-18` and `/usr/lib/mull-ir-frontend-18` as CI), and fixed. Four classes, four causes.

## Class 1 — nine units: "the 1563 test(s) every mutant runs created 21 process(es)"

**Cause.** Ten tests in the shared unit-test program fork and are not named `RealProcess*`: all in `tests/unit/main`, all running real workers through the `loadforge` binary (`stress_test(...)` or the schedule and journal commands). Found as the message says, one test at a time under `strace -f -e trace=fork,vfork,clone,clone3` (counting what the shard script counts: a call of those four without `CLONE_THREAD` in it, so a thread is not a process):

| Test | Processes |
|---|---|
| `CliStressTest.ATestRunsRealWorkersForRealAndReportsWhatTheyChecked` | 2 |
| `CliStressTest.ATestsCeilingOnAMachineWithNoSensorIsRefusedBeforeAnyWorkerStarts` | 2 |
| `CliStressTest.WithoutWorkersOrAFootprintATestTakesOneWorkerPerCpuTheProcessMayUse` | 4 |
| `CliStressTest.ARunThatSamplesNothingStatesWhatTheMachineOffersInItsBannerAlone` | 2 |
| `CliStressTest.AVerifiedRunSamplesTelemetryAndWritesTheResultWhenAskedTo` | 2 |
| `CliSchedule.AMixedRunRotatesTheWorkersAndKeepsVerifyingAndSaysSo` | 2 |
| `CliSchedule.ACyclingRunRaisesAndLowersTheLoadOfOneWorkload` | 2 |
| `CliSchedule.TheCyclingOfCoresPausesSomeWorkersAndNotOthers` | 2 |
| `CliJournal.ARunWritesItAndTheNextOneSaysHowItEnded` | 2 |
| `CliJournal.ARunThatWasKilledLeavesAJournalTheNextRunKeepsAndNames` | 1 |

(21 in all. The nine units are the ones whose tests are in the shared program: config, controller, core, main, platform, reporters, resources, topology, worker.) They were written after §2.28 and none was checked against the name; the check runs only in the mutation workflow, so nothing before the first scheduled run could have said so.

**Decision: rename, do not restructure.** The project's rule is written down (CONTRIBUTING.md, §2.28: a test that creates a process goes in a suite named `RealProcess*`), and each of the ten asserts something about a real worker's start, run and end, which a fake worker would not show. The suites are now `RealProcessCliStressTest`, `RealProcessCliSchedule`, `RealProcessCliJournal`; nothing else in the tree names them (only dated history). After the change `check-processes` on the program says: 1553 tests every mutant runs create no process; 33 `RealProcess*` tests each create one.
*Rejected:* restructuring them to run a fake worker in process (moves their assertions from "a real worker did it" to "a fake did", and the same behaviour is already covered by the in-process tests of the pieces); a list of excluded tests (§2.28 rejected it).
**Not measured:** what the ten tests killed that the rest do not. If the `main` or `controller` units now report survivors in `run_stress`, `schedule` or `journal` code, that is where they went; the exclusion ladder of IMPLEMENTATION §2.6 (move the decision above the seam into a function the in-process tests call) is the remedy, per §2.28.

## Class 2 — `controller` and `core`: `error: unknown argument: '-g\'`

**Cause.** `LOADFORGE_BUILD_FLAGS` was a `-D` on the compile of `src/controller/results/fingerprint.cpp`, its value the compile flags with spaces in them (`-fpass-plugin=... -g -grecord-command-line -g -ffp-contract=off`), backslashes and quotes stripped. Reproduced by compiling that file with the old definition: with the Mull plugin on the command line the compiler prints exactly the CI's errors (`unknown argument: '-g\'`, `unsupported argument 'off"'`, `missing terminating '"'`); without the plugin the same command is silent, so it is the plugin that takes the value apart again. `core` showed the same errors: it is swept with the controller's code in the same program.
**Fix.** The flags are a string literal in a header generated at configure time (`generated/controller/results/build_flags.hpp`, from `build_flags.hpp.in`), so no command line carries them. Backslashes and quotes are escaped instead of dropped, which also makes the fingerprint record what the build was given. `LOADFORGE_GIT_COMMIT` is one word and stays a `-D`.
**Test.** `tests/tools/test_tooling.sh` configures the real project with `CMAKE_CXX_FLAGS='-Wall -g -DWORD="two words"'`, compiles the header and reads the literal back; and checks no compile command defines the macro.
*Rejected:* quoting the `-D` differently (the plugin's re-parse, not CMake's quoting, is what breaks, and what it breaks on is not specified); dropping the flags from the fingerprint (it is the one record of how a result's binary was built).

## Class 3 — five units cancelled at the hour: workloads fft, graph, raytrace, sparse, stencil

**Cause: the sum.** The unit's executables (determinism, fault-injection, oracle, property, unit) were swept one after another in one job, and each mutant runs all of an executable's tests. A run costs about (mutants) × (the executable's unmutated run) ÷ 4 workers. From the CI logs, in minutes of Mull's "Running mutants": fft 15 + 4 + 19 + 12 (four of five executables, 50 minutes, then the hour ran out); graph 20 + 12.5 + 18 (three, 51 minutes); sparse 39 + 1.5 + 9.5; stencil 28.5 + 6 + 4; raytrace's log shows no executable finished. The unmutated runs on the runner (warm-up lines): fft 12.4, 4.9, 22.3, 16.7 s; graph 19.6, 15.6, 23.5 s; sparse 36.1, 1.7, 10.7 s; stencil 31.5, 7.2, 6.2 s. Not a hanging mutant (the per-mutant floor of 20 s is far below 10 × these baselines, and every run that finished reported); not set-up (the runner took one to four minutes to install, build and run the gate's own checks; §1.26's estimate of ten was high). The estimate of §1.26 assumed a suite of under half a second; the workloads' determinism, oracle and property programs run for tens of seconds.

**Measured here.** Reproduced the CI figure: the fft fault-injection program, 120 mutants, 28 survivors, 246 s locally against 260 s on the runner (4 m 19.6 s in the log). With `--gtest_fail_fast` on the test program the same run took 115 s and produced a byte-identical report (`diff` of the sorted IDE reports, 120 mutants, 28 survivors). A mutant killed by its first failing test no longer waits for the others; survivors still run everything, so the gain is the share of mutants killed, and how early.

**Fix.**
1. **One job per executable (a "run"), one judge per unit.** `mutation-shard.py runs` expands the plan's units into runs (180 today; GitHub's matrix limit is 256). A run builds one target, checks `RealProcess*` against it, and keeps Mull's report (`mutation-gate.py --collect DIR`: parsed, reconciled, cross-checked and held to the scope, not judged). The `judge` job of each unit downloads that unit's reports and runs the gate over them with `--report-dir` (the merge by mutant the gate already had), and refuses a unit with a report missing. The `verdict` job needs the judges too. The gate cannot judge a single run: a mutant one executable misses another may kill.
2. **Slices.** An executable too slow for one job is cut into `N` slices with GoogleTest's own sharding (`GTEST_TOTAL_SHARDS`, `GTEST_SHARD_INDEX` on the job, inherited by Mull's test program), listed in `tools/mutation-slices.txt` with the reason in its header; the plan refuses a line naming a target no unit runs. Shown on the fft fault-injection program, 2 slices: each slice alone leaves 50 and 41 survivors, the merge of the two leaves 28, exactly the unsliced survivors; the judge's verdict on the merge is "28 unexplained", the same.
3. **`--gtest_fail_fast`** for every mutant's tests (above).
4. A stale report in the report directory is removed before Mull runs.
*Rejected:* a longer job limit alone (sparse's determinism program alone took 40 minutes, and a program whose baseline is two minutes cannot be warmed up in two); an optimised build for the sweep (changes the mutants and the survivors being killed from the last sweep, which are keyed by location; Mull's own guidance is an unoptimised build); a per-test selection (Mull 0.34 runs a program, not a test); a lower per-mutant timeout (it is `max(10 × baseline, floor)`; the factor is not an option, and a lower floor turns hangs into slow kills, §1.26).
**Not verified in CI.** The workflow was checked as YAML and each step's shell was run by hand against the real Mull; no Actions run was possible from here. The slice counts for the heaviest programs are set from the locally measured baselines scaled by the ratio between local and CI times of the programs measured in both (about 1.5 to 3, the local machine being shared); re-measure on the first run: a run that hits the hour wants a line in `tools/mutation-slices.txt`.

## Class 4 — four units that failed otherwise

| Unit | Cause | Fix |
|---|---|---|
| `workloads-sort`, `workloads-adaptive_mesh`, `verification-oracle-raytrace` | `mull-runner-18 exited 1`: "Original test failed (warmup run), status: Timedout" at 2 m 0.1 s. Mull's `--timeout 120000` bounds the unmutated warm-up and baseline, and these programs' unmutated run is longer (sort determinism: 39.5 + 58.3 + 9.9 + 8.6 s and more tests after them; adaptive_mesh determinism: 86.7 + 8.5 s and more; raytrace fault-injection: 19.2 + 43.4 s and more). Locally (shared machine) sort determinism takes 202 s, adaptive_mesh determinism 194 s, raytrace fault-injection 254 s. | `RUN_TIMEOUT_MS` 600 s (costs nothing when healthy; a baseline that hangs costs ten minutes where it cost two), and these programs sliced (`tools/mutation-slices.txt`), so each slice's baseline is a share of that. A single test of 58 s bounds how much slicing can do. |
| `workloads-mixed` | `expected report .../1-loadforge_fault_injection_workloads_mixed_tests/mutation.txt does not exist`. The determinism program reported its 108 mutants; the fault-injection program holds none of the unit's mutants, and Mull then prints `[info] No mutants found. Mutation score: infinitely high` and writes no report at all (the exit code is 0). The gate read the missing report as a malformed run and failed the unit. | The gate takes that line, with no report written, as a program with nothing to judge (`run_mull` returns none; a marker file in `--collect` mode), the others being judged as before. A unit in which no program holds a mutant still fails ("nothing was swept"): a Mull configuration that matches no code must not become a pass. A report left by an earlier run is deleted first, so a run that writes none cannot be judged on the old one. Reproduced and shown on the real Mull: determinism 108 mutants (37 survived it), fault-injection none, oracle 108 (37). |

That the mixed workload's fault-injection program holds none of the unit's mutants was not investigated (it may be that its tests reach none of the code, or that none is linked); not for this change.

## Traps found on the way

- Mull writes nothing and exits 0 for an executable with no mutants in the configured paths; and `Surviving mutants:` is only printed when there is a report. Read the text, not the exit code.
- `mull-runner` takes its configuration from `MULL_CONFIG` at **run** time as well as at compile time, so one build compiled with the union of several units' paths serves each of them with its own runner configuration (used here to measure five units from one build). The unit's own paths must still be in the compile-time configuration.
- The gate captures Mull's output and prints it when Mull finishes: a job that is cancelled shows nothing of how far it got. This is why the raytrace log of 2026-12-14 has no numbers.
- `tests/tools/test_tooling.sh` has eight failures in this container that are not from this change (the DCO and identity tests: the repository's own pre-commit hook refuses the test's throwaway commits). Same eight before and after.
- `mutation_integration.sh` leaves `GTEST_*` alone, and a run with `GTEST_TOTAL_SHARDS=1` is not sharded (`total_shards > 1` is the test GoogleTest makes), so the unsliced runs carry the variables harmlessly.

## Not done

- No GitHub Actions run of the new workflow. The first scheduled run is the test of slice counts and of the judge's artifact handling (`download-artifact` with a `pattern`, one directory per artifact).
- Under Mull here, on a machine with a load average of 15 to 19 (other builds running beside it), only: the mixed unit's determinism, fault-injection and oracle programs, the fft fault-injection program (plain, fail-fast, and two slices), and the integration test. The mixed property and unit programs, and a `controller` unit sweep with the renamed tests, did not finish before the 30-minute limit of the shell. The graph, sparse, stencil and raytrace workloads were not run.
- Survivors: none were killed or allowlisted here; that is a separate change.
