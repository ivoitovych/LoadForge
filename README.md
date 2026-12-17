# LoadForge

**A lightweight, composable, self-verifying hardware reliability and load-testing framework for Linux.**

LoadForge builds complete, realistic computational workloads to stress the whole
CPU–cache–memory complex, continuously verifies that the machine still computes
*correctly* under that stress, and records how the physical machine reacted —
power, temperature, frequency, throttling, bandwidth — on a single common timeline.

---

## Project status

> **1.0 candidate. M0 to M6 are merged; M7, hardware validation, waits for real machines.**

| | |
|---|---|
| **Phase** | Everything through M6 is on `main`. M7 (this document set, packaging, the release workflow and the hardware-validation checklist) is built; its exit criterion, validation on real x86-64 and ARM64 machines and on live media, needs the owner's hardware and is not yet met. The queue is [`docs/ROADMAP.md`](docs/ROADMAP.md) |
| **Version** | The binary reports `0.0.0-m2` until the release commit sets the version; a release tag must equal what `loadforge --version` prints |
| **Commands** | `stress` (eleven verified workloads and two scheduled runs), `explore` (worst-case search), `journal`, `selftest` (check this build on this machine before a long run), `--check-config`, `--version`, `--help`, `--selftest-digest` |
| **Tests** | 100% line, branch and function coverage with zero exclusions, gated in CI; a per-module test-obligation ledger, also gated; mutation testing, weekly (the sweep has failed on every scheduled run since 2026-10-26; the work is in [`docs/ROADMAP.md`](docs/ROADMAP.md)) |
| **Known gaps** | The temperature ceiling is yours to set and has no default: a run without one is not stopped for heat ([`docs/safety.md`](docs/safety.md) §1). An uncorrected hardware error is a finding, not an automatic stop. No `benchmark` mode. No outside reviewer has seen the whole tree |

| Document | What it is |
|---|---|
| [`docs/architecture.md`](docs/architecture.md) | How it is put together: controller and workers, a run in order, verification, results |
| [`docs/telemetry-sources.md`](docs/telemetry-sources.md) | What is read from the machine, from where, and what makes it absent |
| [`docs/safety.md`](docs/safety.md) | What the tool protects, what it does not, and what to do before a run |
| [`docs/hardware-validation.md`](docs/hardware-validation.md) | The checklist for validating a release on real machines and live media |
| [`packaging/README.md`](packaging/README.md) | Building the release artifacts and the Debian package |
| [`docs/PLAN.md`](docs/PLAN.md) | The development plan and design of record: a critical review of the draft, the architecture, the directory layout, the testing strategy, milestones and risks |
| [`docs/IMPLEMENTATION.md`](docs/IMPLEMENTATION.md) | The build order to 1.0: what each milestone delivers, the module ledger, and the doctrine that makes "every execution path is tested" decidable rather than aspirational |
| [`docs/JOURNAL.md`](docs/JOURNAL.md) | The engineering journal: facts established by experiment (several contradict the obvious reading of the manual pages), decisions and the alternatives rejected, and the mistakes that earned a structural fix |
| [`docs/result-schema.md`](docs/result-schema.md) | What `run.json` and `run.csv` hold |
| [`docs/determinism.md`](docs/determinism.md) | The determinism contract: normative, required reading before touching numerical code |
| [`docs/verification.md`](docs/verification.md) | The verification doctrine: oracles vs golden vectors, fault injection, fault isolation |
| [`docs/platforms.md`](docs/platforms.md) | Supported components, the platform audit, and what may be adapted later versus what must be right now |
| [`docs/DESIGN-DRAFT.md`](docs/DESIGN-DRAFT.md) | The original project description: a **working draft**, preserved verbatim; parts are superseded by the plan |
| [`CONTRIBUTING.md`](CONTRIBUTING.md) | How to contribute, and the three rules that are not obvious |
| [`LICENSE`](LICENSE) | GPL-3.0-or-later |

Read `docs/safety.md` before your first run. Read `docs/JOURNAL.md` before writing code
that touches the kernel, the toolchain, or a CI gate; it records the things that were
wrong until an experiment corrected them.

---

## The idea

Many stress tools report the same thing:

```text
CPU utilization: 100%
```

