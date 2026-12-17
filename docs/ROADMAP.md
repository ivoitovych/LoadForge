# Roadmap — the ordered queue from here to 1.0

This is the working queue. Read it at the start of every session, take the first
item that is not done, and update this file in the same PR that lands an item
(ADR 0002). Scope and exit criteria for each milestone are in
`docs/IMPLEMENTATION.md` §4; this file only orders the work and records where it
stands.

**From M2a on, the work runs as parallel streams in waves (ADR 0004).** Each stream
has a self-contained brief in `docs/streams/`, owns its own directories, and records
its state on the `State` line of its brief rather than here, so that ten streams
landing in one wave never edit this file. The manager updates this file when a wave
starts and when it ends.

**Rules of the queue.** Each item lands as one PR, verified locally against the
full gate set before the push, merged when CI is green. A decision met on the way
is researched, taken, and recorded (ADR, journal, or PR description), and the
work continues.

## Standing items

- **Outside review.** The first independent review arrived on 2026-10-20
  (`reviews/review-response-2026-10-20-0352-UTC.md`): three findings, all
  accepted, items 10b to 10d. It covered supervision only; the rest of the tree
  and every stream PR still have had no outside reviewer.
- **Branch protection on `main`.** Owner-only: a repository setting. Unset on 2026-12-17
  (`protected` is `false`). The checks to require are the `ci`, `coverage`, `sanitizers`,
  `portability` and `licensing` jobs, with a pull request and no required approvals (a solo
  maintainer would block themselves); not the weekly `mutation` and `soak` runs.
- **Merged branches.** Owner-only: 117 of the 119 remote branches are merged into `main` and
  remain; the credential this work runs under cannot delete a ref.
- **The version, the tag and the release.** Owner's act, after the hardware results: set
  `project(VERSION 1.0.0)` and an empty `LOADFORGE_MILESTONE` on the release commit, push `v1.0.0`,
  publish the draft the `release` workflow makes (`packaging/README.md`). The workflow has never run
  on a tag or by dispatch, and the credential used here cannot dispatch it.
- **Five questions left for the owner on 2026-10-23.** A shorter first grace for a stop by the
  temperature ceiling or a signal (34a D6, 34b D3); a run-level `ended_by` in the result schema
  (34a D8); whether a stopped run's verdict should be `incomplete` and not `clean` (today it prints
  `verdict: clean` and exits 7 or 130); whether `selftest` should read the cache-line size and not
  assume 64 (34e); whether real machines need a per-sensor exclusion for the ceiling (34a D2). Item 43
  prepares the evidence for each.

## Now — finish M1

| # | Item | Source | State |
|---|------|--------|-------|
| 1 | Land the controller: `controller/`, `reporters/console`, `loadforge stress`, `tests/supervision/` | IMPLEMENTATION §10 | done, #23 |
| 2 | Comprehensive review, reaction plan, ADR 0002, this roadmap | `reviews/` | done, #21 |
| 3 | Seqlock writer: release fence after the odd store; correct the P5 argument | review R-01 | done, #24 |
| 4 | Controller ignores SIGPIPE through the seam; test and catalogue row | review R-02 | done, #28 |
| 5 | Kill the surviving drain-bound mutant with an exact assertion | review R-06 | done, #28 |
| 6 | Hygiene batch: linkage, torn-slot wording, drain bound by wall time, slot layout asserts, fixture references | review R-03..R-05, R-24, R-29 | done, #27 and #28 |
| 7 | Documentation reconciliation in one commit | review R-08..R-13, R-19, R-21, R-25, R-27, R-33 | done, #26 |
| 8 | Fake-worker executable with the misbehaviour catalogue, including a worker that ignores its control pipe (the only real test that the parent-death signal ends a worker); gate: no test-hook symbol in the shipped binary; gate: lock obligations in the ledger | IMPLEMENTATION §10 | done, #29 |
| 9 | Memory-budget reader (`MemAvailable`, cgroup v1 and v2) and OOM classified from the kernel's record | IMPLEMENTATION §10, journal §1.18 | done, #30 |
| 10 | M1 exit: every criterion in IMPLEMENTATION §4 met and marked | IMPLEMENTATION §4 | criteria 1 to 6 met, #33. **M1's last condition, the weekly sweep passing, is NOT met**: the sweep has failed on every scheduled run since 2026-10-26 (eight, to 2026-12-14; the latest had 69 shard jobs, 19 passed, 45 failed, 5 cancelled at the one-hour limit). M1 is complete when a sweep reports zero unexplained survivors: item 35 |
| 10b | EXT-01: a successful `kill` is not proof the controller caused a SIGKILL death; split attempted from established, never signal a worker that has already exited, report ambiguous provenance, always consult the OOM count; the fake models `kill` on a zombie as the kernel does | external review, reaction plan 2026-10-20 12:30 UTC | done, #79 |
| 10c | EXT-02: startup as its own supervised phase: the controller beats between forks, each worker's allowance anchored at its own launch, the duration's start decided and documented | external review | done, #80 |
| 10d | EXT-03: a crash signal names a fault, not its cause; header, operator and verification documents, and abort and software-SIGBUS catalogue cases | external review | done, #81 |

