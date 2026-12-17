# Safety

**Written:** 2026-10-22 22:09 UTC, against `main` at 97cf70e plus the release stream.  
**Revised:** 2026-10-22 22:40 UTC, for the temperature ceiling (roadmap 34a).

LoadForge is built to drive a machine to sustained full load on every core and a large
part of its memory, for as long as you ask. A machine with a failing fan, dried paste,
a blocked intake or an unstable overclock is the machine this is most likely to hurt,
and finding that out is the point of running it. This document says what the tool does
to protect the machine and the data on it, what it does not do, and what you should do
before and during a run. It states only what the code at this commit does; each claim
about behaviour was checked by running the binary, and the checks are shown.

Read the first section before your first run.

## 1. Heat: the ceiling is yours to set

**LoadForge stops a run because the machine is too hot only if you give it a ceiling.**
There is no default. A configuration names `limits.max_temperature_c` (1 to 150, degrees
Celsius), and `stress --test` and `explore` take `--max-temperature C`. With none, nothing
watches the temperature and a run goes on at full load until its duration, whatever the
sensors say.

- Choose the ceiling from your CPU's datasheet: a few degrees under the sustained junction
  limit, and under what you are willing to see on a machine you want to keep. The tool
  does not know your cooling.
- The ceiling is a software backstop behind the CPU's own throttling and thermal shutdown,
  never a substitute for them. A machine that throttles or powers off before the sampler
  sees the ceiling ends the run without a report, and the crash journal (section 3) is what
  survives.
- Between the reading that crosses the ceiling and the last worker stopping there is time:
  up to one sample interval (1 s, which is also the longest a run with a ceiling samples at:
  a longer `--sample-interval` is shortened to it) before the reading is taken, then the
  stop (section 2). The measured case is in section 2; plan for seconds,
  not milliseconds.
- On a machine with no temperature sensor to read (a virtual machine, a container, a board
  without a thermal driver) a run with a ceiling is **refused**, not run unprotected
  (section 2). Remove the ceiling to run there; nothing inside such a machine can see its
  temperature.

Watch the temperature yourself on the first run on any machine, keep the first run short
(`--duration 2m`), and do not leave a run unattended on a machine whose cooling you have not
seen work.

## 2. What is enforced

### The duration

`run.duration` (or `--duration`) is the time the workers run, counted from the moment
the last of them has started. At the deadline the controller asks every worker to stop,
and a worker answers between two units of work. Stopping then escalates, bounded:

| Step | When | For a verifying worker |
|---|---|---|
| stop request on the worker's control pipe | at the deadline | waits up to 10 s for the worker to finish its unit |
| `SIGTERM` | after the stop grace | waits 1 s |
| `SIGKILL` | after that | cannot be ignored |

A run can therefore end about 11 s after its duration on a machine where a unit takes
very long, and ordinarily ends within a fraction of a second of it (the two-second run
in section 6 ended 0.24 s late). A worker running the null workload (a configured name
that is not a workload of this build) is given 1 s for each step instead of 10 s.

**The longest a stop can take.** From the moment a stop is asked for to the moment the last worker
is gone, counting from the controller's own look at it:

    first grace + kill grace + two ticks (100 ms each by default)

| Asked for by | First grace | Verifying worker | Scheduled run (`mixed`, `cycling`) | Null workload |
|---|---|---|---|---|
| the deadline, or a first signal | the run's own: 10 s, 5 s, 1 s | 11.2 s | 6.2 s | 2.2 s |
| the temperature ceiling | the shorter of that and the **emergency grace, 2 s** | 3.2 s | 3.2 s | 2.2 s |

The ceiling's stop is the only one given the shorter first grace: the machine is at its limit, and
the stop is already the end of the run, so a worker killed in the middle of its unit costs nothing
the stop had not already cost (its fate says so, and 7 outranks it). A deadline or a signal keeps
the run's own grace, because a worker killed in the middle of a unit is a lost unit, and the
second signal is the way out. When the ceiling is crossed while the grace of an earlier request is
still running, what is left of that grace is cut to the emergency one. For the ceiling the
formula has a first term in front of it, the time until the controller sees the reading: a round
(`--sample-interval`, but at most 1 s when a ceiling is set) and a tick.

