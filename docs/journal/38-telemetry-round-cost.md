# Journal fragment 38 -- what a telemetry round costs, and the test that failed on AWS

**Written:** 2026-12-17 (UTC; the probe runs are of 04:33 to 05:00 UTC)
**Change:** `src/main/telemetry_rig.*` (each source's reads are timed), `src/main/run_result.*` and
`src/main/cli.cpp` (the summary names a slow source), `tests/supervision/telemetry_death_test.cpp`, their tests.
**Evidence:** the throwaway branch `chore/telemetry-round-cost-probe` (a workflow that runs on pushes to it only; to be
deleted by the owner), its job logs, and the CI logs of PR 117 and of `main` at `b2c0fb7`.

## 1. The failure

`TelemetrySupervisionTest.AWorkerKilledMidRunLeavesTheTelemetryBeforeItsDeathInTheResult` failed on `ubuntu-24.04 / gcc` and
`asan / ubuntu-24.04` of PR 117, on the first run and on the rerun of the failed test, with the same numbers (33 points of
11 series, 6 samples, a death 511 / 498 ms after the first round). The same test failed on `ubuntu-24.04 / gcc` of `main` at
`b2c0fb7`, the first full run on main in two months. `ubuntu-24.04 / clang`, the scalar-only job and every ARM64 job passed.

## 2. What it is not

- **The runner image.** The "Version: 20261111.635" line in the failing logs is the *Hosted Compute Agent* (the provisioner),
  and it is the same in the passing log. The `Runner Image` block of all three logs reads `ubuntu-24.04`, `20261129.29.1`.
- **The compiler.** gcc and asan failed, clang passed, but the pairing is by host, not by compiler (below).
- **The controller's loop, the clock, or spawn.** On the failing host, `clock_gettime(CLOCK_MONOTONIC)` costs 25 ns,
  `poll(20 ms)` takes 20.06 to 20.13 ms, `sleep_for(50 ms)` 50.07 to 50.23 ms. The ticks are late only inside a round.
- **The capability probe.** It finds the same sources; on AWS it finds one more (below).

## 3. The mechanism

**The hosts.** The `Runner Image Provisioner` block of every job log says where the job ran:

| Job | Cloud | Result |
|---|---|---|
| PR 117 gcc, PR 117 asan, `main` gcc | AWS (us-west-2, us-west-2, us-east-1) | failed |
| PR 117 clang, scalar-only, static, format-and-tidy; every ARM64 job | Azure | passed |
| probe jobs, first run (10 jobs) | 3 on AWS (all `m8id.xlarge`), 7 on Azure | the 3 AWS hosts: `hwmon1` 0.4999 s per read; the 7 Azure hosts: every hwmon read under 2 ms |
| probe jobs, second run (16 queued; the first 8 to finish) | 2 on AWS, 6 on Azure | the same split; the AWS hosts' `hwmon1` again 0.5 s |

On AWS the job is on an `m8id.xlarge` (the instance metadata says so): KVM under Nitro, Intel Xeon 6975P-C, kernel
`7.0.0-1018-aws`, and a second NVMe device, the instance store. On Azure it is Hyper-V (Intel 6973P-C, 8573C, 8370C or
AMD EPYC 9V45, 9V74), kernel `7.0.0-1020-azure`.

**The file.** The thermal source reads every `hwmonN/tempM_input`. On the AWS host there are two hwmon chips, both
`nvme`: `hwmon0` is the EBS root volume, `hwmon1` is `Amazon EC2 NVMe Instance Storage`. Reading
`/sys/class/hwmon/hwmon1/temp1_input`, ten reads in a row, in milliseconds:

    0.058 0.038 500.157 500.248 499.565 500.221 499.860 500.112 499.728 500.070

`strace -T` of three reads of the file in a row: `read(3, "-150\n", ...) = 5 <0.000038>`, `<0.000019>`, then `<0.500014>`.
The wait is inside `read`, not in `open`. It is not CPU: 154 to 243 microseconds of thread CPU time in a read of 450 to 500
ms of wall time. Every other file takes 2 to 60 microseconds (`/proc/stat` 6.7, `/proc/meminfo` 3.5, `hwmon0/temp1_input`
15 to 40; the first read of a series of reads is also fast).

**What the limit is.** A read of `hwmon1/temp1_input` completes no sooner than 500 ms after the previous read of it
completed; after two free reads. Pausing before a read (from the second probe run, one AWS host):

    paused   0 ms -> read took 499.984 ms     paused 450 ms -> 49.936 ms
    paused 100 ms -> 399.909 ms               paused 490 ms ->  9.855 ms
    paused 250 ms -> 249.857 ms               paused 510 ms ->  0.459 ms
    paused 400 ms ->  99.660 ms               paused 1000 ms -> 0.240 ms

The pause and the read always add to 500 ms. Two readers share the limit: two threads of four reads each took 3.001 s in
all (the reads waited 0.5, 1.0 and 1.5 s), so another process that reads the sensor (a monitoring agent, `sensors`) takes
slots from LoadForge's. With 50 ms of other work between reads, every read took 449.8 ms. The 500 ms is the device's
(or the driver's); the kernel does not cache it. Whether it is the Nitro card or the `nvme` driver's handling of the
SMART log was not established, and the fix does not depend on it.

**The rounds.** The sampler calls each source in turn from the controller's own loop (`telemetry/sampler.hpp`: "the
sampler starts no thread"). A round on the AWS host, per source, from the real code (the scenario of the death test,
every `sample()` timed, 6 rounds in 3 s):

    thermal    wall 479898 / 499300 / 499720 us (min / median / max)   cpu 159 / 189 us
    frequency  42 / 59 / 62      memory  63 / 64 / 90      counters 1 / 1 / 25      fan, power, edac 1 to 2
    gap between round starts: 491.6 499.6 500.0 520.1 480.2 ms
    sampling: rounds=6 points=66 cost_ms=2969.942   (the run took 2991 ms)

On every Azure host the same source takes 1 to 3 us (or, with an extra hwmon chip, 0.2 to 2 ms), and the round 0.1 to 1.2 ms.

**The 33 points, 6 samples and 511 ms.** The 11 series are `thermal.sensor` x2, `frequency.busy_ticks` and `total_ticks`, and
7 `memory.*`. The controller takes a round on a tick when 50 ms have passed; the round takes 500 ms; so the loop ticks
every 500 ms and rounds come every 500 ms instead of every 60 ms. The kill is sent 700 ms after the `spawned` event. The
controller stamps a reaped worker with `clock_running_ns_`, the time its *tick began* (`Run::reap`), and finds the death
at the end of the tick that follows the kill; the stamp is early by up to one tick, here up to 500 ms. In the scenario run
the kill went at 245745.7 ms, the stamp was 245545.1 ms (200 ms before the kill) and the death was noticed at 246045.1.
Rounds began at 0, 491.6 and 991.2 ms after the first: three rounds up to the stamp at 991.2, which is the 33 points. On
the rerun, the stamp fell 511 ms after the first round. Both assertions were statements about the speed of the host's
sensors.

At the command line's default interval (1 s) the read is not blocked: reads are 1 s apart and the limit is 0.5 s. The
test took a 50 ms interval to get ten rounds into 700 ms, and so was the one place that read the file faster than the
device answers.

## 4. What it means for the product, in general

A sysfs read can block for a time the device sets. Here it is 500 ms because the NVMe device answers at most twice a
second; a drive that has to wake from a low-power state, a BMC behind IPMI, an ACPI thermal zone whose method takes tens of
milliseconds, a controller being reset (the AWS kernel command line has `nvme_core.io_timeout=4294967295`: a command the
device never answers is waited for without end) can be longer. `Source::sample` says it does not wait and its time is the
reads it makes (`source.hpp`, F17), but the sampler cannot hold a source to that, and the rounds are inline. So, **at any
sample interval shorter than the slowest read, the controller's tick stretches by the slowest read.** What that does at the
defaults (a 500 ms read):

| What | Default | With a 500 ms stall per tick |
|---|---|---|
| Heartbeat the controller gives workers (`interval_ns`) | 100 ms tick; `stale_after_ns` 2 s (10 s for verifying runs) | a beat every 0.5 s: a quarter of the allowance (a twentieth of the verifying one). Safe. Four such sources in a round would be 2 s: a false "controller lost" in the workers |
| The stop ladder (`grace` 1 s stop, 1 s kill; verifying runs 10 s stop) | steps judged on ticks | each step is seen up to 0.5 s late: a 1 s grace is escalated after up to 1.5 s. Delayed, not skipped |
| The temperature ceiling | checked on each round; blind allowance `temperature_blind_after_ns` 10 s | a crossing is seen up to one round late (0.5 s here; one second at the default interval anyway). The allowance of 10 s is 20 stalls: the ceiling is not declared unwatched by this. #120 judges the same allowance on every tick (`TemperatureWatch::starved`), and a 500 ms tick is far inside it |
| Reaping, `journal` flushes (`journal_interval_ns` 5 s) | tick | up to 0.5 s late |

The **defaults are safe**: the command line's sample interval is 1 s, longer than this device's limit, so the read never
waits; and #120 keeps rounds at least a second apart whatever the interval when a ceiling is set. The **paths with a shorter
interval** are `--sample-interval` below the device's limit (there is no floor above zero: `sample_interval_of`), the
library default of `RunOptions` (100 ms), the tests (50 ms), and **explore's settle loop** (`ControllerTrialRunner::settle`),
whose interval is `clamp(window / 4, 1 ms, max(1 ms, sample interval))`, a 1 ms floor: a settle window under 4 ms would read
every sensor every millisecond. Settle rounds run in the explorer's own loop, so there the stall delays the search, and the
explorer's own signals (it polls on the stop pipe for the wait only).

The result also said the wrong thing about it: `observers.controller_overhead` is wall time in rounds over the run, labelled
"% of one CPU". On the AWS host it would have read 99 % of one CPU for a loop that used 0.1 ms of CPU a round. (Left for a
later change; see section 8.)

## 5. Decisions, and the options not taken

**Taken: measure each source and say which is slow, and make the test assert what it is for.**
- The rig wraps each source (`TimedSource`) and keeps, per source, the reads, the total and the longest in wall
  nanoseconds (`Rig::costs()`), on the controller's own clock (`platform::Clock`, `running_ns`). The sampler stays free of
  a clock, the contract (`sampler.hpp`) is unchanged, and so are `orchestration.cpp`, `RunReport` and the result's JSON.
  A read whose clock could not be read at either end is not counted; a clock that went backwards counts as zero.
- The console summary prints, under the `telemetry:` line, one line for each source whose longest read took more than half
  the sample interval, with the longest and the mean read and the count: "reading thermal took 0.500 s at most and ...
  against a sample interval of 0.050 s: the controller waited for it every round, so its ticks were as long".
- The death test builds its rig from the memory source alone (`make_rig`'s `SourceFactory`): a real source over the real
  `/proc/meminfo`, which no host makes slow. It no longer asserts a rate. It asserts that every series holds at least one
  point at or before the death's stamp and some after it, that the death came after sampling began and sampling went on
  after it, and that each gauge's summary in the result accounts for every point its series holds, the ones before the
  death included. That is the test's purpose (the telemetry before a worker's death is in the result) stated directly.

**Not taken, with the reason:**
1. *A thread per slow source (a slow lane).* The one bound on the tick: a source found slow is read on a helper thread,
   once per round, and the round appends its latest finished reading (or an `Unavailable` once it is older than a bound).
   Rejected for now: it is concurrency the project prefers not to have (CONTRIBUTING: prefer not to write it), it owes the
   P5 argument and an ordering test, a thread blocked in an uninterruptible read cannot be cancelled (the destructor either
   waits for it, which is what an inline read does today, or leaves it, and then the source and the file system it holds must
   outlive it), and the evidence says the defaults are not affected. It is the right design if a slow source is found at the
   default interval; the pieces are here (`Rig::costs()` says which source and for how long).
2. *Reading a slow source less often* (skipping its series in some rounds). Rejected: the temperature watch takes a series
   that has no point in a round to be one that "can no longer be read" (`TemperatureWatch::observe`), with a note each
   time; skipping would make a healthy sensor flap, and carrying the last reading forward would present an old value as
   a new one.
3. *Dropping a source that proves slow for the rest of the run.* Rejected: the source is the unit, and `thermal` holds
   the CPU's sensors with the drive's; dropping it to save a stall would lose the ceiling's sensor. A slow source reported
   is better than a temperature silently gone.
4. *Raising the test's margins* (ten rounds in 700 ms to three). Rejected: the number is a property of the host's sensors.
5. *Pointing the test at a different 700 ms.* The reap stamp is early by up to a tick (section 3). With rounds at 60 ms
   that is 20 ms and the property holds; I did not touch `orchestration.cpp`. If a later change makes the stamp a fresh
   clock read at the reap, the test needs no change.

**How this meets #120** (`fix/ceiling-review-findings`: `temperature_cadence_ns`, `sampling_interval_ns`,
`TemperatureWatch::starved`). It touches `orchestration.*`, `temperature.*`, `cli.cpp` (the capacity at line 975),
`trial_runner.*` and `explore_command.cpp`. This change touches `telemetry_rig.*`, `run_result.*`, and `cli.cpp` only in
`conclude_run` (line 844): different hunks, no shared line. #120 keeps rounds at most one second apart when a ceiling is
set, so a source that blocks 500 ms leaves every one-second round `sampling_interval_ns` plus 500 ms; the `starved` allowance
is `temperature_blind_after_ns` (10 s), twenty such stalls, so the two do not interact at these numbers. They would at a
stall of ten seconds or more: the loop is then not ticking, `starved` is judged only on a tick, and the run is not
stopped until the read returns. That is the case for the slow lane (option 1), and it is not made worse by this change.

