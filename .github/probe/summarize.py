# Throwaway probe: min/median/max per source of the timed sample() calls.
import statistics
import sys
from collections import defaultdict

calls = defaultdict(lambda: defaultdict(list))
starts = defaultdict(list)
for line in open(sys.argv[1]):
    if not line.startswith("PROBE ") or " call " not in line:
        continue
    parts = line.split()
    tag = parts[1]
    fields = dict(p.split("=") for p in parts[3:])
    source = fields["source"]
    calls[tag][source].append((float(fields["wall_us"]), float(fields["cpu_us"])))
    if source == "thermal":
        starts[tag].append(float(fields["start_ms"]))

for tag, sources in calls.items():
    print("== %s: per source, microseconds (wall min/median/max; cpu median/max), n" % tag)
    totals = None
    for source, values in sources.items():
        wall = [v[0] for v in values]
        cpu = [v[1] for v in values]
        print("  %-10s wall %9.0f %9.0f %9.0f   cpu %9.0f %9.0f   n=%d" % (
            source, min(wall), statistics.median(wall), max(wall),
            statistics.median(cpu), max(cpu), len(values)))
        totals = wall if totals is None else [a + b for a, b in zip(totals, wall)]
    if totals:
        print("  per-round total wall: min %.0f median %.0f max %.0f us" % (
            min(totals), statistics.median(totals), max(totals)))
    gaps = [b - a for a, b in zip(starts[tag], starts[tag][1:])]
    if gaps:
        print("  gap between round starts, ms: %s" % " ".join("%.1f" % g for g in gaps[:30]))
