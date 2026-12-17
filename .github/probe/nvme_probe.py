# Throwaway probe: how a slow hwmon file behaves, by the gap between reads.
import glob
import os
import threading
import time


def timed_read(path):
    start = time.perf_counter_ns()
    fd = os.open(path, os.O_RDONLY)
    try:
        value = os.read(fd, 64)
    finally:
        os.close(fd)
    return (time.perf_counter_ns() - start) / 1e6, value.strip()


def show(path, name):
    print("%s: %s" % (name, open(path).read().strip() if os.path.exists(path) else "-"))


for hwmon in sorted(glob.glob("/sys/class/hwmon/hwmon*")):
    print("== %s -> %s" % (hwmon, os.path.realpath(hwmon)))
    print("files:", " ".join(sorted(os.listdir(hwmon))))
    show(hwmon + "/name", "name")
    for f in ("model", "firmware_rev", "state", "transport", "address"):
        for base in (hwmon + "/device", os.path.dirname(os.path.realpath(hwmon))):
            if os.path.exists(base + "/" + f):
                show(base + "/" + f, f)
                break
    print("temp attributes:")
    for temp in sorted(glob.glob(hwmon + "/temp*")):
        try:
            ms, value = timed_read(temp)
            print("  %-12s %9.3f ms  %s" % (os.path.basename(temp), ms, value))
        except OSError as error:
            print("  %-12s errno %d" % (os.path.basename(temp), error.errno))

for hwmon in sorted(glob.glob("/sys/class/hwmon/hwmon*")):
    temp = hwmon + "/temp1_input"
    if not os.path.exists(temp):
        continue
    print("== %s: ten reads back to back (ms)" % hwmon)
    print("  " + " ".join("%.3f" % timed_read(temp)[0] for _ in range(10)))
    print("== %s: duration of a read after a pause since the last read ended" % hwmon)
    for gap_ms in (0, 100, 250, 400, 450, 490, 510, 600, 1000, 2000, 0, 0, 250, 250):
        time.sleep(gap_ms / 1000)
        ms, _ = timed_read(temp)
        print("  paused %5d ms -> read took %9.3f ms (end-to-end %9.3f)" % (gap_ms, ms, ms + gap_ms))
    print("== %s: two readers at once, 4 reads each" % hwmon)
    results = []

    def reader(tag):
        for _ in range(4):
            start = time.perf_counter()
            ms, _ = timed_read(temp)
            results.append((tag, time.perf_counter() - start, ms))

    time.sleep(1)
    t0 = time.perf_counter()
    threads = [threading.Thread(target=reader, args=(i,)) for i in range(2)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    print("  total %.3f s for 8 reads" % (time.perf_counter() - t0))
    for tag, _, ms in results:
        print("  reader %d read took %9.3f ms" % (tag, ms))
    print("== %s: a read with 50 ms of other work in between, 12 times" % hwmon)
    for _ in range(12):
        time.sleep(0.05)
        ms, _ = timed_read(temp)
        print("  took %9.3f ms" % ms)