The 2 s is a judgement. Stops measured in a release build, with four workers on four CPUs and
ten other runnable threads, ended in at most 171 ms (`docs/research/stop-grace-ceiling-and-signals-2026-12-17-0414-UTC.md`
section 2.2), a unit of the slowest workload took about 1.5 s under ThreadSanitizer, and 2 s is
above both and a fifth of 10 s. The measurement that would change it is the stop latency of each
workload on the slowest machine to be validated (the hardware validation script records it): when
the largest last exit there is above 500 ms, the emergency grace should be four times it
(`kDefaultEmergencyStopNs` in `src/controller/safety.hpp`, the one place the number is written).

### The temperature ceiling

`limits.max_temperature_c` is enforced from the telemetry the controller already takes. After
every sampling round it looks at the point each temperature series received: every gauge in
degrees Celsius that the machine exposes, which today means `thermal.package`,
`thermal.core`, `thermal.sensor` and `thermal.zone` (`docs/telemetry-sources.md`). It does not
choose "the" temperature, because nothing can know which sensor is the package on every
board: **any one sensor at or above the ceiling stops the run**, a chipset or VRM sensor as
well as the die. A reading equal to the ceiling counts. The sensors it watches are in the
banner:

```
  limit temperature: enforced (stops the run at 90 C; watching thermal.package 0)
```

(`thermal.core x8` when a family has several.) What happens when one reads at or above the
ceiling, measured on this build with a fake coretemp chip that went from 45 C to 93 C three
seconds into a 60 s run of two `sort` workers:

```
[3.172 s] temperature ceiling: thermal.package 0 (hwmon:coretemp) read 93.0 C, at or above the ceiling of 90 C, 3.172 s into the run: stop requested
[3.420 s] worker 1 (pid 17724): exited with code 0
[3.452 s] worker 0 (pid 17723): exited with code 0
run ended after 3.552 s: 2 of 2 worker(s) completed
  ended by the temperature ceiling: thermal.package 0 (hwmon:coretemp) read 93.0 C, at or above the ceiling of 90 C, 3.172 s into the run
...
run: ended by the temperature ceiling: thermal.package 0 (hwmon:coretemp) read 93.0 C, at or above the ceiling of 90 C, 3.172 s into the run (60.000 s requested)
verdict: clean
...
$ echo $?
7
```

- Every worker is stopped exactly as at the deadline: a stop request, then `SIGTERM` after
  the stop grace, then `SIGKILL` (the table above). A worker answers between two units, so a
  verifying worker can take up to 10 s to answer and the run up to about 11 s to end; the
  ordinary case is a fraction of a second, as above. The ceiling shortens the **first** grace
  to 2 s (the emergency grace: the table above) and keeps the kill grace: a worker that has not
  answered in 2 s is sent `SIGTERM`, and `SIGKILL` 1 s after that. A worker killed in the middle
  of a unit is a worker that did not finish, and the exit code says why (below).
- The run ends with **exit code 7**, which outranks a failed write (4), a worker that did not
  complete (3) and a check not made (6), because the stop is why they happened. Only a fault
  (5) outranks it: a wrong result found before the stop is still the thing to read first.
  The `verdict:` line is the checks' and says nothing of the stop (a stopped run can be
  `clean` and exit 7); the `run:` line above it does, and so does the exit code.
- The console says which sensor, what it read, the ceiling and when (above, twice: when it
  happened and in the summary). The result files say it in `ended_by` (result schema 4: the
  code `temperature_ceiling`, the sensor, the reading, the ceiling and when) and, still, in
  every worker's `termination`. The crash journal, when one is open, has an entry at the stop whose
  phase is `ceiling 90 C reached: thermal.package 0 (hwmon:coretemp)` and whose temperature
  is the reading:

```
$ loadforge journal j
journal j: ended cleanly; 3 entries
  t=0.0s phase "run" workload sort 45.0C workers 2 alive 0 stale
  t=3.2s phase "ceiling 90 C reached: thermal.package 0 (hwmon:coretemp)" workload sort units 8 93.0C workers 2 alive 0 stale
  t=3.6s phase "done" workload sort units 9 93.0C workers 0 alive 0 stale
```

