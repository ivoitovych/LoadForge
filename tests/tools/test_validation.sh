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

# ---- more sections are appended below ----

echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
