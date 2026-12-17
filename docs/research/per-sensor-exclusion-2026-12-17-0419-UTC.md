# Research: a per-sensor exclusion for the temperature ceiling

**Written:** 2026-12-17 04:19 UTC
**Tree:** `origin/main` at `b2c0fb7`.
**Question owner:** `docs/journal/34a-temperature-ceiling.md` D2, ROADMAP "Standing items".
**Status:** research. Nothing in `src/` or `tests/` was changed. `docs/research/` is the place for such pages (CONTRIBUTING and ADR 0001 name none).

## 1. The question as it stands in the tree

The ceiling (`limits.max_temperature_c`, `--max-temperature`) watches **every** gauge series in degrees Celsius
(`TemperatureWatch`, `src/controller/temperature.cpp:99-115`: unit `kCelsius` and kind `kGauge`), and **any one**
at or above the ceiling stops the run. 34a D2 chose that over "package only" because a machine without coretemp or
k10temp has no `thermal.package`, and said: if a real machine has a sensor that misreports, "the answer is a
per-sensor exclusion in the configuration, which is a schema change and not made here". The question:
build the exclusion now, or wait for hardware evidence, and what the validation must record so that evidence exists.

A sensor can misreport in two directions:

| Direction | What the ceiling does | What the user sees |
|---|---|---|
| reads **high** (a sentinel, a relative value, a chipset or VRM sensor that runs hot by design) | refuses to start if already at or above the ceiling before the first worker (`safety.cpp:133`: "the machine is already at its ceiling ... <sensor> read N C"); otherwise stops the run at its first tick | a clear refusal or stop naming the sensor and provider. The user is told which sensor |
| reads **low** (a fixed -128 °C for "not connected", a constant, a frozen value) | passes the range check (`thermal.cpp:22-27`: floor -273.15 °C, ceiling 1000 °C; the source's own comment records that a fixed `-128000` "passes them") and counts as a **readable** sensor; it never reaches the ceiling | **nothing.** If it is the only sensor, the machine is believed watched and is not |

An exclusion list answers the first row. It does nothing for the second. That asymmetry is the finding of this page.

## 2. Evidence

### 2.1 What the kernel's documents say (read for this audit)

Read through a page-fetching tool that summarises a page; the statements below are what that reading returned.

| Source | Statement | Bears on |
|---|---|---|
| `docs.kernel.org/hwmon/sysfs-interface.html` | `tempN_fault`: "Input fault condition ... notify open diodes, unconnected fans etc. where the hardware supports it"; "the measurement for that channel should not be trusted". No defined value for "not connected". `tempN_max`, `tempN_crit`, `tempN_emergency` are limits. ENODATA is documented for power and energy files only | the source does not read `tempN_fault`, `_max`, `_crit`; no sentinel is standardised, so the range check cannot be principled |
| `hwmon/coretemp.html` | the package sensor is `temp1` on Sandy Bridge and later, one entry per core; the register holds a delta from TjMax; TjMax comes from an MSR, or from tables and heuristics on older models, overridable by the `tjmax` module parameter; `tempX_max` is Tcontrol and `tempX_crit` the maximum junction temperature; 1 °C resolution; "reading fails with -ENODATA while the CPU reports the temperature as invalid" | a wrong TjMax shifts every core's reading by a constant; an invalid reading fails the read, which the source treats as unreadable (blind allowance, 10 s) |
| `hwmon/k10temp.html` | **Tctl** is "a non-physical, relative temperature used for fan control" and is always `temp1_input`; **Tdie** is the real measured value and is exported as `temp2_input` only on CPUs that support it; erratum 319 on Socket F and AM2+ gives inconsistent values and the driver refuses to load without `force=1` | on parts where Tctl carries an offset above Tdie, Tctl can be over the ceiling while the die is not. Whether the project's source labels Tctl as the package is **not determined** from this reading; the source identifies by label (`Tdie`), so which series carries Tctl needs a read of `hwmon.cpp` |
| `hwmon/drivetemp.html` | drive temperatures appear as `temp1_input` in millidegrees; reading may reset the drive's spin-down timer on some drives (WD120EFAX named); limit files only if the drive reports them | a disk is a hwmon chip: the ceiling would count it, and reading it has a side effect on some models |
| `driver-api/thermal/sysfs-api.html` | a thermal zone's `temp` is in millidegrees (the example is 37000); zone types such as `acpitz` are named; at the **critical trip** the framework triggers a hardware-protection shutdown, orderly first and forced after a delay | zone sensors have trips of their own; the ceiling is a backstop behind them (PLAN F9) |
| `hwmon/nvme.html`, `hwmon-kernel-api.html` units | the nvme page returned 404 (not checked); the kernel API page does not define units or fault | |

General knowledge, **not checked in a source**: ACPI thermal zones (`acpitz`) on some firmware report a constant such as 27.8 °C or 100 °C;
some embedded-controller sensors report 0 or 255 for an absent channel.

### 2.2 What the code does today with each case

| Case | Reading path | Outcome |
|---|---|---|
| `temp_input` unreadable (`-ENODATA`, I/O error) | the sampler records an unavailable sample; `TemperatureWatch` counts the sensor unreadable; with every sensor unreadable for more than the 10 s blind allowance, the run is stopped as `kUnwatched` | safe side |
| a sensor at a high constant | refused at start naming the sensor (`safety.cpp:133`) | visible, not silent |
| a sensor at a low constant, others fine | ignored in effect; the other sensors watch | fine |
| a sensor at a low constant, the only sensor | watched in name only | **unsafe**: the one failure the page is about |
| a sensor that is hot by design (VRM, chipset) | the ceiling stops the run at that sensor's reading | the user chose the ceiling; the message names the sensor; today the only remedy is a higher ceiling or no ceiling |

The ceiling is therefore safe against reading too high (it stops, it names the sensor) and unprotected against a
sole sensor reading too low. Not determined: how many real machines have the second, because the project has
no hardware dump of a machine with a `temp` file; this VM has no `/sys/class/hwmon` and an empty
`/sys/class/thermal`, and captures of real machines were planned and never made (ROADMAP item 42, `tools/capture-sysfs.sh`).

### 2.3 What the project's documents committed to

- 34a D2: the price is stated in `docs/safety.md` §2 ("any one sensor at or above the ceiling stops the run, a chipset or VRM sensor as much as the die"), and "the owner's hardware validation will say whether any real machine has such a sensor".
- PLAN F3: "every metric is nullable, and absence is reported". An exclusion that hid a sensor from the report would break it; an exclusion must keep the series sampled and reported, and only remove it from the ceiling.
- 34a D3: a ceiling that cannot be read is refused by default; excluding a sensor must not leave a ceiling with nothing watched (the refusal applies to what is left).

### 2.4 Comparable tools

stress-ng has `--thermalstat` and `--tz`, which report temperatures, and no option that stops a run at a temperature (manual). stressapptest, memtest86+ and
mprime/Prime95 document no ceiling (stop-grace page §2.5). Nothing was found to compare an exclusion against.
Others: not checked.

## 3. Options

| # | Option | Cost | Breaks | Reversible | Forecloses |
|---|---|---|---|---|---|
| A | Do nothing; wait for hardware evidence | none | a user on an affected machine has only "raise the ceiling or drop it" | yes | nothing |
| B | Record the evidence first: the validation captures every sensor's label, provider, reading, and `temp*_max`, `_crit`, `_fault` files; the run result lists each watched sensor with its first and last reading and which one stopped it | a capture script; a result member (can ride on `ended_by`'s version) | nothing | yes | nothing |
| C | An exclusion: `limits.ignore_sensors = ["thermal.zone 2 (thermal:acpitz)"]` and `--ignore-sensor NAME` (repeatable); the series stay sampled and reported, marked "not watched" | schema change (a version bump), parser, `TemperatureWatch` filter, banner line, tests | a user excluding the die sensor by mistake runs unwatched: the refusal in D3 must apply to what is left | additive; removable at the next version | nothing; a name syntax becomes public (use the series name the banner prints) |
| D | A plausibility floor: a sensor reading below some value (for example -50 °C) is treated as unreadable, so a sole "not connected" sensor ends in the existing `kUnwatched` path | one constant in `thermal.cpp`; tests | a real cold start in a freezer chamber (below -50 °C) is refused | yes | the number is a choice; it closes the **unsafe** row where C does not |
| E | Read `tempN_fault` and treat a set fault as unreadable | an extra file read per sensor; `hwmon.cpp` | none | yes | closes the row only for chips that implement the file |
| F | Restrict the ceiling to package or die sensors by default | breaks 34a D2's reason (no package on ARM64 boards) | machines without a package sensor | yes | exactly what D2 chose against |