That number says almost nothing. Two workloads can both pin every core at 100%
while producing radically different physical conditions inside the machine — one
drawing 72 W and heating the die at 4.8 °C/s, the other drawing 49 W but
saturating DRAM and the cache-coherence fabric.

LoadForge is built to answer the questions that actually matter:

- Which workload causes the highest package power?
- Which heats the silicon fastest, and which reaches the highest equilibrium temperature?
- Which stresses DRAM and the memory controller hardest?
- Which generates the most cache-coherency traffic?
- Which triggers the most thermal or power throttling?
- **And can this machine execute all of them correctly, for hours, without a single wrong bit?**

---

## What makes it different

**Real algorithms, not busy loops.** Reliability tests are complete computational
workloads — dense linear algebra, FFT, PDE stencils, graph traversal, ray tracing —
each exercising the whole hardware complex but with a *different distribution of
pressure* across it.

**Self-verifying computation.** A test does not merely produce heat. It continually
proves the hardware is producing correct results, using residuals, mathematical
invariants, exact checksums, and round-trip identities. The goal is to catch silent
data corruption, not just crashes and hangs.

**Load Signature, not a percentage.** Every test emits a multidimensional record of
hardware pressure: a summary (minimum, maximum, mean, standard deviation, first, last and
slope for a gauge; delta and rate for a counter) of power, energy, frequency, temperature,
memory and the raw cycle, instruction, cache-miss and branch-miss counters, plus the
verification errors. The derived figures (IPC, miss rates, memory bandwidth, throttling
time, equilibrium temperature) are not computed yet; they are a known gap.

**Deliberate workload diversity.** There is no single universal maximum-load program.
A memory-latency workload leaves execution units idle; a compute-dense SIMD workload
barely touches DRAM. LoadForge ships roughly a dozen whole-system workloads with
different dominant characteristics.

**Automatic worst-case search.** Rather than assuming in advance which instruction
sequence is worst, LoadForge can search the space of workload mixtures to find what
stresses *your particular machine* hardest.

**Lightweight and native.** C++20 and Linux interfaces. No Python runtime, no JVM,
no heavyweight numerical framework, no large dependency graph.

---

## The workloads

Twelve integrated reliability runs. Eleven are workloads; the twelfth is made of the others.

| # | `--test` name | Dominant character |
|---:|---|---|
| 1 | `dense_linear` | Dense linear algebra: FP / SIMD / FMA, compute-bound |
| 2 | `sparse` | Sparse solver: memory latency, irregular access |
| 3 | `fft` | FFT / spectral transform: shifting locality, transposes |
| 4 | `stencil` | Finite-difference / PDE stencil: sustained RAM bandwidth |
| 5 | `particles` | Particle / N-body: mixed FP, irregular, dynamic |
| 6 | `raytrace` | CPU ray tracing: branch-heavy, unpredictable control flow |
| 7 | `sort` | Sorting / merge / database-style: integer, writes, TLB pressure |
| 8 | `compression` | Compression / integrity pipeline: integer, bit manipulation, exact round-trip |
| 9 | `graph` | Graph / network analysis: coherence traffic, pointer chasing |
| 10 | `monte_carlo` | Monte-Carlo simulation: parallel bursts + synchronized reductions |
| 11 | `adaptive_mesh` | Adaptive mesh / dynamic structures: continuously changing workload shape |
| 12 | `mixed` | **The dynamic mixed-system run**: workloads rotate across the workers and the workers across the CPUs, every unit still verified |

`cycling` is a thirteenth name, not a workload: thermal and power cycling of one workload
by level of duty or by number of working cores.

Every workload has an independent reference oracle, a declared determinism class, and
fault-injection tests. Beneath them sits a layer of small primitive kernels (integer,
floating point, SIMD, cache, memory, branch, atomic) used by the workloads.

---

## Build, test, install, run

```bash
cmake --preset debug && cmake --build --preset debug -j"$(nproc)"
ctest --preset debug -j"$(nproc)"
build/debug/loadforge --version
```

Presets: `debug`, `release`, `asan`, `tsan`, `coverage`, `simd-scalar`, `static`, `static-headers`.

**Install.** Release artifacts are built by `packaging/build-release.sh` (and, for a tag,
by the `release` workflow) and come in two forms, with checksums, for x86-64 and ARM64:

