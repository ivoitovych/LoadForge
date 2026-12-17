#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Tests for the hardware-validation tooling: tools/capture-sysfs.sh (and its
# scrubber), tools/check-t11.sh, tools/summarize-validation.sh, packaging/stick.sh and
# the argument handling of packaging/validate-all.sh and packaging/validate-machine.sh.
# None of them needs a sensor, a network or a real block device.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
pass=0; fail=0

expect() { # description, expected-exit, actual-exit, [needle, output]
  if [ "$2" -eq "$3" ] && { [ $# -lt 5 ] || grep -q -- "$4" <<< "$5"; }; then
    echo "  PASS  $1"; pass=$((pass + 1))
  else
    echo "  FAIL  $1 (expected exit $2, got $3)"; fail=$((fail + 1))
    [ $# -ge 5 ] && echo "$5" | sed 's/^/          /'
  fi
}
holds() { # description, command...: the command succeeds
  local d="$1"; shift; "$@"; local rc=$?
  expect "$d" 0 $rc
}
absent() { # description, needle, directory: the needle is nowhere under it
  if grep -rq -- "$2" "$3"; then echo "  FAIL  $1"; fail=$((fail + 1)); else echo "  PASS  $1"; pass=$((pass + 1)); fi
}

echo "capture-sysfs.sh"
CAP="$ROOT/tools/capture-sysfs.sh"
fake="$WORK/fake"
mkdir -p "$fake/proc/self" "$fake/proc/sys/kernel" "$fake/sys/class/hwmon/hwmon0" \
  "$fake/sys/class/thermal/thermal_zone0" "$fake/sys/devices/system/cpu/cpu0/cache/index0" \
  "$fake/sys/devices/system/cpu/cpu0/cpufreq" "$fake/etc" "$fake/sys/class/hwmon/hwmon0/device"
printf 'model name\t: Test CPU\nprocessor\t: 0\nSerial\t\t: 10000000deadbeef\n' > "$fake/proc/cpuinfo"
printf '0::/user.slice/user-1000.slice/session-3f2b6c1e-1111-4222-8333-444455556666.scope\n' > "$fake/proc/self/cgroup"
printf '36 35 8:1 / /mnt/zebra-host rw - nfs 10.20.30.40:/export rw,addr=10.20.30.40\n' > "$fake/proc/self/mountinfo"
printf '6.1.0-test\n' > "$fake/proc/sys/kernel/osrelease"
printf 'coretemp\n' > "$fake/sys/class/hwmon/hwmon0/name"
printf '45000\n' > "$fake/sys/class/hwmon/hwmon0/temp1_input"
printf 'Package id 0\n' > "$fake/sys/class/hwmon/hwmon0/temp1_label"
printf 'aa:bb:cc:dd:ee:ff\n' > "$fake/sys/class/hwmon/hwmon0/temp1_crit"
printf 'ABC123SERIAL\n' > "$fake/sys/class/hwmon/hwmon0/temp1_serial"
printf 'x\n' > "$fake/sys/class/hwmon/hwmon0/device/ignored"
printf 'acpitz\n' > "$fake/sys/class/thermal/thermal_zone0/type"
printf '27800\n' > "$fake/sys/class/thermal/thermal_zone0/temp"
printf '128\n' > "$fake/sys/devices/system/cpu/cpu0/cache/index0/coherency_line_size"
printf 'zebra-host\n' > "$fake/etc/hostname"
out="$("$CAP" --root "$fake" --out "$WORK/cap1" --label testbox --scrub-name zebra-host 2>&1)"; rc=$?
expect "a capture of a fake root succeeds" 0 $rc "file(s) into" "$out"
holds "a temperature is copied as it was" [ "$(cat "$WORK/cap1/sys/class/hwmon/hwmon0/temp1_input")" = 45000 ]
holds "the cache line size is copied" [ "$(cat "$WORK/cap1/sys/devices/system/cpu/cpu0/cache/index0/coherency_line_size")" = 128 ]
holds "files outside the list are not captured" [ ! -e "$WORK/cap1/sys/class/hwmon/hwmon0/device/ignored" ]
holds "a file named serial is deleted" [ ! -e "$WORK/cap1/sys/class/hwmon/hwmon0/temp1_serial" ]
holds "the README stub is written" [ -f "$WORK/cap1/README.md" ]
holds "the README says when" grep -q 'Captured 20' "$WORK/cap1/README.md"
absent "the MAC address is gone" 'aa:bb:cc:dd:ee:ff' "$WORK/cap1"
absent "the UUID is gone" '3f2b6c1e' "$WORK/cap1"
absent "the serial is gone" 'deadbeef' "$WORK/cap1"
absent "the host name is gone" 'zebra-host' "$WORK/cap1"
absent "the IPv4 address is gone" '10.20.30.40' "$WORK/cap1"
holds "the MAC is replaced, not the file dropped" grep -q '00:00:00:00:00:00' "$WORK/cap1/sys/class/hwmon/hwmon0/temp1_crit"
holds "the CPU model is kept" grep -q 'Test CPU' "$WORK/cap1/proc/cpuinfo"
holds "the README counts what it scrubbed" grep -q '| UUIDs | all zeros | 1 |' "$WORK/cap1/README.md"
out="$("$CAP" --root "$fake" --out "$WORK/cap1" 2>&1)"; rc=$?
expect "a capture is never written over another" 2 $rc "not empty" "$out"
out="$("$CAP" --out "$WORK/cap2" --label 'bad label' 2>&1)"; rc=$?
expect "a label with a space is refused" 2 $rc "letters, digits" "$out"
out="$("$CAP" --root "$WORK/nowhere" --out "$WORK/cap3" 2>&1)"; rc=$?
expect "a root that is not there is refused" 2 $rc "not a directory" "$out"
out="$("$CAP" 2>&1)"; rc=$?
expect "no arguments is a usage error" 2 $rc "capture-sysfs.sh --out" "$out"

echo "check-t11.sh"
T11="$ROOT/tools/check-t11.sh"
mkrep() { printf 'explore: 7 trial(s)\nworst case: %s: %s +/- %s (95%% CI, n=4, sd 1, correction sd 0.1)\n' "$2" "$3" "$4" > "$WORK/$1"; }
mkrep r1 dense-all 71.2 1.0; mkrep r2 dense-all 71.9 0.8; mkrep r3 dense-all 70.8 1.2
out="$("$T11" "$WORK/r1" "$WORK/r2" "$WORK/r3" 2>&1)"; rc=$?
expect "the same worst case with overlapping intervals is met" 0 $rc "T11 MET" "$out"
mkrep r4 sort-all 71.2 1.0
out="$("$T11" "$WORK/r1" "$WORK/r4" 2>&1)"; rc=$?
expect "different worst cases are not met" 1 $rc "different worst cases" "$out"
mkrep r5 dense-all 80.0 0.5
out="$("$T11" "$WORK/r1" "$WORK/r5" 2>&1)"; rc=$?
expect "disjoint intervals are not met" 1 $rc "do not all overlap" "$out"
mkrep r6 dense-all 71.2 1.0; mkrep r7 dense-all 73.2 1.0
out="$("$T11" "$WORK/r6" "$WORK/r7" 2>&1)"; rc=$?
expect "intervals that touch overlap" 0 $rc "T11 MET" "$out"
printf 'explore: nothing\n' > "$WORK/bad"
out="$("$T11" "$WORK/r1" "$WORK/bad" 2>&1)"; rc=$?
expect "a report with no worst-case line is unreadable, never a pass" 2 $rc "no 'worst case:' line" "$out"
printf 'worst case: none; no candidate survived\n' > "$WORK/none"
out="$("$T11" "$WORK/r1" "$WORK/none" 2>&1)"; rc=$?
expect "a search that named none is not met" 1 $rc "named no worst case" "$out"
out="$("$T11" "$WORK/r1" 2>&1)"; rc=$?
expect "one report is not enough" 2 $rc "at least two" "$out"
out="$("$T11" "$WORK/r1" "$WORK/missing" 2>&1)"; rc=$?
expect "a missing report is unreadable" 2 $rc "no 'worst case:' line" "$out"

echo "validate-machine.sh and validate-all.sh: arguments, ceiling policy, refusals"
VM="$ROOT/packaging/validate-machine.sh"
VA="$ROOT/packaging/validate-all.sh"
# A stand-in binary: asked for a ceiling it says no temperature can be read, as a machine without a sensor does.
cat > "$WORK/nosensor" <<'SH'
#!/bin/bash
for a in "$@"; do
  if [ "$a" = --max-temperature ]; then
    echo "loadforge: temperature: the temperature ceiling is 150 C and no temperature can be read, so it could not be enforced" >&2
    exit 1
  fi
done
exit 0
SH
cat > "$WORK/broken" <<'SH'
#!/bin/bash
echo "loadforge: something is wrong" >&2
exit 3
SH
chmod +x "$WORK/nosensor" "$WORK/broken"
out="$("$VM" --binary "$WORK/nosensor" --label t --flavour static --out "$WORK/o1" 2>&1)"; rc=$?
expect "validate-machine: neither a ceiling nor --no-ceiling is refused" 2 $rc "no default temperature ceiling" "$out"
out="$("$VM" --binary "$WORK/nosensor" --label t --flavour static --out "$WORK/o1" --max-temperature 85 --no-ceiling 2>&1)"; rc=$?
expect "validate-machine: both is refused" 2 $rc "contradict" "$out"
out="$("$VM" --binary "$WORK/nosensor" --label t --flavour static --out "$WORK/o1" --max-temperature 20 2>&1)"; rc=$?
expect "validate-machine: a ceiling of 20 is refused" 2 $rc "from 30 to 150" "$out"
out="$("$VM" --binary "$WORK/nosensor" --label t --flavour static --out "$WORK/o1" --max-temperature 85 2>&1)"; rc=$?
expect "validate-machine: a ceiling on a machine with no sensor is refused, saying why" 2 $rc "cannot be held" "$out"
holds "validate-machine: a refusal writes no results directory" [ ! -e "$WORK/o1" ]
out="$("$VM" --binary "$WORK/broken" --label t --flavour static --out "$WORK/o1" --no-ceiling 2>&1)"; rc=$?
expect "validate-machine: a binary that fails its first run is refused with its output" 2 $rc "something is wrong" "$out"
out="$("$VM" --binary "$WORK/nosensor" --label t --flavour nonsense --no-ceiling 2>&1)"; rc=$?
expect "validate-machine: an unknown flavour is a usage error" 2 $rc "--quick" "$out"
out="$("$VM" --binary "$WORK/nosensor" --label 'a b' --flavour static --no-ceiling 2>&1)"; rc=$?
expect "validate-machine: a label with a space is refused" 2 $rc "letters, digits" "$out"

out="$("$VA" 2>&1)"; rc=$?
expect "validate-all: no arguments is refused" 2 $rc "exactly one of" "$out"
out="$("$VA" --binary "$WORK/nosensor" --label t 2>&1)"; rc=$?
expect "validate-all: no ceiling choice is refused, naming both ways" 2 $rc "no default temperature ceiling" "$out"
out="$("$VA" --label t --no-ceiling 2>&1)"; rc=$?
expect "validate-all: no source is refused" 2 $rc "exactly one of" "$out"
out="$("$VA" --binary "$WORK/nosensor" --build-dir "$WORK" --label t --no-ceiling 2>&1)"; rc=$?
expect "validate-all: two sources are refused" 2 $rc "exactly one of" "$out"
out="$("$VA" --binary "$WORK/nosensor" --no-ceiling 2>&1)"; rc=$?
expect "validate-all: no label is refused" 2 $rc "--label is required" "$out"
out="$("$VA" --build-dir "$WORK/empty-nowhere" --label t --no-ceiling 2>&1)"; rc=$?
expect "validate-all: a build directory that is not there is refused" 2 $rc "not a directory" "$out"
mkdir -p "$WORK/bd"
out="$("$VA" --build-dir "$WORK/bd" --label t --no-ceiling 2>&1)"; rc=$?
expect "validate-all: a build directory with no loadforge is refused" 2 $rc "no loadforge executable" "$out"
out="$("$VA" --binary "$WORK/nosensor" --label t --no-ceiling --quick --dry-run 2>&1)"; rc=$?
expect "validate-all: --dry-run prints the expected duration and stops" 0 $rc "expected: about" "$out"
grep -q "nothing was run" <<< "$out"; expect "validate-all: --dry-run says nothing was run" 0 $?
out="$("$VA" --binary "$WORK/nosensor" --label t --max-temperature 85 --dry-run 2>&1)"; rc=$?
expect "validate-all: the full mode names its searches and soak" 0 $rc "5 thermal search" "$out"
mkdir -p "$WORK/art"
printf 'not a tarball' > "$WORK/art/loadforge-1.0.0-linux-x86_64-static.tar.gz"
printf '%s  loadforge-1.0.0-linux-x86_64-static.tar.gz\n' "$(printf 'something else' | sha256sum | cut -d' ' -f1)" > "$WORK/art/loadforge-1.0.0-linux-x86_64.SHA256SUMS"
out="$("$VA" --artifact "$WORK/art/loadforge-1.0.0-linux-x86_64-static.tar.gz" --label t --no-ceiling --dry-run 2>&1)"; rc=$?
expect "validate-all: a tarball that does not match its checksum is refused" 2 $rc "does not match" "$out"
printf '' > "$WORK/art/notes.txt"
out="$("$VA" --artifact "$WORK/art/notes.txt" --label t --no-ceiling --dry-run 2>&1)"; rc=$?
expect "validate-all: a file that is not a release tarball is refused" 2 $rc "is not a loadforge" "$out"
out="$("$VA" --binary "$WORK/broken" --label t --no-ceiling --quick --out "$WORK/o2" 2>&1)"; rc=$?
expect "validate-all: a binary that cannot run is refused and nothing is packed" 2 $rc "nothing was packed" "$out"
holds "validate-all: a refused run leaves no tarball" [ -z "$(ls "$WORK"/o2/*.tar.gz 2> /dev/null)" ]

echo "stick.sh"
STICK="$ROOT/packaging/stick.sh"
mkdir -p "$WORK/stickart" "$WORK/mnt"
: > "$WORK/stickart/loadforge-1.0.0-linux-x86_64-static.tar.gz"; : > "$WORK/stickart/loadforge-1.0.0-linux-x86_64.SHA256SUMS"
out="$("$STICK" 2>&1)"; rc=$?
expect "stick: no arguments prints the usage" 2 $rc "stick.sh --artifacts" "$out"
out="$("$STICK" --artifacts "$WORK/stickart" --device "$WORK/not-a-device" 2>&1)"; rc=$?
expect "stick: a device that is not a block device is refused" 2 $rc "not a block device" "$out"
out="$("$STICK" --artifacts "$WORK/stickart" --device /dev/null 2>&1)"; rc=$?
expect "stick: a character device is refused" 2 $rc "not a block device" "$out"
out="$("$STICK" --artifacts "$WORK/stickart" --device /dev/sdz --yes-write-to /dev/sdy 2>&1)"; rc=$?
expect "stick: --yes-write-to must name the same device" 2 $rc "does not name the same device" "$out"
out="$("$STICK" --artifacts "$WORK/stickart" --yes-write-to /dev/sdz 2>&1)"; rc=$?
expect "stick: --yes-write-to without --device is refused" 2 $rc "goes with --device" "$out"
out="$("$STICK" --artifacts "$WORK/stickart" --into "$WORK/mnt" --device /dev/sdz 2>&1)"; rc=$?
expect "stick: --into and --device together are refused" 2 $rc "not both" "$out"
mkdir -p "$WORK/emptyart"
out="$("$STICK" --artifacts "$WORK/emptyart" --into "$WORK/mnt" 2>&1)"; rc=$?
expect "stick: a directory with no artifacts is refused" 2 $rc "no loadforge tarball" "$out"
out="$("$STICK" --artifacts "$WORK/stickart" --into "$WORK/mnt" 2>&1)"; rc=$?
expect "stick: --into copies the artifacts and the scripts" 0 $rc "stick: done" "$out"
holds "stick: the stick holds the one command" [ -x "$WORK/mnt/validate-all.sh" ]
holds "stick: the stick holds the capture script" [ -f "$WORK/mnt/capture-sysfs.sh" ]
holds "stick: the stick holds the steps for the owner" grep -q "validate-all.sh --artifact" "$WORK/mnt/README-STICK.txt"
echo changed > "$WORK/mnt/validate-all.sh"
out="$("$STICK" --artifacts "$WORK/stickart" --into "$WORK/mnt" 2>&1)"; rc=$?
expect "stick: a second copy does not overwrite" 0 $rc "not overwritten" "$out"
holds "stick: the existing file is as it was" [ "$(cat "$WORK/mnt/validate-all.sh")" = changed ]

echo "summarize-validation.sh"
SUM="$ROOT/tools/summarize-validation.sh"
mkdir -p "$WORK/res/m7-a" "$WORK/res/m7-b" "$WORK/sumout"
cat > "$WORK/res/m7-a/results.env" <<'ENV'
label=alpha
flavour=static
arch=aarch64
quick=0
ceiling=85
sensor_readable=1
cache_line_bytes=128
stress_starts=yes
sensors_listed=3
sensor_sentinels=1
stop_latency_max_ms=900
stop_latency_worst=graph
t11=T11 MET: 5 searches name dense-all
failures=0
digest=e0ff849ff34906de
version=1.0.0
selftest=selftest passed: 19 of 19 checks
ENV
cat > "$WORK/res/m7-b/results.env" <<'ENV'
label=beta
flavour=static
arch=x86_64
quick=1
ceiling=none
sensor_readable=0
cache_line_bytes=64
stop_latency_max_ms=50
stop_latency_worst=sort
t11=not available on this machine
failures=2
digest=0123456789abcdef
version=1.0.0
ENV
out="$("$SUM" --out "$WORK/sumout" "$WORK/res" 2>&1)"; rc=$?
expect "summarize: writes the summary and prints its path" 0 $rc "m7-summary-" "$out"
f="$(ls "$WORK"/sumout/m7-summary-*.md 2> /dev/null | head -1)"
holds "summarize: a table row for each machine" grep -q '^| beta | x86_64 | static | quick' "$f"
holds "summarize: a failed step is counted" grep -q '2 FAILED' "$f"
holds "summarize: differing digests are named" grep -q 'NOT identical' "$f"
holds "summarize: a slow stop raises the grace" grep -q 'at least 3600 ms' "$f"
holds "summarize: a fast stop supports the 2 s grace" grep -q 'a 2 s grace for the ceiling is safe here' "$f"
holds "summarize: a 128-byte line points to reading the topology" grep -q 'publishes 128' "$f"
holds "summarize: a sentinel points to exclusion" grep -q 'plausibility floor and an exclusion' "$f"
holds "summarize: a missing sensor is said, not guessed" grep -q 'not available on this machine (no temperature' "$f"
out="$("$SUM" --out "$WORK/sumout2" "$WORK/mnt" 2>&1)"; rc=$?
expect "summarize: a directory with no results.env is refused" 2 $rc "no results.env" "$out"
out="$("$SUM" 2>&1)"; rc=$?
expect "summarize: no arguments prints the usage" 2 $rc "summarize-validation.sh" "$out"

echo "validate-machine.sh: how long each sensor file takes to read, back to back"
lat="$WORK/latency.csv"
VALIDATE_SYSFS="$fake/sys" "$VM" --sensor-latency "$lat" > /dev/null 2>&1; rc=$?
expect "sensor latency: the report is written and the run succeeds" 0 $rc "" ""
holds "sensor latency: the header names the columns" [ "$(head -n 1 "$lat")" = "file,reads,min_us,median_us,max_us" ]
holds "sensor latency: a hwmon temperature is read eight times" grep -q "hwmon0/temp1_input,8," "$lat"
holds "sensor latency: a thermal zone is listed" grep -q "thermal_zone0/temp,8," "$lat"
holds "sensor latency: a label, a limit and a name are not read" [ "$(grep -c 'temp1_label\|temp1_crit\|/name' "$lat")" -eq 0 ]
holds "sensor latency: min, median and max are in order on every row" \
  [ "$(awk -F, 'NR>1 && !($3 + 0 <= $4 + 0 && $4 + 0 <= $5 + 0) {n++} END {print n + 0}' "$lat")" -eq 0 ]
VALIDATE_SYSFS="$fake/sys" VALIDATE_LATENCY_READS=3 "$VM" --sensor-latency "$lat" > /dev/null 2>&1
holds "sensor latency: the number of reads is the one asked for" grep -q "hwmon0/temp1_input,3," "$lat"
out="$(VALIDATE_SYSFS="$fake/sys" "$VM" --sensor-latency "$lat" 2>&1)"
holds "sensor latency: a run within the budget leaves no file unmeasured" grep -q 'sensor_files_not_measured=0' <<< "$out"
out="$(VALIDATE_SYSFS="$fake/sys" VALIDATE_LATENCY_BUDGET_S=0 "$VM" --sensor-latency "$lat" 2>&1)"
holds "sensor latency: a spent budget measures nothing and says how many it left" grep -q 'sensor_files_not_measured=2' <<< "$out"
holds "sensor latency: and the report holds the header alone" [ "$(wc -l < "$lat")" -eq 1 ]
VALIDATE_SYSFS="$WORK/no-sysfs" "$VM" --sensor-latency "$lat" > /dev/null 2>&1; rc=$?
expect "sensor latency: a machine with no sensor file gives the header alone" 0 $rc "" ""
holds "sensor latency: and nothing else" [ "$(wc -l < "$lat")" -eq 1 ]

# ---- more sections are appended below ----

echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
