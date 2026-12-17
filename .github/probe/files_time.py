# Throwaway probe: how long each file a telemetry source reads takes to read.
import glob
import os
import statistics
import time

PATTERNS = [
    "/proc/stat", "/proc/meminfo", "/proc/vmstat", "/proc/loadavg",
    "/sys/devices/system/cpu/online",
    "/sys/devices/system/cpu/cpu*/cpufreq/scaling_cur_freq",
    "/sys/devices/system/cpu/cpu*/cpufreq/cpuinfo_cur_freq",
    "/sys/class/hwmon/hwmon*/name",
    "/sys/class/hwmon/hwmon*/temp*_input",
    "/sys/class/hwmon/hwmon*/fan*_input",
    "/sys/class/thermal/thermal_zone*/type",
    "/sys/class/thermal/thermal_zone*/temp",
    "/sys/class/powercap/*/name",
    "/sys/class/powercap/*/energy_uj",
    "/sys/class/powercap/*/max_energy_range_uj",
    "/sys/bus/event_source/devices/power/type",
    "/sys/bus/event_source/devices/power/cpumask",
    "/sys/bus/event_source/devices/power/events/energy-pkg",
    "/sys/bus/event_source/devices/power/events/energy-pkg.scale",
    "/sys/devices/system/edac/mc/mc*/ce_count",
    "/sys/devices/system/edac/mc/mc*/ue_count",
    "/sys/kernel/perf_event_paranoid",
]


def read_once(path):
    start = time.perf_counter_ns()
    try:
        fd = os.open(path, os.O_RDONLY)
        try:
            data = os.read(fd, 4096)
        finally:
            os.close(fd)
        status = "ok"
        size = len(data)
    except OSError as error:
        status = "errno=%d" % error.errno
        size = 0
    return time.perf_counter_ns() - start, status, size


print("files_time: path, status, bytes, reps, min/median/max in microseconds")
for pattern in PATTERNS:
    paths = sorted(glob.glob(pattern))
    if not paths:
        print("%-70s (no such file on this host)" % pattern)
        continue
    for path in paths:
        first, status, size = read_once(path)
        reps = 200 if first < 20_000_000 else 8
        samples = [first]
        for _ in range(reps - 1):
            samples.append(read_once(path)[0])
        print("%-70s %-9s %5d %4d %10.1f %10.1f %10.1f" % (
            path, status, size, reps, min(samples) / 1e3,
            statistics.median(samples) / 1e3, max(samples) / 1e3))
