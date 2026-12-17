# Journal fragment 44 -- temperatures no machine has

**Written:** 2026-12-17 (UTC)
**Change:** `src/telemetry/sources/thermal/` (the floor, `tempN_fault`), its tests and fixture
(`tests/fixtures/sysfs/thermal/nvme-instance-store`), `docs/telemetry-sources.md`, `docs/safety.md`, and the sensor step of
`packaging/validate-machine.sh` (each sensor file's read time) with its tests.
**Follows:** `docs/journal/38-telemetry-round-cost.md` section 7 (the evidence) and
`docs/research/per-sensor-exclusion-2026-12-17-0419-UTC.md` (options D and E).

## 1. The problem, from a real machine

A cloud instance with an NVMe instance-store device had two hwmon chips, both `nvme` (`tests/fixtures/sysfs/thermal/nvme-instance-store`):
the boot volume's `temp1_input` read `-273150` and the instance-store device's read `-150`, neither with a `tempN_fault`.
The thermal source accepted both (its floor was `-273150`, inclusive) as `thermal.sensor`, and the ceiling counted each as a
sensor that can be read. A machine whose only sensor is like the first is believed watched and is not.

## 2. What a driver may report (what was read)

Read for this fragment, from `docs.kernel.org/hwmon/sysfs-interface.html`: `tempN_input` is "Temperature input value" (the
units were not found by my search of the page text and are taken from the source's own tests, millidegrees);
`tempN_fault` is "Input fault condition ... used to notify open diodes, unconnected fans etc. where the hardware
supports it. When this boolean has value 1, the measurement for that channel should not be trusted"; the page defines no value
for "no data" and no sentinel for a temperature (its only `-ENODATA` is for power and energy files that are disabled);
`tempN_min/_max/_crit/_lcrit/_lowest/_highest/_rated_min/_rated_max` exist as limits and history. The pages for coretemp
(8193 bytes), k10temp (6376) and drivetemp (4163) were fetched and not read by me; the research page's reading of them
(section 2.1 there) is what I rely on and have not checked: coretemp reports "-ENODATA while the CPU reports the temperature as
invalid" and k10temp's Tctl is a "non-physical, relative temperature". The nvme page (`hwmon/nvme.html`) returned 404:
not read. The acpitz and thermal-zone pages: not read.

From the probe (a measurement, not a document): the nvme driver's composite temperature on that machine read exactly 0 K
(`-273150` mC) for the boot volume and 273 K (`-150`) for the instance store; the first has `temp1_min`/`temp1_max` of 69850
(about 69.85 C: limits in the same units), and the instance store has no limit files and no fault file. The source's own
comment records `-128000` as the fixed reading of a chip whose input is not connected, from the earlier fragments.
Legitimate low readings: a machine in a cold store (-40 C is a place machines are run), and parts rated to -40 C (commercial
industrial) and -55 C (military); a qualification chamber can go below that. Nothing legitimate is below -100 C.

## 3. Options

| # | Option | In a cold room | Machine whose only sensor is the bad one |
|---|---|---|---|
| 1 | Floor at a stated value, a reading below it refused as malformed (the source's existing way to refuse) | a reading above the floor is read, so a floor at -100 C reads any real one | the only series is unavailable; `has_temperature` is false; a run with a ceiling is refused at start with the source's reason ("value -273150 is outside the -100000 to 1000000 a sensor of this kind reports"): as when no sensor exists |
| 1a | The research page's -50 C | a chamber test at -55 or -60 C is refused: capability removed | same |
| 2 | Exactly the driver's sentinel (-273150, -128000) | all real readings read | same for those two values; a driver with another sentinel (0, 255 C, 4294967) is not caught: the 1000 C ceiling catches the high ones | 
| 3 | Keep the series on the timeline but not as a watch for the ceiling (a flag per series) | same | the ceiling is refused as no sensor is watchable; needs a series flag in `Metric` (a contract change) or a filter in `TemperatureWatch` and so in the files #132 and #120 edit; a schema change if the flag is reported |
| 4 | Read `tempN_fault`; 1 makes the input unreadable | same | same; closes it only for drivers that have the file; this machine's drives have none |
| 5 | Refuse by identity (a chip named `nvme` is not a CPU temperature) | same | removes the drive's temperature, which is a real measurement on a real machine, from the telemetry and the ceiling: capability removed, and a guess about identity the project's PLAN F3 refuses to make |

**Taken: 1 at -100 C, together with 4.** Option 1 and 4 are additive, reversible (one constant, one optional file), live in the thermal
source and nowhere in the controller, and remove nothing a machine can really read. Option 2 alone is the minimum, and
is a subset of option 1 for the two sentinels known; option 1 also covers the sentinel nobody has met that sits below
-100 C. -100 C instead of the research page's -50 C because a qualification chamber really is below -50 C (the point of the
number is to refuse what no machine has, not to guess what a user will run). The research page called its number "a judgement,
bounded below by -128" and said "0 C is a defensible alternative"; this fragment gives the bound from both sides: above the two
known sentinels, below any temperature a machine runs at. Option 3 is not taken: it is the right thing to want, a sensor that
reads a plausible false constant, but it needs the evidence the research page asks for (the per-sensor exclusion).

**What is still not caught.** The instance-store device's `-150` (273 K, -0.15 C) is inside the range and cannot be told from a cold
drive by its value; it stays a `thermal.sensor`, and the ceiling treats it as a sensor that can be read. A machine whose only
sensor is such a constant is watched in name only. Nothing in the data distinguishes it (no limit files, no fault file; its
neighbour's 0 K is the "none"; why this one reads 273 K was not established). It is the case option 3 or an
exclusion would be for, with the owner's hardware evidence. `docs/safety.md` says so.

## 4. What changed

- `thermal.cpp`: `kMinMilliCelsius` is -100000 (was -273150) with the reasons above in the comment. Every temperature the source reads
  (hwmon and zones) is held to it; a reading below it is `kMalformed` with the value in the detail, as before.
- `channel.*`: `GaugeSpec::fault_path` (empty: not looked for). A channel with one reads it after the value; `1` makes the
  reading `kUnreadable` naming the file; a missing, unreadable or non-numeric fault file, or `0`, changes nothing. The thermal
  source gives hwmon inputs their `_fault` file (a zone has none). One more open of a file that mostly does not exist, per
  sensor per round (not measured).
- Tests: the floor at its two sides (-100000 read, -100001 refused, -128000, -273150, the 1000 C ceiling as before),
  a bad reading after a good one is unavailable for that round only, the fixture of the real machine (the 0 K input refused,
  the 273 K input read), the fault file (1, 0, unparsable, absent, appearing later), and a zone not asked for one.
- `docs/telemetry-sources.md` and `docs/safety.md` say what is and is not a temperature.
- `validate-machine.sh`: the sensors step first writes `sensors/latency.csv` (every hwmon temperature and fan input, thermal-zone
  temperature, cpufreq, powercap and EDAC count file, read eight times in a row; min, median and max in microseconds; a file
  slower than two seconds is not read again; the whole step stops measuring after `VALIDATE_LATENCY_BUDGET_S`, 60 seconds, and
  `sensor_files_not_measured` in `results.env` says how many files it did not get to) and puts `sensor_slowest_read_ms` and `sensor_files_slower_than_50_ms` in
  `results.env`. `--sensor-latency FILE` runs only that, for the tests (`tests/tools/test_validation.sh`). Back to back, because the
  500 ms limit of journal 38 only shows in reads that follow one another.

## 5. How this meets the other changes

#132 edits `temperature.*` and the ceiling's stop paths; this change does not touch `src/controller/` at all. A sensor refused by the
floor is unavailable at probe, so it never becomes a series the watch holds; on a machine with only such sensors
`has_temperature` is false and the existing refusal text applies (`unread_temperature` lists the detail of each refused sensor,
which now names the value).

## 6. Not done

- `controller_overhead`: wording done (section 7); the CPU-time figure waits for the schema order.
- The per-sensor exclusion and its evidence.
- Whether the plausible constant (273 K) can be recognised: needs more machines.

## 7. The overhead figure (wording only)

`observers.controller_overhead` is `controller.sampling.cost_ns / elapsed_ns` (`run_result.cpp`, `assemble_result`): wall time. It is
printed by `summary_text` as "(X % of one CPU)", documented in `result.hpp` as "Share of one CPU" and listed in
`docs/result-schema.md` and `docs/telemetry-sources.md`. The code comment said "an upper bound"; the printed label and the header did not. On
the AWS host of journal 38 it would read 99 % with 0.12 to 0.24 ms of thread CPU time per round. Taken: the label says what it is
("% of the run, wall time: no more than its CPU share"), the header comment and the schema document say it is a bound above the CPU
share, and the key and its meaning do not change (the schema version does not move). Not taken: a second figure, the rounds' CPU time
(`CLOCK_THREAD_CPUTIME_ID` around each round in the rig, beside the wall time already kept per source). It is a new member of
`observers`, so it waits for the order of the schema changes (another change in review moves the schema to version 4); the rig's
`SourceCost` can carry it without any other change.

**Decision: the second figure is left out of this change.** The schema moves to version 4 in another change; a new member of
`observers` rides a later version, when there is hardware evidence that the wall figure misleads in practice. The evidence so far is one
host type: 0.12 to 0.24 ms of thread CPU time against 480 to 500 ms of wall per round on the cloud instance of journal 38; the relabel
says what the figure is in the meantime.