- the **static** build, a single file that needs nothing from the system, for live and
  rescue media and for any Linux older than Ubuntu 24.04;
- the **dynamic** build, as a tarball and as a Debian package, for **Ubuntu 24.04 or later**.

```bash
sudo apt install ./loadforge_VERSION_ARCH.deb          # dynamic, Ubuntu 24.04+
tar -xzf loadforge-VERSION-linux-ARCH-static.tar.gz    # static, anywhere
```

See [`packaging/README.md`](packaging/README.md).

**Run.**

```bash
loadforge stress --test sort --duration 2s             # one verified workload, a worker per CPU
loadforge stress --test sort --duration 2m --max-temperature 85   # stop if any sensor reads 85 C
loadforge stress --test mixed --duration 1h --journal run.journal --output json --output-dir out
loadforge stress --config run.toml                     # a run from a configuration file (below)
loadforge --check-config config/quick.toml             # check a configuration without running it
loadforge explore --objective frequency.busy_ticks:rate:higher \
    --candidate one:sort:1 --candidate two:sort:2 --duration 4s \
    --replicates 1 --final-replicates 2 --reference-replicates 1
loadforge journal run.journal                          # how a previous run ended
```

A run prints, first, which telemetry this machine offers and why anything is absent; then
a banner of what each worker will do; then the supervision of the run; then why it ended and the verdict:

```text
loadforge 0.0.0-m2: stress for 2s with 4 worker(s)
  workload sort: 1 thread(s) on cpu 0, footprint 32MiB, 12 unit(s) resident, scalar path
  ...
[2.017 s] deadline reached: stop requested
run ended after 2.238 s: 4 of 4 worker(s) completed
  worker 0 (pid 7452): completed; exited with code 0; progress 5; stop requested
    verification: 5 unit(s) computed; the oracle checked 5 of them over 655360 sampled block(s) and found 0 wrong, 0 not checked; the input bracket covered 5 unit(s) and found 0 wrong
    findings: 0 wrong result(s), 0 check(s) not performed
run: ended by the deadline (2.000 s requested)
verdict: clean
```

The `run:` line says why the run ended (the deadline, a signal, the temperature ceiling, or every
worker having left) and the verdict says what was checked: a run stopped early can be `clean`, and
the `run:` line is where its shortness shows (`ended_by` in the result files).

A configuration file names the mode, the duration, optional limits and the workloads:

```toml
schema_version = 1

[run]
mode     = "stress"
duration = "30s"

[limits]
memory = "512MiB"

[[workload]]
name    = "sort"
threads = 2
memory  = "64MiB"
```

`config/quick.toml` names the `null` workload, which exercises the supervision and
verifies nothing: it exits 0 with the verdict `incomplete`. Name a real workload to verify.
An unknown key is refused by name. `run.duration` may be at most about 73 years. `limits.max_temperature_c` (1 to 150) is a temperature
ceiling: the run stops when any sensor reads that much or more, and is refused if no sensor
can be read (`docs/safety.md`). `stress --test` and `explore` take the same ceiling as
`--max-temperature C`. With `--journal FILE` a file that is not a journal is refused and
left where it is (not renamed), and so is a journal another run holds open.
Result files are written to a `.partial`, fsynced, renamed, and the directory fsynced.

**Exit codes** (`loadforge --help` has the same list):

| Code | Meaning |
|---:|---|
| 0 | clean: everything was checked and nothing was wrong |
| 1 | refused: the configuration was refused, or the run could not start |
| 2 | usage: the command line is wrong |
| 3 | the run ended with a worker that did not complete |
| 4 | a result file could not be written |
| 5 | a fault: a wrong result, or an error the hardware reported, corrected or not |
| 6 | a check was not performed: a run with a verified workload that checked nothing is not clean |
| 7 | the temperature ceiling ended the run: a sensor read at or above `max_temperature_c`, or no sensor could be read any more |
| 8 | `loadforge selftest` only: a check failed, so this environment is not trustworthy for a hardware verdict |
| 130, 143 | `SIGINT` (Ctrl-C) or `SIGTERM` stopped the run: the shell's `128 +` the signal. The run was stopped as at its deadline and is reported, written and journalled like any other |