**A ceiling nothing can hold is a refusal.** If no temperature can be read before the first
worker starts (no sensor on the machine, every sensor unreadable, no telemetry), the run is
refused with exit code 1 and no worker is started. The message carries the thermal source's
own reason and remedy:

```
loadforge: temperature: the temperature ceiling is 85 C and no temperature can be read, so it could not be enforced: thermal.package: no hwmon chip with a temperature input and no thermal zone; this machine exposes no temperature sensor to read; in a virtual machine or a container that is the platform's choice and nothing inside it can change that, while on bare metal the platform's hwmon driver (coretemp on Intel, k10temp on AMD) may not be loaded; remove the ceiling to run without one
$ echo $?
1
```

This differs from the memory limit, which runs and says NOT ENFORCED when the budget cannot
be read. The reason is what the failure costs: an unread memory budget leaves the kernel's
OOM killer in charge, which ends one worker and says so; an unread temperature leaves the
machine at full load with nothing to stop it, and a banner line is easy to miss in a
capability report of two dozen lines. There is no option to run on with a ceiling that
cannot be held: removing the ceiling from the configuration (or leaving out
`--max-temperature`) is that option, and it is explicit. A machine already at or above the
ceiling before the first worker starts is refused the same way (exit 1): the run would end
at its first tick.

**How often the ceiling looks.** The ceiling reads the rounds the sampler takes, so a run
with a ceiling takes a round at least every second (`RunOptions::temperature_cadence_ns`):
`--sample-interval 60s` with `--max-temperature 90` samples every second, and the banner says
`sampling every 1s, not the 1m asked for`. The result files' `sample_interval_ns` is the
interval that was kept. Without a ceiling the interval is the one asked for. The controller
also judges the allowance below on its own tick, not only when a round arrives: if no round
has come for longer than the allowance, the ceiling is not being enforced and the run is
stopped as below (`no sampling round was taken`).

**Sensors that go during a run.** A sensor that stops answering is told once on the console
(`temperature: thermal.core 3 (hwmon:coretemp) can no longer be read: ...`, and again when it
answers) and the others are still watched. If **no** sensor has answered for 10 s, or if
sampling itself ends (the timeline refused a round), the ceiling can no longer be enforced
and the run is stopped like a crossing, exit code 7, with the reason:

```
[13.210 s] temperature ceiling: no temperature could be read for 10.3 s (open(/sys/class/hwmon/hwmon0/temp1_input): No such file or directory (errno 2)), so the ceiling of 90 C can no longer be enforced, 13.210 s into the run: stop requested
```

(A run that stops at its crossing is 7; so is one stopped because nothing could hold the
ceiling; the text says which.) Only the rounds taken while the workers run are watched; the
round after the last worker is gone is not.

**No fresh load after a stop.** A wrong result is repeated in processes of their own after the
run (section 4), and those processes are outside the ceiling's watch and the signal handling. A
run the ceiling or a signal ended therefore does **not** run the isolation: each wrong result
stays in the report and the result files, the exit code stays 5, and the console says, for each,
`not isolated: not performed: the run was ended by the temperature ceiling, and a re-run would
start load the ceiling does not watch` (or `the run was stopped by SIGINT, and a re-run would
start load nobody asked for`). Repeat the run once the machine is cool.
The re-runs after a run that ended in the ordinary way are **not under the ceiling's watch**:
each is one unit of one workload in one process at a time, limited to 60 s, three rungs for each
wrong result and 16 results for each worker at most. Nothing reads a temperature between them.
What protects them is one check before the first: when the run's last temperature reading was at
or above the ceiling, no re-run starts, and each wrong result says `not isolated: not performed:
the last temperature reading of the run, <sensor> read <x> C, at or above the ceiling of <n> C,
leaves no room for load the ceiling does not watch`. A machine that is just below the ceiling at
the end of a run is not protected during the isolation, which is short in the ordinary case (a
unit is milliseconds); a signal ends it (below), and `docs/journal/43-stop-during-isolation.md`
has the options for watching the re-runs and why this change takes the check and not the watch.