## Next — prerequisite for M2a

| # | Item | Source | State |
|---|------|--------|-------|
| 11 | Pin a Mull release by verified SHA-256 and run the mutation gate end to end in CI; schedule it weekly on `main` | IMPLEMENTATION §4 M0, review R-31 | done, #32. The first scheduled run was 2026-10-26 09:04 UTC (the cron says 03:17) and failed, as did the seven after it |
| 11a | Shard the mutation sweep: one job per module under `src/`, each gated on its own (`--scope`), every mutant against the tests that create no process (`RealProcess*` left out and checked), a per-mutant timeout, and a verdict job. The first full run, as one job, was cancelled at six hours | journal §1.26, §2.28 | done, #46; the first sharded run found 56 survivors in six shards (journal §2.28); the sweep now has 69 shards, one per directory that holds sources |
| 11b | Kill the 56 survivors of the first sharded run, or allowlist each equivalent one with its reason. Per module: `platform`, including moving the pid decisions in `fork_process` and `reap_any_nonblocking` above the seam; `controller` and `worker`; then `topology`, `resources` and `config`. M1 is formally complete when the weekly sweep passes | journal §2.28 | the 56 survivors of the first sharded run were killed: topology, resources, config #53; controller, worker #54; platform #55 (the pid decisions moved above the seam). **The last sentence is not satisfied**: the weekly sweep has failed on all eight scheduled runs, 2026-10-26 to 2026-12-14. The shards added since cover the other modules, and the latest run's failures are 36 shards at the gate, 9 at the check that its tests create no process, and 5 that hit the one-hour limit. Continued as item 35 |
| 12 | clang-tidy over tests and tools, or the scope documented; trust-chain linter versions pinned | review R-07, R-32 | tests: done, #36 (`tests/.clang-tidy`). Pinned: ruff `==0.15.8`. ShellCheck now runs over `packaging/*.sh` too. `tools/` holds shell and Python only, so there is no C++ there for clang-tidy. Pinned by a version check: ShellCheck 0.9.0, clang-format-18 and clang-tidy-18 18.1.3 (item 41, `docs/journal/39-linter-pins.md`). Done |
| 12a | Contracts first: the workload, verifier and telemetry-source contracts, each with the provider's own tests and the cross-execution harness that runs them against consumers' mocks. M2a to M4 then proceed as parallel streams, one component each | ADR 0003, ADR 0004 | done, this PR: twenty-one contract headers, their suites and references, the fragment mechanism, the stream plan below |

## Then — the milestones, as streams in waves

The milestones of `docs/IMPLEMENTATION.md` §4 are delivered by the streams below
(ADR 0004). A stream owns disjoint directories, builds against the frozen contracts
only, and is briefed in full in `docs/streams/<NN>-<slug>.md`. A wave starts when the
previous one has merged and its prerequisites below are in; within a wave, streams
run in parallel and merge in any order.

Tier A: a bounded component built against a written contract. Tier B: concurrency,
supervision, verification oracles, or a pattern every later stream copies.

| Milestone | Delivered by |
|---|---|
| M2a | 01, 02, 03, 05, 08, 09 (capability), 10; exit by 11 |
| M2b | 04, 06, 07; exit by 11 |
| M3 | 09, 12, 13, 14, 15; exit by 21 |
| M4 | 17, 18, 19, 20, 22-27, 30-32 |
| M5 | 16 (journal); exit by 29 |
| M6 | 28; exit by 33 |
| M7 | 34 |