When several apply, the first of 5, 7, 4, 130/143, 3, 6 is the code: a fault is the finding
and outranks everything; 7 outranks a failed write (4), the workers it killed (3) and the
checks it cut short (6), because it is why they happened. 130 and 143 sit below a failed
write, which a user who pressed Ctrl-C cannot know from the signal alone, and above 3 and 6,
which the stop explains (a worker that had to be killed, checks cut short). A ceiling that
cannot be read when the run starts is not 7: nothing started, and that is a refusal (1).
A signal during the setup before the workers start, and one while the result is written,
has its default action, as it always had; one while the wrong results are being repeated ends the re-runs, marks the
rest not performed and still writes the result. A run the ceiling or a signal ended does not
re-run its wrong results in fresh processes (`docs/safety.md` §2): they keep their exit code, 5,
and say that the isolation was not performed. `explore` uses 0, 1, 2, 3, 5, 6, 130 and 143 for the same things: 3 is a trial
that could not be run, one the ceiling ended included (unless that trial had already found a
wrong result: then 5, and the finding is said); 5 is a finding in a candidate's or the
reference's trial, or a corrected hardware error in a scored trial (the trial is scored and
flagged, the exit is 5 as for `stress`; a reference trial that finds something ends the
search with a report of what was measured and no worst case); 6 is a candidate's or the
reference's trial that did not finish, or one that held no reading of the objective; 130 or
143 is a search a signal stopped: the trial under way is stopped, no more are run, and the
report is what was measured, with no worst case (it outranks 6 and is outranked by 5). The
verdict is one of `clean`, `corrected errors`, `incomplete`, `findings`.

With a temperature ceiling the sampler never runs slower than once a second: a longer
`--sample-interval` is shortened to 1 s, and the banner says so.

`explore` options worth knowing: `--elimination` is 1 to 1024; the settle window may not
exceed `--settle-max`; for the statistics `rate`, `delta`, `stddev` and `slope` the duration
must be at least twice `--sample-interval`. The report says which trials did not settle,
which had corrected hardware errors, which rivals are not compared by an interval, and which
rival the ranking is against (the eliminated one with the worst mean, named in the ranking
line); the winner's claim is from replicates run after it was chosen.

`loadforge selftest [--isa PATH] [--footprint SIZE] [--seed N] [--verbose]` is the command to
run first, on a new machine, a new build, or before a long run. It compares the golden digest
(below) with the one this source tree expects, then runs three units of every workload at
3 MiB on the path this CPU would use (and on the scalar path too, when that is another), each
unit checked by the workload's independent oracle through the code a stress run uses. It
prints one line per check and a verdict, and takes a few seconds. Exit 0: every check passed.
Exit 8: a check failed, and the environment is not trustworthy for a hardware verdict: the
machine may be faulty, the build or the tool may be broken, or the platform may be
unsupported, and selftest does not say which. Exit 1: an `--isa` this CPU or build cannot
run. Exit 2: usage. A pass says a verdict is possible here, not that the hardware is sound.

`--selftest-digest` prints a hash over a fixed corpus; for one version it must be the same
on x86-64 and ARM64 (`docs/determinism.md`).

---

## Scope

**In scope for the first version:** CPU execution units, the full cache hierarchy,
the memory subsystem and controller, virtual-memory machinery, the multicore
interconnect and coherence fabric, and platform-level behaviour (power, frequency,
thermal, cooling).

**Deliberately out of scope for now:** SSD testing (the suite actively minimizes
persistent writes), discrete GPU testing (keeps LoadForge usable on live media and
systems without proprietary drivers), and generic PCIe saturation.

---

## Testing and quality commitment

This is a tool whose entire purpose is to tell you the truth about your hardware.
A false "verification error" destroys its value as surely as a missed one. The
project therefore treats its own test suite as a first-class deliverable:

- **Independent reference oracles.** Every workload has a second, deliberately simple
  implementation derived from the mathematical definition. A blocked, vectorized GEMM is
  never verified by calling a blocked, vectorized GEMM again — that proves determinism,
  not correctness.
- **Fault injection** — every verification path has a negative test that deliberately
  corrupts data and asserts the corruption is caught *and classified correctly*.
- **Determinism tests** — each workload declares a determinism class, and the tests
  enforce exactly what was declared.
- **Out-of-process supervision.** A reliability tester should expect its workers to die.
  A controller process survives worker crashes and reports the telemetry leading up to
  them — which is the most valuable output the tool can produce.