`explore` honours `--max-temperature` in every trial. With no sensor it is refused before the
first trial (exit 1). A trial in which a sensor reaches the ceiling is stopped as above and
**fails the search** (exit 3, naming the sensor): a load cut short is not the load the
candidate was asked to carry, so it has no score, and the machine is hot, so the search does
not go on to the next candidate. If that trial (or one a signal ended) had already found a
wrong result, the finding is the outcome: the command says so and exits **5**, not 3 or 130/143.

### Hangs

Each worker beats on a shared-memory slot every 100 ms and the controller reads it. A
worker whose beat is older than the staleness allowance (10 s for a verifying worker,
2 s for the null workload) is called hung, sent `SIGTERM`, and escalated to `SIGKILL` the
same way. Its fate is `timed out`; the run is not clean. A worker that has been told to
switch workload or to rebind is given 60 s more, counted from the write of the command until
the worker answers it, because it cannot beat while it frees and makes its working set; past
those 60 s the usual allowance judges it again, so a replacement that never ends is still
stopped.

### The controller dying

A worker asks the kernel to deliver a signal to it if its parent dies
(`PR_SET_PDEATHSIG`; the signal is `SIGKILL`), and checks after that call that its parent is still the process
that started it, because the parent may have died in between. A worker that finds its
control pipe closed, or its record pipe without a reader, leaves with its own exit code
for a lost controller. Measured: a controller sent `SIGKILL` seven seconds into
a run left no worker behind.

```
$ loadforge stress --test sort --duration 60s --journal j --output json --output-dir out &
$ kill -KILL $!        # after 7 s
$ pgrep -x loadforge | wc -l
0
```

### Ctrl-C and `SIGTERM`