**Prerequisites the manager lands before a wave starts**, each as its own contract
change (ADR 0004, "Changing a contract"):

- before wave 2: the specification headers for sort and Monte Carlo
  (`src/workloads/<name>/spec.hpp`) -- landed in this PR (journal §2.29) -- and any
  contract corrections wave 1's streams recorded under "Contract questions";
- before M2a can exit (stream 11): M1 complete, which waits only on the first mutation
  sweep (item 10); the Mull pin, item 11, is in (#32);
- before wave 3: the specification headers for FFT, stencil, sparse, graph and
  particles;
- before wave 4: the specification headers for ray tracing and adaptive mesh;
- at the end of every wave: the streams' journal fragments folded into
  `docs/JOURNAL.md`, proposed ADRs numbered, `docs/IMPLEMENTATION.md` §3 and §10
  reconciled with what landed, and this file's state brought up to date.

**State on 2026-12-17 UTC.** Everything through 34e is merged except 34d (the hardware half). The temperature ceiling and the graceful stop, which the paragraph below calls open, were built (34a #107, 34b #114). The tree is `main` at `a327d76`, unchanged since 2026-10-23 15:37 UTC. The weekly mutation sweep has failed on every scheduled run since 2026-10-26. The queue from here is the last section of this file.

**State on 2026-10-22 22:11 UTC.** Waves 1 to 4 and the integrations 21 (M3, #87), 11 (M2, #90),
29 (M5, #96) and 33 (M6, #99) are merged; the contract corrections #92 and #95 are in; the
streams' journal fragments are folded into `docs/JOURNAL.md` up to M6 (#100). Stream 34's
preparation lands with this line: the planned documents, packaging, the release workflow and
the hardware-validation checklist (`docs/hardware-validation.md`). Its review of the tree
found that the temperature ceiling is still reported NOT ENFORCED and that an interrupted
run writes no report; both are 1.0 work (34a, 34b below), taken before the hardware half,
which waits for the owner's machines.

#### Wave 1

| # | Stream | Milestone | Tier | Depends on |
|---|---|---|---|---|
| 01 | [Verification core: records on the wire, exact comparison, checksums, golden vectors](streams/01-verification-core.md) | M2a | B | contracts |
| 02 | [Input integrity: the slice runner, its bracket, and protected control state](streams/02-input-integrity.md) | M2a | B | contracts |
| 03 | [The compression oracle: an independent LZ4 block decoder](streams/03-oracle-compression.md) | M2a | B | contracts |
| 04 | [Bounded verification: derived tolerances, invariants, and the dense-linear oracle](streams/04-bounded-verification.md) | M2b | B | contracts |
| 05 | [Workload: compression](streams/05-workload-compression.md) | M2a | B | contracts |
| 06 | [Workload: dense linear algebra, and the first vector kernels](streams/06-workload-dense-linear.md) | M2b | B | contracts |
| 07 | [Numerics platform: the floating-point environment, the ISA probe, path selection](streams/07-numerics-platform.md) | M2b | A | contracts |
| 08 | [The executor: a worker's thread pool](streams/08-executor.md) | M2a | B | contracts |
| 09 | [Telemetry sources: thermal, fan, frequency, memory; the capability probe](streams/09-telemetry-sources-a.md) | M2a (capability), M3 (sources) | A | contracts |
| 10 | [Fault isolation: the re-run ladder](streams/10-isolation.md) | M2a | B | contracts |

#### Wave 2

| # | Stream | Milestone | Tier | Depends on |
|---|---|---|---|---|
| 11 | [Integration: compression and dense linear algebra end to end](streams/11-integration-m2.md) | M2a, M2b (exits) | B | streams 01-10 merged; M1 complete (roadmap item 10: its first mutation sweep clean) before M2a exit criterion 6 |
| 12 | [Results, the fingerprint, and the JSON and CSV reporters](streams/12-results-and-reporters.md) | M3 | A | contracts |
| 13 | [Telemetry sources: power, performance counters, EDAC](streams/13-telemetry-sources-b.md) | M3 | A | contracts |
| 14 | [The timeline and the sampler](streams/14-telemetry-pipeline.md) | M3 | A | contracts |
| 15 | [Statistics: the Load Signature](streams/15-statistics.md) | M3 | A | contracts |
| 16 | [The crash journal](streams/16-journal.md) | M5 (component) | B | contracts |
| 17 | [Workload: sort](streams/17-workload-sort.md) | M4 | A | the sort specification header landed before the wave |
| 18 | [Workload: Monte Carlo](streams/18-workload-monte-carlo.md) | M4 | A | the Monte Carlo specification header landed before the wave |
| 19 | [Oracles: sort and Monte Carlo](streams/19-oracles-wave2.md) | M4 | B | the two specification headers landed before the wave |
| 20 | [Primitives: the calibration engine](streams/20-primitives.md) | M4 | B | contracts |

#### Wave 3

| # | Stream | Milestone | Tier | Depends on |
|---|---|---|---|---|
| 21 | [Integration: full telemetry and the Load Signature](streams/21-integration-m3.md) | M3 (exit) | B | streams 11-16 merged |
| 22 | [Workload: FFT](streams/22-workload-fft.md) | M4 | A | the FFT specification header landed before the wave |
| 23 | [Workload: stencil](streams/23-workload-stencil.md) | M4 | A | the stencil specification header landed before the wave |
| 24 | [Workload: sparse (conjugate gradient)](streams/24-workload-sparse.md) | M4 | A | the sparse (conjugate gradient) specification header landed before the wave |
| 25 | [Workload: graph (BFS, PageRank)](streams/25-workload-graph.md) | M4 | A | the graph (BFS, PageRank) specification header landed before the wave |
| 26 | [Workload: particles](streams/26-workload-particles.md) | M4 | A | the particles specification header landed before the wave |
| 27 | [Oracles: FFT, stencil, sparse, graph, particles](streams/27-oracles-wave3.md) | M4 | B | the five specification headers landed before the wave |
| 28 | [Explore: search, objectives, drift, confidence](streams/28-explore.md) | M6 (core) | B | contracts |

#### Wave 4

| # | Stream | Milestone | Tier | Depends on |
|---|---|---|---|---|
| 29 | [Integration: the mixed workload, cycling, worker control, the journal](streams/29-integration-m5.md) | M5 | B | streams 16, 21 merged; the wave-3 workloads merged |
| 30 | [Workload: ray tracing](streams/30-workload-raytrace.md) | M4 | A | the ray tracing specification header landed before the wave |
| 31 | [Workload: adaptive mesh](streams/31-workload-adaptive-mesh.md) | M4 | A | the adaptive mesh specification header landed before the wave |
| 32 | [Oracles: ray tracing and adaptive mesh](streams/32-oracles-wave4.md) | M4 | B | the two specification headers landed before the wave |

#### Wave 5

| # | Stream | Milestone | Tier | Depends on |
|---|---|---|---|---|
| 33 | [Integration: explore on the controller](streams/33-explore-integration.md) | M6 (exit) | B | streams 28, 29 merged |

#### Wave 6

| # | Stream | Milestone | Tier | Depends on |
|---|---|---|---|---|
| 34 | [Hardening and 1.0](streams/34-release-1-0.md) | M7 | B | every earlier stream merged |

Found by stream 34's preparation (`docs/journal/34-release-1-0.md`); each lands as its own PR:

| # | Item | Source | State |
|---|------|--------|-------|
| 34a | Enforce `limits.max_temperature_c` from the sampled telemetry: a reading at or above the ceiling stops every worker, the run ends with its own exit code and says which sensor and what it read; the banner stops saying NOT ENFORCED where a temperature can be read, and says why where it cannot | PLAN (safety limits, emergency stop); `src/controller/safety.cpp` | done, #107 |
| 34b | SIGINT and SIGTERM stop the run gracefully: workers stopped, the report and the journal written, exit code stated | stream 34 finding 2 | done, #114 |
| 34c | Documents that disagree with the tree: the hardware-failure issue template's `loadforge selftest`, `benchmark`/`selftest` in PLAN and verification.md, ShellCheck over `packaging/`, IMPLEMENTATION §10's M1 state | stream 34 finding 3 | done, with the R0 documents #104 to #106 |
| 34d | The hardware half of M7: the checklist run on the owner's machines, both architectures, live media | stream 34 brief | waits for the owner |
| 34e | loadforge selftest: the golden digest and one short verified unit per workload with its oracle, a triage command | PLAN F2; reviews/reaction-plan-2026-10-23-0030-UTC.md | done, #115 |

The internal review of 2026-10-22 (`reviews/reaction-plan-2026-10-23-0030-UTC.md`; the reports and verdicts landed in #108) was answered in five parts, all merged:

| # | Item | Source | State |
|---|------|--------|-------|
| R0 | The release version without a trailing hyphen (D1, #103); the validation guide, packaging notes and CONTRIBUTING (#104); ADRs numbered 0005 to 0010 and amendments (#105); the design documents reconciled with the tree (#106) | reaction plan | done, #103 to #106 |
| R1 | ipc, the worker, the schedule and journal replay: A1, A2, A8, A9, C7a, C7b | reaction plan | done, #110 |
| R2 | The controller and the command line: A3, A4 (label), A5, C1 to C6, C7c | reaction plan; `docs/journal/r2-review-fixes.md` | done, #111 |
| R3 | `explore`: B1, B2, B3, B5, B6 (wording), B7, B8, B10, B11, B12 | reaction plan; `docs/journal/r3-explore-fixes.md` | done, #112; findings B4 and B9 stay open (`docs/JOURNAL.md` §6) |
| R4 | The README, `docs/safety.md`, `docs/architecture.md`: D2, D3, D4, D7, D8, D9, D12 | reaction plan | done, #113 |

## Now: from here to 1.0 (2026-12-17 UTC)

The evidence for each line is `reviews/completion-audit-2026-12-17-0354-UTC.md` (§9 and §10). Items 34d and the owner-only items above are not repeated. A decision met on the way is researched until the evidence settles it, and recorded; it is not put to the owner unprepared.

| # | Item | Source | State |
|---|------|--------|-------|
| 35 | Make the weekly mutation sweep pass: the shards that cannot run or finish (9 fail the check that their tests create no process, 5 reach the one-hour limit), then the surviving mutants, verification first. Closes M1's last condition, M2a exit criterion 6 and requirement 9 | audit §5, §9 item 1; items 10 and 11b | in progress: two changes under way, one for the shards that cannot run or finish, one for the surviving mutants |
| 36 | Reconcile the documents with the tree (audit §6), this file, the journal (fold of fragments 34a, 34b, 34e, r2, r3; the open threads of the reaction plan) and today's session log | audit §6, §9 item 2 | this change |
| 37 | Correct the specification figures that are wrong in the tree: adaptive mesh's "about 50 leaves in a cell" (88 measured) and "6913 leaves in all" (4096 holds), and the particles test named `...TheDefaultIsOne` that asserts 2. A contract change (ADR 0004), its own pull request | `docs/JOURNAL.md` §6; audit §6 D9 | done: re-derived by running the spec's own functions over 1000 generated units (most in one cell 88, total 3595 to 3778) and by the formula (256 + 3 x 5 x 256 = 4096; the 6913 counted 9 splits per hotspot, but only levels 4 to 8 split). The prose of `adaptive_mesh/spec.hpp` and one test comment now say 88 and 4096; the particles default is 2 in the header and in every use, so the test is renamed `...TheDefaultIsTwo` |
| 38 | Signals during the setup, the isolation re-runs and the writing of the result files take the default action; a signal in the last tick is dropped. Research first: how long the setup takes on the slowest machine, and what the re-run ladder does on a stop | `docs/journal/34b-graceful-stop.md` D2, "What is not done" | open |
| 39 | Explain two single test failures, each seen once in CI: `CliJournal.ARunWritesItAndTheNextOneSaysHowItEnded` (#114) and `ControlOverRealWorkers.ADutyCycleMakesOneWorkerDoLessThanItsNeighbour` (#115). Stress both under load and under the coverage build with `--timeout 900`, keep the output, change nothing before it is read | `docs/JOURNAL.md` §4.23, §6 | first explained and fixed (the `stop` journal entry is not written when the worker leaves at its own deadline first: 16 of 200 runs; `docs/journal/40-two-single-failures.md`); second not reproduced in 212 runs, failure message now prints both counts. The 500 ms blocking read cannot reach either test as it stands |
| 40 | The explore load window starts at the last launch, not at the controller's first tick of load: record a start instant in the controller. Measure the size first | reaction plan B4 | open |
| 41 | Pin ShellCheck, clang-format-18 and clang-tidy-18 by version, or document why the major version is enough; document that `tools/` has no C++ | item 12; review R-07, R-32 | done: versions recorded in `tools/linter-versions.txt`, checked by `tools/check-linter-versions.sh` in `ci.yml` and `coverage.yml`, options in `docs/journal/39-linter-pins.md`; the tree is clean under ShellCheck 0.9.0, CI's version |
| 42 | `tools/capture-sysfs.sh`: planned for M3, never built; it is how a contributor sends the `/sys` and `/proc` of a real machine (the F21 captures) | `docs/IMPLEMENTATION.md` §8; `docs/JOURNAL.md` §6 | built 2026-12-17 (`tools/capture-sysfs.sh`, scrubber tested in `tests/tools/test_validation.sh`); run by `validate-all.sh`, so each validated machine yields a fixture. Not run on a machine with sensors yet |
| 43 | One page per owner question (the five in "Standing items"), with the options, the measurements that can be made without the owner's machines, and the evidence that settles it; the schema change and the `incomplete` verdict written as two unmerged changes | audit §10 | pages written 2026-12-17 (`docs/research/`): the five questions, each with options, evidence and a brief; the owner's share is stated on each page. The page on why a run ended is implemented (item 47): the schema change is made, and the verdict is left as it was |
| 44 | Scripts that shrink the hardware validation: a thermal step for `packaging/validate-machine.sh` (five searches, the same worst case, overlapping intervals, written to the results file); a summary writer for `tests/hardware/`; one script that assembles the stick and runs section 4 and the live-medium steps; the ceiling check of `docs/hardware-validation.md` §8.6 | audit §10; 34d | built 2026-12-17: `packaging/validate-all.sh` (one command per machine, `--quick`/full, explicit ceiling), the thermal step with `tools/check-t11.sh`, stop-latency, sensor, cache-line and ceiling checks, `tools/summarize-validation.sh`, `packaging/stick.sh`, checklist rewritten. Run here in `--quick` on a machine with no sensor; the sensor, T11 and device-writing paths are not exercised on hardware (item 46 is the soak step, five hours in full mode) |
| 45 | Rehearse the release workflow on a throwaway pre-release tag, to run its tag path and its `publish` job, which have never run | audit §10; `docs/journal/34-release-1-0.md` D4, D5 | research written (`docs/research/release-rehearsal-2026-12-17-0517-UTC.md`); recommends a dispatch input that makes and deletes an untagged draft; rehearsal not run |
| 46 | A five-hour real run of the mixed workload: M5 criterion 1 has only the two-hour nightly soak behind it (`MixedSoak.AFiveHourScheduleIsMadeWholeAndKeepsEveryCountInRange` checks the schedule's counts, not a run). Covered by the six-hour hardware soak (34d), or a one-off run on a CI runner | audit §4 M5 | open |
| 47 | A stopped run (the ceiling, SIGINT, SIGTERM) printed `verdict: clean` beside its exit code 7, 130 or 143 | audit §7.2; `docs/JOURNAL.md` §6; `docs/research/ended-by-and-the-verdict-of-a-stopped-run-2026-12-17-0416-UTC.md` | done in this change: result schema 4 carries `requested_duration_ns` and `ended_by`, and the console prints `run: ended by ...` above the verdict (`docs/journal/39-ended-by.md`). Left: the per-worker `termination` suffix, kept for one more version; `explore` still reports a cut-short trial through its own text |
| 48 | The review of the temperature ceiling (pull request 107): three findings | `reviews/review-response-2026-12-17-0355-UTC.md`; `reviews/reaction-plan-external-review-2026-12-17-0420-UTC.md`; `docs/journal/37-ceiling-review-fixes.md` | confirmed by failing tests and fixed |
| 49 | The review of the graceful stop (pull request 114): six findings | `reviews/review-response-2026-12-17-0405-UTC.md`; `reviews/reaction-plan-external-review-2026-12-17-0420-UTC.md` and `...-0510-UTC.md`; `docs/journal/37-ceiling-review-fixes.md` | confirmed by failing tests and fixed |
| 50 | The review of the journal and ipc fixes (pull request 110): three findings | `reviews/review-response-2026-12-17-0406-UTC.md`; `reviews/reaction-plan-external-review-2026-12-17-0800-UTC.md`; `docs/journal/40-journal-ipc-review-fixes.md` | confirmed by failing tests and fixed |
