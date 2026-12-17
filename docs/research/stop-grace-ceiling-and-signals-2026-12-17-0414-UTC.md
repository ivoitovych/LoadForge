# Research: the first grace period of the stop ladder, for the ceiling and for signals

**Written:** 2026-12-17 04:14 UTC
**Tree:** `origin/main` at `b2c0fb7`; the binary measured is a Release build of it (GCC 13.3, tests off).
**Question owner:** `docs/journal/34a-temperature-ceiling.md` D6 and `docs/journal/34b-graceful-stop.md` D3, ROADMAP "Standing items", question 1.
**Status:** research. Nothing in `src/` or `tests/` was changed.

## 1. The question as it stands in the tree

A run is stopped the same way whatever stopped it: the deadline, the temperature ceiling, or the first
SIGINT or SIGTERM. The controller writes `Stop` on each worker's control pipe (`Run::request_stop`), waits
`grace.stop_ns` for the worker to leave, sends SIGTERM, waits `grace.kill_ns` and sends SIGKILL
(`escalation_due`, `src/controller/safety.cpp`). The values:

| Run | `stop_ns` | `kill_ns` | Where |
|---|---|---|---|
| null workload | 1 s | 1 s | M1 defaults |
| any run with a verifying worker | 10 s | 1 s | `kVerifyingStopGraceNs`, `src/main/cli.cpp:94` |
| a schedule (`mixed`, `cycling`) | 5 s | 1 s | `kScheduledStopGraceNs`, `src/main/cli.cpp:66,938` |

The 10 s exists because a worker sees `Stop` only between slices, a slice is at least one verified unit,
and a unit has no upper bound in the contracts; a ThreadSanitizer run of a dense-linear unit took about
1.5 s (`src/main/cli.cpp:85-94`). The open question: a machine at its ceiling gets hotter for those seconds,
so should a stop by the ceiling, or by a signal, use a shorter first grace? 34a D6 left it open; 34b D3
chose the deadline's grace for the first signal and made the second signal the way out (SIGKILL to every
worker at once).

An independent reviewer's opinion of 2026-12-17: "a bounded emergency-specific grace (document and test the
worst-case stop latency)".

## 2. Evidence

### 2.1 What the code allows, by derivation

From the moment a sensor first reads at or above the ceiling to the moment the last worker is gone:

| Step | Bound | Source |
|---|---|---|
| the chip updates its reading | not read by this project; the chip's own interval | not determined: hwmon `update_interval` is per driver and was not read for this audit |
| the sampler takes a round | `sample_interval_ns`, 100 ms by default; **whatever the user gives `--sample-interval`** | `RunOptions::sample_interval_ns`, `orchestration.hpp:122`; the reviewer's finding 1 |
| the controller looks at the timeline | once per tick, 100 ms | `RunOptions::interval_ns`, `orchestration.hpp:47`; `Run::tick` calls `enforce_temperature` after `take_round` |
| the worker sees `Stop` and leaves | at most the rest of its slice: one unit at least, otherwise about 50 ms (half the heartbeat interval, `kTargetDivisor`, `verified_run.cpp:42`) | measured below |
| a worker that does not leave | `stop_ns`, then SIGTERM (no worker handler: the default action ends the process at once), then at most `kill_ns` to SIGKILL | `src/worker/` has no SIGTERM handler (`grep`); only SIGPIPE is ignored (`entry.cpp:627`) |
| the controller sees the exit | the next tick, up to 100 ms | `Run::reap` runs once per tick |