## 4. Conclusion

**Strong: the exclusion can wait; the evidence must not.** Reading too high is visible and named, the unsafe case is reading too low, and an
exclusion does not help there. The project has no capture of a real machine's sensors, so any exclusion
syntax would be designed without one. **Strong: do B now**, in item 44's scripts and in the result (so the
evidence exists after any run, and not only after a dedicated capture). **Moderate: E and D are
worth doing before 1.0 because they close the unsafe row, and they are small and reversible**; D's
value of -50 °C is a judgement, bounded below by -128 (the one sentinel the source comment records) and above by
the lowest plausible machine temperature; a number in the owner's gift, with 0 °C a defensible alternative for a machine that is not in a
cold chamber. **Moderate: C after the evidence**, in the same schema bump as `ended_by` if that is
taken (so one bump covers both).

**What stays with the owner:** the list of sensors on their real machines (their hardware). The experiment that
settles it: on each machine run `find /sys/class/hwmon /sys/class/thermal -name 'temp*' -o -name 'type' -o -name name`
with the values (`grep -r . ` on those files), then `loadforge stress --test sort --duration 5s --max-temperature 200`, and
the same with `--max-temperature 1`: the first must run and list the sensors, the second must be refused at start naming a sensor.
A sensor that is not the die and is over the ceiling in the second, or that reads constant in the first, is the evidence for C.