## 6. Traps

- **A slow read that is not CPU.** Wall time in a round, `cost_ns`, is not the observer's CPU. Do not read
  `controller_overhead` as the observer's weight on the load.
- **The first reads are free.** A probe, or a test that reads a rate-limited file once, sees nothing wrong: the first two
  reads after an idle second were 40 and 20 microseconds. Only the third waits. `make_rig` probes, and then the baseline
  round reads, both inside the free reads; the stall begins at the second round.
- **One reader's limit is shared by all.** Another process reading the same file makes LoadForge's reads wait.
- **A passing run on Azure says nothing about AWS.** The ARM64 and clang jobs passed because of the host's chips, not
  the architecture or the compiler.
- **The reap stamp is the tick's start.** Any comparison of it with wall time carries one tick of error.
- **`sudo dmesg`** is readable on the runners; `/sys/hypervisor/type` is not there on either cloud.

## 7. What the Nitro NVMe sensors read (for the plausibility floor)

The research page `docs/research/per-sensor-exclusion-2026-12-17-0419-UTC.md` proposes raising the floor to about -50 C and
reading `tempN_fault`. The first real-machine evidence for it, from `m8id.xlarge` (kernel `7.0.0-1018-aws`; probe jobs of
2026-12-17 04:37 to 04:46 UTC):

    hwmon0 -> .../0000:00:04.0/nvme/nvme0/hwmon0   name nvme   model "Amazon Elastic Block Store"      firmware_rev 2.0
      files: device name power subsystem temp1_alarm temp1_input temp1_label temp1_max temp1_min uevent
      temp1_input  -273150     temp1_label Composite   temp1_max 69850   temp1_min 69850   temp1_alarm 0
    hwmon1 -> .../0000:2d:00.0/nvme/nvme1/hwmon1  name nvme  model "Amazon EC2 NVMe Instance Storage"  firmware_rev 0
      files: device name power subsystem temp1_alarm temp1_input temp1_label uevent      (no tempN_fault)
      temp1_input  -150          temp1_label Composite   temp1_alarm 0

-273150 millidegrees is exactly absolute zero (a composite temperature of 0 K); -150 is 273.00 K, that is -0.15 C.
Neither is a measurement, both pass the source's range (`kMinMilliCelsius` is -273150, inclusive), both are read as
`thermal.sensor` and watched by the ceiling as readable. Neither chip has a `tempN_fault`. Azure hosts: one or two hwmon
chips, `temp1_input` of 100 to 270 microseconds (the second Intel host had two); their values were not printed.

## 8. Left alone, for the next task

- The sensors above and the plausibility floor.
- `controller_overhead` is wall time labelled as CPU.
- The per-file read-latency script (`.github/probe/files_time.py` on the probe branch) for `packaging/validate-machine.sh`:
  it lists the files each source reads (`/proc/stat`, `/proc/meminfo`, cpufreq, hwmon, thermal zones, powercap, EDAC),
  reads each 200 times, and prints min, median and max in microseconds; a file whose first read is over 20 ms is read 8 times.
  `.github/probe/nvme_probe.py` has the gap schedule.
- The reap stamp (`clock_running_ns_`, the tick's start): `orchestration.cpp`, not touched.
- The slow lane, if a slow source is ever found at the default interval.