`SIGINT` and `SIGTERM` stop the run as the deadline does. From the moment the workers are
about to start until the run has ended, the controller catches both: the signal's handler
does nothing but write its number to a pipe, and the controller reads it at its next
tick (at once: the tick's wait is on that pipe). The first signal stops every worker
exactly as at the deadline (the stop request, `SIGTERM` after the stop grace, `SIGKILL`
after that: the table in "The duration"), and the run is then reported, its result files
written and its journal ended, as for any run that returned. A verifying worker answers a
stop between two units, so a stop by signal can take as long as one at the deadline: ordinarily a
fraction of a second, up to about 11 s when a unit is very long.

A **second signal while the workers are stopping** kills them at once, with `SIGKILL`, and
the run still reports what it has: the user insisted, and the grace is not waited for.
The workers that were killed are `stopped by the controller` in the report.

The workers are session leaders, so the terminal's Ctrl-C (a `SIGINT` to the foreground process group)
reaches the controller and not the workers; a worker is stopped only by what the
controller does to it. Measured, with the real binary:

```
$ loadforge stress --test sort --duration 60s --journal j --output json --output-dir out &
$ kill -INT $!         # after 4 s
[3.966 s] SIGINT received: stop requested
[4.002 s] worker 0 (pid 6719): exited with code 0
[4.050 s] worker 1 (pid 6720): exited with code 0
run ended after 4.050 s: 2 of 2 worker(s) completed
  stopped by SIGINT
run: ended by SIGINT, 3.966 s into the run (60.000 s requested)
verdict: clean
result written: out/run.json
$ loadforge journal j
journal j: ended cleanly; 3 entries
  t=4.0s phase "stopped by SIGINT" ...
```

The exit code is **130** for `SIGINT` and **143** for `SIGTERM`, what the shell reports for a
process that died of that signal (128 plus the number), so that a script that tests for an
interrupt still sees one. When several things apply the first of 5, 7, 4, 130 or 143, 3, 6 is the
code: a fault found before the stop (5) and the temperature ceiling (7) outrank it, and so does a
result file that could not be written (4), which the signal does not tell; it outranks a worker
that did not complete (3) and a check not made (6), which the stop causes. As for the ceiling, the
`verdict:` line is the checks' alone (a stopped run can be `clean`), and the `run:` line above it,
the exit code, `ended_by` in the result files and every worker's `termination` say the run was cut
short. The `run:` line gives the reason and not a code, because the code is settled after it is
printed (a finding, the ceiling or a result that cannot be written outranks the signal's);
`echo $?` has the code.

A signal is looked for after every wait of the controller, so one that arrives while the workers
are still being supervised is the run's even if it interrupted that wait in the tick the last
worker left in. A signal that arrives in the tick in which the ceiling is crossed is stopped as
both: the round that closes the load is held against the ceiling at once, and the exit code is 7.
`explore` stops the trial under way the same way, starts no other, and reports what it measured
before it, with no worst case; a trial that fails of something else while a signal is pending is
that failure (exit 3) and the search says the signal was pending too; its exit code is the same 130 or 143 (below a finding, 5, and above
a trial that did not finish, 6).

A signal that comes after the run, while the wrong results are being repeated in processes of their own, is caught
too: the re-run under way is killed, no other is started, each wrong result still waiting says `not isolated: not
performed: the re-runs were interrupted by SIGINT`, the result is written and the process exits 130 or 143 (5 when a
wrong result was found: the finding outranks the signal). The `run:` line of the console and `ended_by.words` of the
result say it after the run's own end (`; then the re-runs were interrupted by SIGINT`). The first such signal
gives the signals back their default action, so a second ends the controller at once; the re-runs die with it
(each is started with the parent-death signal the workers use). A signal in the last moment of the run, after the
controller's last look, is taken up the same way and is no longer lost.

What is not caught: a signal before the workers are about to start (while the machine is being
read and the telemetry probed) and one while the result is written has the default action and ends the controller
at once, with status 130 or 143, as it always did (the writing takes milliseconds and the file is renamed into
place, never half written). `SIGKILL` cannot be caught and still leaves a journal that reads as ended
abnormally; the workers go with it (above).

### Memory

`limits.memory` and each workload's `memory` are checked **once, before any worker
starts**, for the largest total any step of a schedule can hold (for `mixed` and `cycling`
the footprints change during the run, and the refusal names the step that is too large). The budget is what the kernel says this process may use: `MemAvailable`, and
the memory limit that binds its cgroup (the lowest over the cgroup and its ancestors on
v2, `hierarchical_memory_limit` on v1). A configuration whose workloads add up to more
than the budget, or than `limits.memory`, is refused with exit code 1 and no worker is
started. If the budget cannot be read the run goes ahead and says
`limit memory: NOT ENFORCED (no memory budget could be read: ...)` with the reason.

The check is against a snapshot; it is not a watch. If something else on the machine
takes the memory during the run, the kernel's OOM killer decides, not LoadForge. When it
kills a worker, the controller reads the kernel's own OOM-kill count and reports
`killed by the OOM killer` (fate `oom killed`), not a hardware fault, and the
run is not clean. Where there is no readable count the death is reported as a kill of
ambiguous origin.

Each worker's working set is 32 MiB by default for a single workload (`--footprint`); in
`mixed` a dataset may be half of it. The default footprint and `--workers` are not
checked against memory: the check runs against what the configuration or `--footprint`
states, so `--workers 8` is your own limit. The runner locks the working set
in memory when the process is allowed to (`--lock try`, the default). A run that cannot
lock runs unlocked and says so on the worker's `working set` line; `--lock require`
refuses instead.

### What a run writes

Only what you ask for: `run.json` / `run.csv` (`--output`, into `--output-dir`; written
as `run.json.partial`, fsynced, renamed, and the directory fsynced, after a test file `.loadforge-write-test` has been
created and removed in that directory), and the crash journal (`--journal FILE`).
Everything else is read: `/proc`, `/sys`, and `perf_event_open` for counters. The tool does not write to sysfs, does not touch model
specific registers, does not load modules and does not change governors, fan curves or
power limits. The one register it writes is the calling thread's own floating-point
control register, which it sets and asserts so that results are reproducible.
A search of `src/` for files opened for writing finds exactly those two writers.

If the result directory is not there the run is refused before it starts (exit 1,
`cannot write the result: "/nonexistent/x" is not a directory`). A result that cannot
be written after the run is exit 4.

## 3. The crash journal

`--journal FILE` writes a small record every few seconds, each synced to disk. If the
machine loses power, or the controller is killed, the journal says how far the run got.
At the next start with the same file, the tool reports how the previous run ended and
keeps it as `FILE.1`, `FILE.2` and so on. A file at that path that is not a journal is
refused (exit 1) and left where it is, not renamed; so is a journal that another run holds
open (a run takes an exclusive lock on the file). The end mark ("ended cleanly") is written
when the run returned a report and means only that; a run the controller failed (a refused
start, an error in the loop) leaves no end mark and its journal replays as ended abnormally. Measured, after a `SIGKILL` seven seconds in:

```
$ loadforge journal j
journal j: ended abnormally between records; 2 entries
  t=0.0s phase "run" workload sort workers 4 alive 0 stale
  t=5.0s phase "run" workload sort units 12 workers 4 alive 0 stale
$ loadforge stress --test sort --duration 1s --journal j
previous journal j: ended abnormally between records; 2 entries; the last: t=5.0s phase "run" workload sort units 12 workers 4 alive 0 stale; kept as j.1
```

Use `--journal` on the first run of every unattended or long job: for a run that ends in
a power-off, it is the only evidence.

## 4. A wrong result is a finding, not a crash

A worker that dies by `SIGSEGV`, `SIGBUS` and the other fault signals is reported as a
fault of the process; the signal does not say why. A worker that computes a wrong answer
keeps running, and the answer is reported: the unit, the workload, the input, the
expected and observed bytes, and the core. LoadForge then repeats that unit on the same
core, on another core, and on one thread, and says what the three results are consistent
with. It never says "the CPU is bad": the report is evidence, and a hardware verdict is
yours to make. Exit code 5 means a fault was found. See `docs/verification.md` §7.

Corrected memory errors (EDAC) reported by the hardware during a run also make the
run's verdict `corrected errors` and the exit code 5: a run that had them is not clean.
A hardware error counter that was blind for part of the run makes the verdict
`incomplete` (exit 6).

## 5. Before you run

1. Look at the machine: fans turning, vents clear, the case closed, laptop on a hard
   surface and not on a bed.
2. Know your limit: the sustained package temperature your CPU's datasheet gives, and set
   a ceiling a few degrees under it (`limits.max_temperature_c`, or `--max-temperature`).
   The capability report at the top of every run says whether the machine exposes a
   sensor to hold it (`thermal: N of M present`); if it says 0, a run with a ceiling is
   refused (section 2) and a run without one is on your watch alone.
3. Close what you need to keep. A power-off loses unsaved work.
4. On a laptop, plug it in. The fingerprint records `power_source` and `battery_state`
   when the kernel offers them, because a run on battery is a different experiment.
5. Start short, with a ceiling:
   `loadforge stress --test dense_linear --duration 2m --max-temperature 85 --journal run.journal`.
6. On shared machines, remember that one worker is started per CPU you may use (at most
   64), pinned to its own CPU: the machine will be unusable for other work while it runs.
   `--workers N` starts fewer.
7. Do not run it on a machine you cannot afford to lose to a failing component. Finding
   such a component is a success of the tool, and a harder one for the machine.

## 6. What a clean end looks like

```
$ loadforge stress --test sort --duration 2s
...
[2.017 s] deadline reached: stop requested
[2.032 s] worker 2 (pid 7454): exited with code 0
...
run ended after 2.238 s: 4 of 4 worker(s) completed
...
run: ended by the deadline (2.000 s requested)
verdict: clean
$ echo $?
0
```

The `run:` line says why the run ended and whether it lasted as long as it was asked to (`the
deadline`, a signal, the temperature ceiling, or every worker having left); the verdict says what
was checked, and the two are separate statements: a run stopped at 3 s of 60 whose every unit was
checked is `clean`, and its `run:` line says it was not a run of 60 s. The same two are
`ended_by` and `verdict` in the result files.

The verdict is one of `clean`, `corrected errors`, `incomplete`, `findings`. A run with a
verified workload exits 0 only when the verdict is `clean`; a run of unverified (`null`)
workloads can end `incomplete` and still exit 0. The exit codes are in the README and in `loadforge --help`.

## 7. What is not covered

- No default ceiling: a run with none is not stopped for heat (section 1).
- No thermal, power or fan control; no limit on package power. The ceiling stops a run; it
  does not throttle one.
- No watch of memory after the start (section 2).
- SSDs, discrete GPUs and PCIe bandwidth are out of scope; the tool minimises writes to
  persistent storage, and writes only the files named in section 2.
- A virtual machine or container shows only what its host lets it see: sensors,
  counters and error counters are usually absent there, and the report says which.
  A run on such a machine proves the software, not the hardware under it.