## 5. Implementation brief (the part that can be done now: B, E, D)

1. **Record.** `RunReport` (`src/controller/report.hpp`) or the capabilities member of the result already lists the series; add to the
   banner (`describe_sensors`, `temperature.cpp:~123`) and to the result a per-sensor line: name, provider, first reading, last reading, maximum, number of
   unreadable samples. If `ended_by` is taken (schema 4), carry the table as `ended_by.sensors` only when the ceiling was set; otherwise as a
   `signature` metric summary which already holds min/max per series (check `statistics::MetricSummary` for a Celsius gauge: no new member
   is needed if the summary is printed per series).
2. **E.** `src/telemetry/sources/thermal/hwmon.cpp`: read `tempN_fault` when present; value 1 makes the sample unavailable with detail "the chip reports a fault on this input". Test with a fake filesystem
   (`tests/unit/telemetry/sources/thermal`).
3. **D.** `src/telemetry/sources/thermal/thermal.cpp:25`: raise `kMinMilliCelsius` from -273'150 to a named, documented floor (default -50'000) and reword the comment: the former
   range check's note that -128000 passes is then false. The source's tests that exercise the floor change with it. `docs/telemetry-sources.md` and `docs/safety.md` §2 state the floor.
4. **C**, later, with the evidence: `limits.ignore_sensors` (list of series names as the banner prints them) and `--ignore-sensor`; `TemperatureWatch`'s
   constructor skips them; the capabilities report marks them "not watched"; the refusal for "nothing left to watch" applies to what remains; one test per
   path (excluded sensor hot: no stop; every sensor excluded: refused); version bump with `ended_by`.
5. **Validation (item 44).** Per machine: the `find/grep` of §4, `cat /sys/devices/system/cpu/cpu0/cache/index*/coherency_line_size`, `loadforge --version`,
   the two ceiling runs of §4, and a note of the chip names (`cat /sys/class/hwmon/hwmon*/name`). Save under a dated directory with the machine's name.
6. Documents: `docs/safety.md` §2 (the two directions and what the ceiling does with each), `docs/telemetry-sources.md`, a `docs/journal/` fragment, ROADMAP items 42 and 43.
