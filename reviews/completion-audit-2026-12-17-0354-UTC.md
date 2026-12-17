# Completion audit: what stands between the tree and 1.0

**Written:** 2026-12-17 03:54 UTC
**Tree:** `main` at `a327d76` (merge of #116, committed 2026-10-23 15:37 UTC). Nothing has landed since: no open pull request, no tag, no release (`gh api repos/ivoitovych/LoadForge/{pulls,releases,tags}` all empty on this date).
**Scope:** the ten requirements of `docs/IMPLEMENTATION.md` §1, every milestone M0 to M7 and each exit criterion (§4), every item of `docs/ROADMAP.md`, the open parts of `reviews/reaction-plan-2026-10-23-0030-UTC.md`, `docs/JOURNAL.md` §6, `docs/hardware-validation.md`, `docs/PLAN.md` §8 to §11, the fragments `docs/journal/34*.md`, `r2-*.md`, `r3-*.md`, and the State line of every `docs/streams/*.md`.
**Not in scope:** fixing anything. Two other pieces of work are on the mutation gate (`tools/mutation-*`, `.github/workflows/mutation.yml`); this audit reads their evidence and does not touch them.

## 1. The answer in short

Software is nearly finished: one gate is red, and a few small items remain. Everything else that stands between the tree and 1.0 needs the owner or real machines.

| # | What stands between the tree and 1.0 | Kind |
|---|---|---|
| 1 | The weekly mutation sweep has failed every week since 2026-10-26: 45 of 69 shard jobs failed in the latest run, 5 more were cancelled at the one-hour limit. M1's last condition, M2a exit 6 and requirement 9 are not met (§5) | software, in hand |
| 2 | The version: the tree prints `0.0.0-m2`. No tag, no release; the tag-driven part of `release.yml` has never run (§3, §7) | owner's release act, one small commit |
| 3 | The hardware half of M7 (34d), T11 (M6's and M2b's thermal halves), the hardware soak, live media, the ARM64 comparison on real machines (§2, §8) | hardware |
| 4 | Repository settings only the owner can change: branch protection on `main` (`gh api .../branches/main --jq .protected` is `false`); deleting 117 merged remote branches; publishing the draft (§8) | owner |
| 5 | An outside review: none has seen the whole tree (`docs/hardware-validation.md` §8.7) | owner |
| 6 | The five questions left for the owner on 2026-10-23, two unexplained single test failures, signals during setup, and a documents-to-tree reconciliation (§4, §6) | owner and small software |

## 2. What this audit ran, besides reading

Each line is a check made on this date against this tree. Where the audit relied on a document it says so.

| Check | Result |
|---|---|
| Release build, GCC 13.3, tests off, from `a327d76` (`cmake -S . -B build/audit -DCMAKE_BUILD_TYPE=Release -DLOADFORGE_BUILD_TESTS=OFF`) | built, 234 steps |
| `loadforge --version` | `0.0.0-m2` |
| `loadforge --selftest-digest` | `e0ff849ff34906de`, the value in `docs/hardware-validation.md` §4.4 and `src/main/selftest.hpp` |
| `loadforge selftest` | exit 0, `selftest passed: 19 of 19 checks` (x86-64, AVX2 and scalar paths) |
| `loadforge stress --test sort --duration 2s --max-temperature 85` on this sensor-less virtual machine | exit 1, refused, says no temperature can be read (34a, `docs/safety.md` §2) |
| `loadforge stress --test sort --duration 60s --workers 2`, `SIGINT` after the run began | exit 130, `stopped by SIGINT`, `verdict: clean`, `the run was stopped by SIGINT: its exit code is 130` (34b) |
| `objdump -T` of that binary | highest symbol versions `GLIBC_2.34` and `GLIBCXX_3.4.32` (§6, row D4) |
| GitHub, read only: the last runs of every workflow, the jobs and failing steps of the weekly mutation runs, pull requests, releases, tags, branch protection | quoted where used |
| The test suites | **not run.** The GoogleTest fetch cannot reach its host from this machine, so no test binary was built. Every statement below that a test passes rests on CI's green run of `a327d76` (`ci`, `coverage`, `sanitizers`, `portability`, `licensing`, `release-static`, `soak`, `canary-2604` all `success` on x86-64 and ARM64 for the last push, and `soak` and `canary-2604` on their schedules up to 2026-12-16), and on the test existing in the tree |

Classes used below: **MET** (shown by a test, file or command named here), **NOT MET**, **STALE RECORD** (done; a document says otherwise), **NEEDS HARDWARE**, **NEEDS THE OWNER**, **PARTLY**.

## 3. The ten requirements of `docs/IMPLEMENTATION.md` §1

| # | Requirement | Class | Evidence |
|---|---|---|---|
| 1 | Eleven verified workloads, each with oracle and determinism class; a twelfth run that schedules them | MET | `loadforge --help` lists the eleven names, `mixed` and `cycling`; `src/workloads/` has the eleven directories and `registry`; `tests/oracle/workloads/`, `tests/determinism/workloads/`, `tests/fault_injection/workloads/` have one directory per workload (listing of the tree); `selftest` ran all eleven against their oracles (19 of 19) |
| 2 | Both verification contracts, plus `VerificationNotPerformed` | MET | `tests/fault_injection/verification/{checksum,integrity,invariant,isolation,oracle,record,residual}`; `selftest` counts a check that compared nothing as a failure (`docs/journal/34e-selftest.md`) |
| 3 | A controller that survives every way a worker can die, and reports the telemetry before it | MET | `tests/supervision/{catalogue,supervision,journal_kill,telemetry_death,ladder}_test.cpp`; `SupervisionTest.AControllerKilledLeavesNoWorkerBehind` (`tests/supervision/supervision_test.cpp:209`); the "controller SIGKILLed" row is also a step of `packaging/validate-machine.sh` |
| 4 | Full Load Signature from every source, degrading correctly | MET on fixtures; NEEDS HARDWARE for real sensors | `tests/fixtures/sysfs/{edac,fan,frequency,powercap,thermal}`, `tests/integration/m3/{full_signature,states,containment}_test.cpp`; real sensors: only `docs/hardware-validation.md` §4.5 by eye |
| 5 | Versioned result schema, run fingerprint | MET | `kSchemaVersion = 3` (`src/controller/results/result.hpp:50`); `docs/result-schema.md`; `tests/fixtures/fingerprint`; `tests/integration/m3/result_test.cpp` |
| 6 | Worst-case search with variance and confidence | MET on a virtual machine; NEEDS HARDWARE for the real-hardware clause | `tests/integration/m6/{binary,runner}_test.cpp`; `docs/journal/r3-explore-fixes.md` (final replicates, degrees of freedom); T11 below |
| 7 | Crash journal | MET (software); the power-cut procedure NEEDS HARDWARE | `tests/supervision/journal_kill_test.cpp`; `tests/soak/controller/journal`; `docs/hardware-validation.md` §6.3 |
| 8 | Static and dynamic artifacts validated on real hardware, both architectures | Built: MET. Validated: NEEDS HARDWARE | `packaging/build-release.sh` and `release.yml`, whose pull-request legs build both artifacts and the package on `ubuntu-24.04` and `ubuntu-24.04-arm` (three green runs, 2026-10-22 and 2026-10-23); nothing has run on a physical machine |
| 9 | Every execution path covered to the §2 standard, gates of §6 enforcing it | PARTLY: coverage, ledger, determinism gates MET; the mutation clause NOT MET | `coverage.yml` and `ci.yml` green; `tools/coverage-exclusions.txt` holds no entry (36 lines, all comments; `grep -rn LF-COV src` finds none); mutation: §5 |
| 10 | `loadforge selftest` | MET | `src/main/selftest_command.cpp`; ran here, 19 of 19; `tests/integration/selftest/binary_test.cpp`; `tests/unit/main/selftest_command_test.cpp` |

## 4. Milestones and exit criteria

Standing obligation of §4 for every milestone: 100% line and branch, zero exclusions, ledger current, mutation gate at zero unexplained survivors. The first three hold (CI). The fourth does not (§5), so it is reported once here and not again in every row.

| Milestone, criterion | Class | Evidence or what is missing |
|---|---|---|
| **M0** | | |
| Foundation delivered; CI green on {x86-64, ARM64} x {GCC 13, Clang 18} | MET | check-runs of `a327d76`: both architectures `success` |
| Open item: `main` unprotected | NEEDS THE OWNER | `gh api repos/ivoitovych/LoadForge/branches/main --jq .protected` is `false` (the rule endpoint itself returned 403 to this audit's credential) |
| Open item: the mutation gate | PARTLY | Mull 0.34.2 pinned, the gate's end-to-end test exists (`tests/tools/mutation_integration.sh`); zero survivors NOT MET (§5) |
| **M1** | | |
| 1. null workload for a duration, honours limits | MET | `tests/supervision/supervision_test.cpp`; `tests/integration/controller` |
| 2. every state-machine transition has a T7 test, controller-killed included | MET | `tests/supervision/catalogue_test.cpp` (22 `TEST` lines), `SupervisionTest.AControllerKilledLeavesNoWorkerBehind`; `reviews/m1-exit-review-2026-10-20-0444-UTC.md` |
| 3. OOM classified distinctly | MET | `kOomKilled` asserted in `tests/supervision/catalogue_test.cpp` and `tests/unit/controller/supervision_test.cpp` |
| 4. every P2 path has an injected test; ledger agrees | MET | `tools/check-test-obligations.py` runs in `coverage.yml:90` and is green |
| 5. config round-trips, every rejection tested | MET | `tests/unit/config/config_test.cpp`; `loadforge --check-config` listed in `--help` |
| 6. 100% line and branch, zero exclusions, ledger current | MET | `coverage.yml` green on `a327d76`; no `LF-COV` marker in `src/` |
| Last condition: "the weekly sweep passes" | NOT MET | §5 |
| Exit review of 2026-10-20 | MET | `reviews/m1-exit-review-2026-10-20-0444-UTC.md` |
| **M2a** | | |
| 1. `stress --test compression` end to end | MET | `tests/integration/m2/pipeline_test.cpp`; selftest ran compression |
| 2. each P4 classification by fault injection | MET | `tests/fault_injection/workloads/compression`, `tests/fault_injection/verification/oracle` |
| 3. corrupted input caught as input | MET | `tests/fault_injection/verification/integrity` (F18); not individually opened here: the directory and the stream brief's State line (`merged, #40`) are the evidence |
| 4. `VerificationNotPerformed` for every way, not isolated | MET | `tests/fault_injection/verification/isolation`; selftest rule; `docs/journal/34e-selftest.md` |
| 5. capability set reported at start | MET | seen in this audit's `stress` run: the capability report prints first |
| 6. mutation gate against real Mull, zero survivors over `verification/` | NOT MET | of 19 `verification-*` shards in the latest run, 4 passed (`invariant`, `isolation`, `oracle-sort`, `oracle-registry`), the rest failed (§5) |
| **M2b** | | |
| 1 to 4: both contracts; class enforced on both arches; derived tolerance, `1 +- e` test; `FpEnvironment` asserted | MET | `tests/fault_injection/verification/residual`, `tests/determinism/platform/fpenv`, `tests/determinism/workloads/dense_linear`; ARM64 legs of `ci.yml` and the digest comparison in `portability.yml:64-73` |
| 5. first meaningful thermal result on real hardware | NEEDS HARDWARE | `tests/hardware/m2b-thermal-2026-10-20-2212-UTC.md` records "NOT MET": the machine had no sensor. `docs/PLAN.md` §8 and `docs/ROADMAP.md` mark M2b done without saying so |
| **M3** | | |
| 1 to 6 | MET | `tests/integration/m3/` (seven test files), `tests/fixtures/sysfs`, `kSchemaVersion`, duty cycle in `RunResult` (`result.hpp:116`) |
| 7. mutation gating to every module | MET as a mechanism; the result NOT MET | `tools/mutation-shard.py` plans 69 shards (§5) |
| **M4** | | |
| every workload's obligations | MET | `tests/{oracle,determinism,fault_injection,property}/workloads/*` for all eleven; the ledger gate; open: spec figures still wrong (§6, row D9) |
| **M5** | | |
| 1. a five-hour schedule completes with continuous verification | PARTLY | `MixedSoak.AFiveHourScheduleIsMadeWholeAndKeepsEveryCountInRange` (`tests/soak/workloads/mixed/soak_test.cpp:284`) checks the schedule's counts, not a five-hour run. The nightly `soak.yml` runs the real mixed workload for 7200 s and has passed every night to 2026-12-16. No five-hour real run is recorded; the 6 h hardware soak (`docs/hardware-validation.md` §6.2) would be the first |
| 2. journal survives a hard kill and replays | MET | `tests/supervision/journal_kill_test.cpp`; the power-cut half is hardware (§6.3 of the checklist) |
| 3. T10 soak, no growth | MET (virtual machine) | `soak.yml`, `tests/soak/*`, green nightly |
| 4. worker granularity confirmed | MET | ADR 0010 (accepted); `docs/journal/29-integration-m5.md` "Q10 is confirmed" |
| **M6** | | |
| repeatable worst-case discovery on real hardware, variance and replicates | NEEDS HARDWARE | the VM half: `tests/integration/m6`. The thermal half is `docs/hardware-validation.md` §6.1 (T11), five searches, same worst case, overlapping intervals |
| an unavailable metric fails loudly | MET | `docs/hardware-validation.md` §6.1.4 states it met; refusal text seen in `loadforge --help` ("refused before anything runs") and in the ceiling refusal above; test in `tests/integration/m6/binary_test.cpp` (named in the stream 33 fragment; not opened here) |
| **M7** | | |
| docs, packaging | MET | `docs/{architecture,telemetry-sources,safety,hardware-validation}.md`, `packaging/`, `release.yml` |
| 34a ceiling | MET | `tests/supervision/temperature_test.cpp` (6 tests); the refusal run above |
| 34b graceful stop | MET (with one edge) | `tests/supervision/graceful_stop_test.cpp`; the `SIGINT` run above. Edge: a signal during setup, isolation re-runs or result writing still takes the default action (`docs/journal/34b-graceful-stop.md` D2) |
| 34c documents that disagree | PARTLY | its named items are fixed (ShellCheck now runs over `packaging/*.sh`, `ci.yml:109`; the issue template and PLAN are corrected; the changes came with the R0 documents #104 to #106, not individually traced); §6 lists what disagrees now |
| 34e selftest | MET | above |
| 34d multi-machine validation: three x86-64 and two ARM64, both artifacts, live media, T11, soak | NEEDS HARDWARE | none recorded: `tests/hardware/` holds only the M2b file |
| no known correctness defect | PARTLY | none is recorded as open in the tree. Two unexplained single test failures and the mutation survivors are unresolved evidence (§7) |
| both artifacts validated on live media | NEEDS HARDWARE | `docs/hardware-validation.md` §5 |
| an outside reviewer has looked | NEEDS THE OWNER | `docs/ROADMAP.md` "Standing items"; `reviews/review-request-2026-10-20-1841-UTC.md` is the current request; nobody has answered it |
| the version, a tag, a draft release | NEEDS THE OWNER | §7 |

## 5. The mutation gate, as the weekly runs show it

Evidence is GitHub's own record (`gh api repos/ivoitovych/LoadForge/actions/workflows/mutation.yml/runs`). This audit did not re-run the sweep and did not count survivors; the figure of 128 survivors is not re-derived here (not determined: it needs the logs of the 36 failing shards, which the other two pieces of work are reading).

| Run | Date | Shard jobs | success | failure | cancelled |
|---|---|---|---|---|---|
| 40296788436 (first scheduled) | 2026-10-26 09:04 UTC | 69 | 19 | 42 | 8 |
| 41436250853 | 2026-11-02 | 69 | 0 | 69 | 0 |
| 49373532626 (latest) | 2026-12-14 19:31 UTC | 69 | 19 | 45 | 5 |

Five more scheduled runs (11-09, 11-16, 11-23, 11-30, 12-07) also ended `failure`; none has passed. In the latest run the 45 failures split by the failing step: 36 at "Run mutants and enforce the gate" and 9 at "The tests every mutant runs create no process". That matches the 9 process-creation failures in the brief. The 5 cancelled shards hit the one-hour job limit (`mutation.yml:227`, `timeout-minutes: 60`): `workloads-{fft,graph,raytrace,sparse,stencil}`, which matches "5 timeouts". The brief's "32 shards with survivors and 4 tool failures" is consistent with 36 gate failures but is not verified here. The shard count is 69, not 32.

Facts for the record:

- The first scheduled run fired at 09:04 UTC, not at the 03:17 UTC that `docs/IMPLEMENTATION.md` §4 (M1 exit review paragraph), `docs/PLAN.md` §11 and `docs/JOURNAL.md` name. The cron in `mutation.yml:8` is `17 3 * * 1`; GitHub delayed it by about six hours.
- The 8 failing scheduled runs ran on `a327d76`, the tree this audit reads.
- `bootstrap — report a candidate pin` is `skipped` (no pin change is pending).
- ROADMAP 11b ("kill the 56 survivors") has an empty State cell. IMPLEMENTATION §10 says the 56 "were later killed or removed and none is allowlisted". The sweep now finds more because it covers modules that were not in the first sweep (`verification/*`, `telemetry/*`, `workloads/*`, `primitives/*`, `explore`, `statistics`).

## 6. Documents that disagree with the tree or with each other

Severity: **H** a reader is misled about what exists or what to do; **M** a state line or count is wrong; **L** history, harmless.

| # | Where | Says | The tree or another document says | Sev. |
|---|---|---|---|---|
| D1 | `docs/ROADMAP.md` item 11b | State cell empty | the work was done in part, #46 (and the shard-level fixes since); the sweep still fails (§5) | M |
| D2 | `docs/ROADMAP.md` item 12 | "tools and linter pins open" | ruff is pinned `==0.15.8` (`ci.yml:100`), ShellCheck covers `packaging/` (`ci.yml:109`), clang-tidy covers `src` and `tests` (`ci.yml:140-153`). Not pinned: ShellCheck (whatever `apt` gives on `ubuntu-24.04`), clang-format-18 and clang-tidy-18 (major version only). `tools/` holds shell and Python only, so "clang-tidy over tools" has nothing to scan | M |
| D3 | `docs/ROADMAP.md` item 10 | "done, #33, pending the mutation verdict" | accurate, but the verdict is now known to be failing since 2026-10-26 | M |
| D4 | `docs/ROADMAP.md` item 11 | "the first full sweep ... reports on its first scheduled run" | it ran 2026-10-26 and has failed eight times | M |
| D5 | `docs/ROADMAP.md` "State on 2026-10-22 22:11 UTC" paragraph | the ceiling is NOT ENFORCED and an interrupted run writes no report | both fixed: 34a (#107), 34b (#114). The paragraph is dated, but nothing newer is at the top of the file | M |
| D6 | `docs/ROADMAP.md` items 34a to 34e | State "done, this change" | no PR numbers: 34a #107, 34b #114, 34e #115, 34c part of #104 to #106 | L |
| D7 | `docs/ROADMAP.md` | no row for R0 to R4 of the reaction plan | #103 to #106 (R0), #110 (R1), #111 (R2), #112 (R3), #113 (R4) are merged; the reaction plan's table still shows R0 to R4 as `open`, `in progress` or `queued` | M |
| D8 | `docs/ROADMAP.md` "Prerequisites" | stream 11 waits for M1 complete | stream 11 merged (#90) with M1 incomplete; the line is true only of its "exit" and the exit was never recorded either | L |
| D9 | `docs/JOURNAL.md` §6 "Specification figures to correct" | adaptive mesh "about 50 leaves in a cell" and "6913 leaves in all"; the particles test named `...DefaultIsOne` asserting 2 | still so: `src/workloads/adaptive_mesh/spec.hpp:66-69` says about 50 and 6913; `tests/contracts/workloads/spec_particles_test.cpp:42` is named `...TheDefaultIsOne` and asserts `kDefaultCellsPerCutoff == 2` (line 51). The thread is real, and it is the only one of that list this audit confirmed. The others there (scratch, vector kernels, Parseval) look answered by ADR 0005 to 0008 and the FFT derivation in `src/workloads/fft/spec.hpp:190-212`: not verified one by one | M |
| D10 | `docs/JOURNAL.md` §6 | does not carry A6, A7, B4, B6, B9 | `reviews/reaction-plan-2026-10-23-0030-UTC.md` ("Open threads, not fixed") says they are to be folded into §6; none is there (`grep` finds none). R3's closing list also says findings 4 and 9 remain open | M |
| D11 | `docs/JOURNAL.md` §6 "Awaiting the owner" | the credential gets 403 on deleting a ref and on workflow dispatch | still true of branches: 117 of 119 remote branches are merged and remain | L |
| D12 | `docs/PLAN.md` §11 first paragraph | "`loadforge selftest` (34e) and benchmark mode are not built" | selftest is built (`src/main/selftest_command.cpp`, #115). The same paragraph says the first clean sweep is scheduled for 2026-10-26 | H |
| D13 | `docs/PLAN.md` §8, M7 row | "in progress: ROADMAP items 34a to 34e" | 34a, 34b, 34c, 34e are done; only 34d remains | M |
| D14 | `docs/PLAN.md` §8 marks M2b and M6 with a tick | their exit criteria 5 and the real-hardware clause are not met | the PLAN note under the table says hardware criteria are carried by 34d; the M2b row itself does not say its criterion 5 is unmet | M |
| D15 | `docs/IMPLEMENTATION.md` §10 "Status on 2026-10-22 23:42" | M7's remaining software items are 34a to 34e | all but 34d done; the state sentence is two days older than the work | M |
| D16 | `docs/IMPLEMENTATION.md` §4 M1 and §10 | first sweep "scheduled 2026-10-26 03:17 UTC"; "No clean weekly sweep is recorded yet" | the sweep ran and failed; see §5 | M |
| D17 | `docs/IMPLEMENTATION.md` §1 requirement 1 and README "The workloads" | IMPLEMENTATION: eleven workloads and a twelfth run that is mixed, with cycling; README: twelve runs, `cycling` a thirteenth name | one of the two should say what `cycling` is. The tree has `mixed` as run 12 and `cycling` as a separate run (`--help`) | L |
| D18 | `docs/hardware-validation.md` §4.5 | "LoadForge 1.0 does not enforce a temperature limit (`docs/safety.md` §1)" | §8 item 6 of the same file and `docs/safety.md` say it is enforced since 34a. §4.5 is the stale one | H |
| D19 | `docs/platforms.md:45-46,88`, `docs/PLAN.md:88,950-951,2071` | a 24.04-built binary needs `GLIBC_2.39` and `GLIBCXX_3.4.33` | measured on this build: `GLIBC_2.34` and `GLIBCXX_3.4.32` (`objdump -T`); `docs/hardware-validation.md` §5.5 and `docs/journal/34-release-1-0.md` say so. The PLAN and platforms text give the toolchain's own versions, not the binary's | M |
| D20 | `CONTRIBUTING.md` gate table | "`clang-tidy` over `src`" | CI tidies `src` and `tests` (`ci.yml:140-153`); the table also omits the mutation gate and the packaging build | L |
| D21 | `docs/IMPLEMENTATION.md` §4 M0 and `docs/PLAN.md` §8, §11 | "seven presets" | `CMakePresets.json` has eight configure presets besides `base` (README and CONTRIBUTING list eight) | L |
| D22 | `docs/IMPLEMENTATION.md` §8 risk row on `tools/capture-sysfs.sh` | planned for M3, not built, no queue item | still so; no ROADMAP item. The F21 captures wanted (JOURNAL §6) depend on it or on a hand-made `find /sys` | L |
| D23 | `README.md` "Tests" row | "mutation testing, weekly" | true, and the weekly run fails; the README's "Known gaps" does not say so. The reader is told the gate exists, not that it is red | M |
| D24 | `docs/journal/34-release-1-0.md` "Open threads" | ARM64 untested ("the ARM64 legs of `release.yml` will be their first run") | the legs have run on three pull requests and passed; a tag has not been pushed and `workflow_dispatch` was never used (`release.yml` runs: `pull_request` x3 only), so the `publish` job has never run | M |
| D25 | the brief's note: "README's sample explore intervals were measured before the interval fix of 2026-10-23" | | the current `README.md` prints no explore intervals (its explore example has no sample output; lines 163 to 165 are the command). Not found; if a copy lives elsewhere it was not in the files read (not determined: it would need a search of `docs/` for `+/-` figures, which found only the checklist's description of the format) | L |

## 7. Open threads and what became of them

### 7.1 The reaction plan of 2026-10-23 00:30 UTC

| Row | Disposition in the plan | Now |
|---|---|---|
| R0 (4 rows) | open | MET: #103, #104, #105, #106 merged (`git log`); the plan was never updated |
| R1 | in progress | MET: #110 |
| R2 | queued | MET: #111; `docs/journal/r2-review-fixes.md` |
| R3 | queued | MET: #112; findings 4 (load window starts at the last fork) and 9 (zero-width interval on tied samples) stay open |
| R4 | queued | MET: #113 |
| A6, A7 | open thread | OPEN: bounded by acknowledgements and a 64-message cap; a Switch can revive a runner that halted itself. Not in JOURNAL §6 (D10) |
| B4 | open thread | OPEN: the start-up part of the load window, unmeasured |
| B6 | wording R3; thread open | OPEN: successive halving at `--replicates 1` names the wrong winner 38% of the time; wording fixed |
| B9 | open thread | OPEN: plug-in variance on quantised sensors |
| Decisions: selftest in 1.0, no benchmark mode, no `tools/gen-golden/`, ADRs amended only by dated amendment | taken | MET as recorded; benchmark mode is refused by `stress --config` |

### 7.2 Journal fragments 34, 34a, 34b, 34e, r2, r3: what they leave open

| Item | Source | Class |
|---|---|---|
| A shorter first grace for temperature-ceiling and signal stops | 34a D6, 34b D3 | NEEDS THE OWNER (question 1 of 5) |
| A run-level `ended_by` in the result schema (schema version 4) | 34a D8, 34b D6 | NEEDS THE OWNER (question 2) |
| Whether a stopped run's verdict should be `incomplete` rather than `clean` | 34a D8, 34b D6 | NEEDS THE OWNER (question 3); today a stopped run can print `verdict: clean` and exit 130 or 7, as this audit's `SIGINT` run did |
| Whether `selftest` should read the cache-line size rather than assume 64 | 34e "Cache-line size" | NEEDS THE OWNER (question 4) |
| Whether real machines need per-sensor exclusion for the ceiling | 34a D2 | NEEDS THE OWNER and hardware (question 5): only real sensors can show a sensor that must not count |
| Signals during setup, isolation re-runs, result writing take the default action; a signal in the last tick is dropped; a signal pending at start stops after the fork | 34b "What is not done" | NOT MET (software, small to medium) |
| `ControlOverRealWorkers.ADutyCycleMakesOneWorkerDoLessThanItsNeighbour` failed once under coverage `-j3` | 34e Open; JOURNAL §6 | NOT explained; rule: read the next failure in full (`--timeout 900`) |
| `CliJournal.ARunWritesItAndTheNextOneSaysHowItEnded` failed once on #114 | JOURNAL §6 | NOT explained, same rule |
| The version: set 1.0.0, empty milestone | 34 D5 | NEEDS THE OWNER (the act); the code path is tested (`cmake/Version.cmake` handles an empty suffix; #103) |
| A `ControlOverRealWorkers` test and a CLI journal test as the only two named flakes: CI has been green on `a327d76` for both architectures | CI check-runs | no further failure recorded since 2026-10-23 because no push has been made since |
| An outside reviewer | all fragments | NEEDS THE OWNER |

### 7.3 `docs/streams/*.md` State lines

Thirty-three of thirty-four briefs say `merged` with a PR number and a UTC time that matches `git log` for the two spot-checked (#77, #96). Stream 34 says "built, except the hardware half (updated 2026-10-22 22:09 UTC)" and ends: "One known defect is open: the configured temperature limit is not enforced". That sentence is stale since 34a (#107). STALE RECORD, severity H for the same reason as D18.

## 8. Everything that needs hardware or the owner

| Item | Class | Evidence of the need |
|---|---|---|
| Three x86-64 and two ARM64 machines: both artifacts, the scripted checklist | NEEDS HARDWARE | `docs/hardware-validation.md` §2, §4, §8.1 |
| Live media: static artifact on a userspace older than 24.04, dynamic on 24.04 or later, the negative control | NEEDS HARDWARE | §5, §8.2 |
| Digest identical on all machines | PARTLY met | CI compares the scalar digest on x86-64 and ARM64 virtual machines (`portability.yml:64-73`); the physical machines are the owner's. The value `e0ff849ff34906de` is committed (`src/main/selftest.hpp`) and `loadforge selftest` checks it, so each machine checks itself |
| T11, five thermal searches on a machine with a readable temperature | NEEDS HARDWARE | §6.1; also closes M2b criterion 5 and M6's real-hardware clause |
| Soak, 6 h, one machine of each architecture | NEEDS HARDWARE | §6.2 |
| Power-cut test of the journal | NEEDS HARDWARE | §6.3 (optional) |
| A ceiling set below idle refuses the run, one just above lets it through, on a machine with a readable temperature | NEEDS HARDWARE | §8.6 |
| Branch protection on `main` | NEEDS THE OWNER | JOURNAL §6; `gh api` says not protected |
| Delete 117 merged branches | NEEDS THE OWNER | the credential gets 403 on deleting a ref |
| Choose and set the version, push the tag, publish the draft | NEEDS THE OWNER | `packaging/README.md`, `CONTRIBUTING.md` "Releasing" |
| Rehearse `release.yml` by `workflow_dispatch` | NEEDS THE OWNER | the credential cannot dispatch workflows (JOURNAL §6); no dispatch run exists |
| An outside review | NEEDS THE OWNER | §4 M7 |
| Five questions from 2026-10-23 | NEEDS THE OWNER | §7.2 |

## 9. Prioritised work list

Size: small (under a day of focused work), medium (a few days), large (more). Kind: **now** (software, can be done now), **research** (needs research before a decision), **hardware**, **owner**.

| P | Item | Size | Kind | Note |
|---|---|---|---|---|
| 1 | Make the weekly mutation sweep pass: the 36 gate failures, the 9 process-creation failures, the 5 shards that time out at 60 minutes, the survivors | large | now | blocks M1, M2a exit 6, requirement 9; two pieces of work are on it. The 9 process-creation failures and the 5 timeouts are plan problems (tests that create a process; shards too large), not survivors, and are small each. The 5 timeouts want a split of those shards or a longer limit, which is a decision to research from the shard logs, not to guess |
| 2 | Reconcile the documents of §6 (D1 to D24) and the stream 34 State line, in one change | small | now | purely records; the stale state lines mislead the next reader (D12, D18, §7.3 are H). Do this first, before the code work, because it is an hour and it changes what the next worker believes |
| 3 | Fix the specification figures of D9 and the particles test name | small | now | contract headers: a contract change under ADR 0004, so its own pull request |
| 4 | Fold A6, A7, B4, B6, B9 and R3's findings 4 and 9 into JOURNAL §6 | small | now | the reaction plan promised it |
| 5 | Signals during setup, isolation and result writing (34b "not done") | medium | research first | the options are in 34b D2 (install the pipe earlier, and read it in the re-runs); they trade a run that starts only to be stopped against a Ctrl-C that is ignored for seconds. Research: how long setup takes on the slowest machine here (about a second per the fragment) and what the re-run ladder can do on a stop |
| 6 | Explain the two single failures: stress both tests under `-j3` coverage and under load, keep the output | small to medium | now | rule from §4.23 of the journal; no change before the output is read |
| 7 | Window of the explore trial (B4): record the start instant in the controller | medium | research first | measure first; the size is unmeasured |
| 8 | Pin ShellCheck, clang-format and clang-tidy versions, or document why the major version is enough; document that `tools/` has no C++ | small | now | closes ROADMAP 12 |
| 9 | `tools/capture-sysfs.sh` (D22), the F21 captures | small to medium | now | it is how a contributor sends a real machine's `/sys` tree; also helps the hardware step below |
| 10 | The five owner questions: prepare one page each with options, evidence and a recommendation | small | research | §10 below |
| 11 | Benchmark mode | n/a | not in 1.0 | decided 2026-10-23 |
| 12 | Version, tag, draft, publish | small | owner | one commit changing `project(VERSION 1.0.0)` and `LOADFORGE_MILESTONE ""`, after the hardware results |
| 13 | Hardware validation (34d) | large | hardware | §10 |
| 14 | Branch protection, branch deletion, outside review | small each | owner | |

Order: 2, 4, 3, 8 (one afternoon, no risk); 1 in parallel (already in hand); 6 and 5 next; then 10 and the preparations below; then the hardware and the owner's acts, which are the critical path in calendar time and can start once 1 is green or earlier, because nothing in 34d depends on the mutation gate.

## 10. What can be prepared now, so the hardware and owner items are as small as possible

The scripted half already exists (`packaging/validate-machine.sh`, 318 lines, runs the version, `selftest`, the digest, exit codes, configuration, capability report, eleven workloads, `mixed`, `cycling`, journal, `explore`, a killed controller, an optional soak, and writes the results file). What remains by hand, and what could be made a script:

| Remaining by hand | A preparation that shrinks it | Size |
|---|---|---|
| T11: five `explore` searches, read, compare worst cases and intervals (§6.1.1 to 6.1.3). The checklist says "read, not pass or failed", but its criterion is mechanical: same worst case, overlapping intervals | a `--thermal` step in `validate-machine.sh` (or a second script) that picks the series from the capability report, runs the five searches, saves each whole, parses the `worst case:` lines, and writes the verdict and the lines into the `m7-LABEL-thermal-<stamp>.md` file. Refuses a substitute number when no temperature exists | medium |
| The summary file `m7-summary-<stamp>.md` with its table and checkboxes | a script that reads every `m7-*.md` in `tests/hardware/` and writes the summary, leaving "no known correctness defect" and the outside-review box for the owner | small |
| Carrying artifacts, scripts and checksums on a stick; checking the checksum; running section 4 and the live-medium steps | one `packaging/stick.sh` that builds the stick directory (artifacts, `validate-machine.sh`, `test-deb.sh`, a `run-all.sh` that does section 3, 4.1, 4.2, 4.3 and the live-medium negative control, writes everything to a results directory). Today a person types about 12 commands per machine and flavour | small to medium |
| The ceiling check (§8.6): a ceiling below idle refuses, just above lets through | a step in `validate-machine.sh` that reads the idle temperature with `loadforge` itself, and runs both cases | small |
| ARM64 tests of the package and tarball on a real board | none beyond the stick; the build is already proven on `ubuntu-24.04-arm` runners | none |
| Machines: the checklist wants three x86-64 and two ARM64 | research which can be borrowed or rented: the GCC Compile Farm is named in `docs/PLAN.md` §7.4 (bare-metal ARM64 and several x86-64 machines, no root, no live media, so it can give the scripted half, the digest and T11 where sensors are readable); a Raspberry Pi 5 or an ARM64 developer kit for the owner; a second-hand x86-64 laptop for live media. Not determined whether the farm exposes `hwmon` sensors: one `loadforge selftest` and one capability report from each candidate answers it | small (research) |
| The five owner questions | for each, run the experiments that the fragments left open, so the owner chooses between measured options: (1) time a unit's interruption at the default footprint on real machines to see what a shorter first grace would cost in lost units; (2) and (3) write the schema 4 `ended_by` change and the `incomplete` verdict as two ready pull requests, unmerged; (4) show what reading the cache-line size costs (one more `/sys` read; a `selftest` failure on a container where stress would refuse); (5) cannot be prepared without real sensors, and the capture script in item 9 collects the data | small each |
| The release itself | rehearse `release.yml` by pushing a throwaway pre-release tag such as `v0.9.0-rc1` on a fork, which the workflow's version check will refuse unless the commit says that version: this proves the tag path and the `publish` job (never run) without the owner's real tag | small |
| Branch protection | write the exact settings as a short list (required checks: the ci, coverage, sanitizers, portability and licensing jobs; not the weekly mutation or soak; no required approvals, as JOURNAL §6 says) so the owner copies them | small |

## 11. Not determined, and what would determine it

| Question | What would determine it |
|---|---|
| The number of surviving mutants (128) and which shards hold them | the logs of the 36 gate-failure jobs of run 49373532626 |
| Whether any test fails today | a build with GoogleTest reachable (not possible from this machine) or the CI log of the next push; the last push to `main` is green |
| Whether the five items of JOURNAL §6 "Open" contract questions other than D9 are answered | reading each of streams 17, 20, 22 to 26, 31, 05, 25, 01, 06, 18 and 07 against the tree |
| Whether the unopened test names cited for M2a criterion 3 and M6's loud failure assert what the criteria say | opening `tests/fault_injection/verification/integrity` and `tests/integration/m6/binary_test.cpp` |
| Where a README explore interval sample lives (D25) | a search of the repository for sample explore output |
| What a real ARM64 or x86-64 machine reports for its sensors | the hardware steps of §8 |