- **Fixture-driven platform tests** — synthetic `/sys` and `/proc` trees, so telemetry
  parsing is testable on machines (and CI runners) that expose no real sensors.
- **Sanitizers**, including ThreadSanitizer, on a heavily multithreaded codebase.
- **100% line and branch coverage**, gated in CI from the first commit. Code and its
  tests land in the same change — there is no later campaign to lift coverage.
- **Mutation testing** as the primary quality metric, because at 100% coverage the
  coverage number can no longer tell a thorough test from an empty one.

The full strategy, including coverage targets and the test tier model, is in
[`docs/PLAN.md`](docs/PLAN.md).

---

## Requirements

**Reference platform: Ubuntu 24.04 LTS.** Ubuntu 24.04 is the declared minimum for the
dynamically linked build and the Debian package; the static build runs on older systems
and on live media.

- **Linux on x86-64 and ARM64** — both first-class. Individual telemetry sources are
  probed at startup and degrade gracefully when unavailable.
- **To build:** GCC 13.3 or Clang 18.1 (C++20), both first-class and CI builds with each;
  CMake 3.28+; Ninja. To run a release artifact you need none of these.
- **No third-party runtime dependencies.** The small amount of third-party code used is
  vendored and header-only; test-only dependencies are pinned and never linked into the
  shipped binary.

CI runs the full matrix — **{x86-64, ARM64} × {GCC, Clang}** — plus sanitizer jobs, a
scalar-only portability build, a cross-architecture determinism check, licence and DCO
checks, and a static release artifact. Running on ARM matters for more than
portability: ARM64 is weakly ordered where x86-64 is total-store-ordered, so a
memory-ordering bug that x86 would hide shows up there. In a tool like this that is
worth a great deal, because such a bug is indistinguishable from the hardware fault the
tool claims to have found.

---

## Safety notice

LoadForge drives hardware to sustained maximum power and thermal load. On a system with
inadequate cooling, a failing fan, degraded thermal paste, or an unstable overclock, that
is exactly the condition most likely to expose the problem, which is the point, but it
carries real risk.

What it does: a hard deadline for every run; a memory check, against what the configuration or `--footprint` states, before the workers start (the default footprint and `--workers` are not checked); a
temperature ceiling you can set (`limits.max_temperature_c`, or `--max-temperature C`),
which stops the run when any sensor the machine exposes reads that or more, and refuses to
start if none can be read; a heartbeat watchdog that stops a hung worker; workers that die
with the controller; a crash journal that survives a power cut; and no writes to the
machine's configuration (it reads `/proc` and `/sys`, and writes only the files you ask
for).

What it does **not** do: **it sets no ceiling for you.** A run with no `max_temperature_c`
is not stopped for heat, and the ceiling is software, behind the CPU's own throttling and
thermal shutdown and never instead of them. Ctrl-C stops the run as its deadline does and
reports it; a second one kills the workers at once. Set a ceiling you have chosen, start short, and do not run it unattended on a
machine whose cooling you have not seen work. The full account is
[`docs/safety.md`](docs/safety.md).

---

## License

**GPL-3.0-or-later.** See [`LICENSE`](LICENSE) for the full text.

Every source file carries `SPDX-License-Identifier: GPL-3.0-or-later`, and every
vendored component is checked for GPL compatibility in CI.

---

## Contributing

**Contributions are welcome — issues, forks and pull requests.** See
[`CONTRIBUTING.md`](CONTRIBUTING.md).

The most useful contribution right now is **review**: nothing here has had an outside
reviewer yet. The current review request, the newest
`reviews/review-request-*.md` ([this one](reviews/review-request-2026-10-20-1841-UTC.md)), lists what to look at,
area by area, with the files and the questions, and how to report what you find.

Two things worth knowing before you write code, because they are not obvious and are
strictly enforced: **an implementation is never verified by re-running itself** (every
workload has an independently derived reference oracle), and **every atomic operation
states its memory order explicitly**. Both rules exist because a bug in LoadForge would
be indistinguishable from the hardware fault it claims to have found.

Sign off your commits with `git commit -s` — the project uses the
[DCO](https://developercertificate.org/), not a CLA.

If LoadForge tells you your machine computed something wrong, please file it using the
**hardware failure** issue template. That is the report this project exists to receive.