So, with the defaults, the worst case from sample to last exit is
`sample (0.1 s) + tick (0.1 s) + stop_ns (10 s) + kill_ns (1 s) + tick (0.1 s)` = **11.3 s** for a verifying
run, 6.3 s for a schedule, 2.3 s for a null workload. With `--sample-interval 60s` the first term is 60 s and
the ceiling is not a bound at all (the reviewer's finding 1, being fixed separately). The post-stop steps
(a last telemetry round, the drain of the record pipes, bounded by one `stop_ns` per channel in
`drain_after_death`, `orchestration.cpp:1291`) come after the workers are gone and do not add load.

### 2.2 Measured: SIGINT to exit, eleven workloads, `mixed` and `cycling`

Release build, four workers (one per vCPU), default footprint 32 MiB, `--duration 90s`, SIGINT sent about 2.5 s
into the run. This VM has no temperature sensor, so the ceiling's own path (sample, tick, enforce) was not
run; the part after `request_stop` is the same code. The machine is shared with three other builders:
`/proc/loadavg` is given beside each pass (4 vCPUs, so a load of 14 is a queue of three to four runnable
threads per CPU).

| Workload | Pass 1 (load 13.4 to 14.7): SIGINT to process exit | Pass 2 (load 3.7 to 6.3): first worker exit | Pass 2: last worker exit | Pass 2: \`run ended\` line |
|---|---|---|---|---|
| adaptive_mesh | 53 ms | 11 ms | 49 ms | 149 ms |
| compression | 54 ms | 25 ms | 52 ms | 54 ms |
| dense_linear | 44 ms | 9 ms | 34 ms | 135 ms |
| fft | 70 ms | 8 ms | 47 ms | 147 ms |
| graph | 51 ms | 17 ms | 70 ms | 171 ms |
| monte_carlo | 145 ms | 14 ms | 21 ms | 21 ms |
| particles | 46 ms | 15 ms | 52 ms | 52 ms |
| raytrace | 56 ms | 23 ms | 45 ms | 45 ms |
| sort | 81 ms | 20 ms | 47 ms | 48 ms |
| sparse | 51 ms | 21 ms | 26 ms | 26 ms |
| stencil | 40 ms | 14 ms | 34 ms | 34 ms |
| mixed | 59 ms | 1 ms | 63 ms | 63 ms |
| cycling | 19 ms | 0 ms | 11 ms | 11 ms |

Pass 2 times are the console's own timestamps of the `worker N ... exited` lines and of `run ended` against the
line `SIGINT received: stop requested`; pass 1 is the shell's clock from `kill -INT` to the process's exit. Every run exited 130, every worker
completed (`exited with code 0`), every verdict was `clean`. The longest single figure in either pass is 171 ms (graph, `run ended`, which includes waiting for the next
tick and sampling round). A unit in a Release build is therefore a few tens of milliseconds even with
four workers sharing four CPUs with ten other runnable threads; the 10 s grace is about 60 times the longest
stop measured, and about 140 times the longest last worker exit (70 ms).

### 2.3 Measured: the ladder when a worker does not answer

A worker was frozen with SIGSTOP (it can neither read `Stop` nor act on SIGTERM; only SIGKILL reaches it) and
SIGINT was sent at once. `sort`, two workers, load 11.3:

| Event | Time after SIGINT |
|---|---|
| `Stop` written, the healthy worker leaves | 35 ms |
| `sent signal 15 (heartbeat stale)` | 9.957 s |
| `sent signal 9 (heartbeat stale)` | 10.962 s |
| `killed by signal 9`, report printed | 11.070 s |
| process exit, by the shell's clock | 11.074 s |

The result: `1 of 2 worker(s) completed`, worker 0 `timed out; killed by signal 9`, **verdict: incomplete**,
exit 130. This is the derivation's 10 s + 1 s, measured, and it is the only way a stop takes longer than
the unit.

### 2.4 What the project's documents committed to

- `docs/PLAN.md` F9: orphaned workers "with no ceiling enforced" are "strictly worse than the problem the
  split was introduced to solve"; software thermal protection is "a backstop behind the CPU's own throttling"
  (quoted in 34a D3). The ceiling is a backstop, so the point of its stop is to be bounded, not fast.
- `docs/safety.md` §2 states the 10 s and 11 s figures to the user.
- 34a D6: "a worker killed mid-unit is a worker whose unit is lost and whose fate says so, and the owner's
  decision on the trade (a hot machine for up to 11 s against a killed unit) is not mine".
- 34b D3: the first signal gets the deadline's grace "because a worker killed in the middle of a unit is a
  worker whose unit is lost"; the second signal kills at once.
- `src/controller/results/verdict.cpp`: a worker whose fate is not clean makes the verdict `incomplete`;
  so a worker killed by a shorter grace costs the verdict, not only a unit. A stopped run that is not clean
  is already ranked below 7 and 130/143 in the exit code.

### 2.5 How comparable tools handle it

Read through a page-fetching tool that summarises a page, so the quotation is the tool's, not a reading of the
whole page; where a page was cut off it is said.

| Tool | What its documentation says |
|---|---|
| stress-ng (`stress-ng.1`, upstream master, read in two parts) | SIGALRM, SIGINT and SIGHUP "make it terminate all stressor processes" and clean up temporary files and shared memory; SIGTERM is not mentioned; the exit status is 0 success, 1 harness error, 2 a stressor failed, 3 failed to initialise, 4 not implemented, 5 "a stressor has been killed by an unexpected signal", 6 unexpected exit, 7 "bogo ops metrics may be untrustworthy" after a kill during a counter update. It has `--thermalstat` and `--tz` that only report temperatures, and no option that stops a run at a temperature. It has no stated grace period. |
| stressapptest (README) | Exit status, interrupted runs and temperature: not stated. It warns that a marginal system "may become a brick" if components overheat. |
| memtest86+ (README) | Escape "exits the test and reboots the machine"; a temperature display can be switched on at startup; no limit. `maxpasses` stops after a number of passes and emits a final log line before the reboot. |
| fio | not found: the documentation pages read (the first 100000 and 300000 characters) said nothing of SIGINT, SIGTERM or exit status. Not checked further. |
| mprime/Prime95 | the readme's torture-test section says nothing of a temperature limit; "Stop" is "the same as hitting the ESC key". Its `stress.txt` was not found (404). |
| y-cruncher, HPL | not checked (the y-cruncher page returned 404; HPL not tried). |

None of the tools read documents a bounded stop latency, and none stops at a temperature by itself. A
reported, bounded, tested latency would be unusual among them, not behind them.

## 3. Options

| # | Option | Costs | Breaks | Reversible | Forecloses |
|---|---|---|---|---|---|
| A | Do nothing. Keep 10 s for all causes | nothing | nothing | yes | nothing; the stuck-worker case costs 11.3 s |
| B | Document the latency formula and test it (no behaviour change) | one test per cause, one paragraph in `docs/safety.md` §2 | nothing | yes | nothing |
| C | A separate, shorter first grace for the ceiling only (`Grace::emergency_stop_ns`, 2 s); signals keep the deadline's | one field, one branch in `request_stop`, tests | a healthy worker slower than the grace is killed mid-unit and the verdict is `incomplete`; exit 7 outranks it | yes (set the field equal to `stop_ns`) | nothing |
| D | C, and the same shorter grace for a first signal | as C | a Ctrl-C on a slow build (sanitizers, 1.5 s units) kills healthy workers | yes | the "stopped as at the deadline" promise of 34b D3 |
| E | On the ceiling, skip `Stop` and send SIGTERM at once | smallest code | every worker's unit is lost on every ceiling stop, including the common case where the unit takes 30 ms | yes | the clean-exit record of a ceiling stop |
| F | A configuration key for the grace (`limits.stop_grace`) | schema and parser | nothing | additive, but a key that cannot be removed once released | a default the project can change freely |

## 4. Conclusion

**Strongly supported (additive, no cost): B.** The latency has a closed form with a default of 11.3 s and the
measured behaviour matches it to 0.1 s; nothing documents or tests it. **Supported, moderate: C.** The grace
exists for slow units; a ceiling stop is the one stop where a lost unit costs nothing (the run is already
cut, exit 7 outranks the verdict) and a hot machine costs the most. Measured stops complete in at most 171 ms
in a Release build under heavy load, so 2 s leaves more than ten times that. It is additive and reversible,
and it leaves the signal path alone. **Not supported: D, E, F now.** D trades the guarantee 34b made for a
saving of seconds only in the stuck-worker case, where the second Ctrl-C already is the way out. E loses
units in the common case. F adds a public key before anyone knows a value worth setting.

The number 2 s is a judgement; the evidence bounds it from below (well above the 171 ms) and from above
(the 5 s of a schedule, the 10 s default). **What stays with the owner:** nothing that cannot be settled by an
experiment on a slow machine. The experiment: on the slowest machine to be validated (a single-board ARM64
computer), run the measurement of §2.2 for the eleven workloads with `/usr/bin/time` and record the largest
last-exit; if it is above 500 ms, raise the emergency grace to four times it.

## 5. Implementation brief (for someone who knows the controller)

1. `src/controller/safety.hpp`: add `std::int64_t emergency_stop_ns` to `Grace` (default 2'000'000'000;
   `operator==` is defaulted, so the fakes compare). Add a free function
   `std::int64_t first_grace_ns(const Grace&, StopCause)`, with `StopCause` the three values
   deadline, signal, ceiling; the first two return `stop_ns`, the ceiling returns
   `min(stop_ns, emergency_stop_ns)`.
2. `src/controller/orchestration.cpp`: `Tracked` gets `stop_cause` set in the three places that call
   `request_stop` (the deadline in `tick`, `enforce_temperature`, the signal path); `escalation_due` is
   called with the grace for that cause.
3. `src/main/cli.cpp`: `allow_for_verified_units` and the schedule branch keep `stop_ns` as they are and do
   not touch `emergency_stop_ns`; `explore`'s `run_ns` computation (`cli.cpp:976`,
   `trial_runner.cpp:183`) uses `stop_ns`, which stays the upper bound.
4. Tests: in `tests/unit/controller` (fake clock and fake workers that ignore `Stop`): SIGTERM is sent at
   exactly `emergency_stop_ns` after a ceiling stop and at `stop_ns` after a deadline stop and after a
   signal; the whole path, `sample + tick + grace + kill_ns + tick`, is asserted as a bound for the three
   causes with a worker that never answers (this is the "worst-case stop latency" test). In
   `tests/supervision/temperature_test.cpp`: a real worker that ignores `Stop` (the existing fake worker
   catalogue has one) is gone within `emergency_stop_ns + kill_ns` plus a tolerance and the fate and the
   verdict say it was killed.
5. Documents: `docs/safety.md` §2 (the formula, the three defaults, the worst case 11.3 s / 6.3 s / 2.3 s and
   the ceiling's 3.3 s), `docs/architecture.md` §7 if it states the grace, `docs/journal/` a fragment
   recording this page's measurements, `docs/ROADMAP.md`. No schema change.
6. Do not change the signal path or the second signal. The reviewer's finding 1 (an unbounded sampling interval)
   is a separate change: the formula's first term is only a bound once it is.
