#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Captures the /sys and /proc files LoadForge reads into a directory laid out as
# the fixtures under tests/fixtures are: a machine root, with proc/ and sys/ in it,
# and a README.md saying when and on what it was taken. One validated machine then
# yields one fixture (docs/hardware-validation.md, ROADMAP item 42).
#
#   capture-sysfs.sh --out DIR [--root ROOT] [--label NAME] [--scrub-name WORD]...
#
#   --out         where the machine root is written. It must not exist or be empty.
#   --root        read from here instead of / (a copy of a machine, or a test tree).
#   --label       a short name for the README ("thinkpad-t14").
#   --scrub-name  a further word to replace by NAME (a user or a host name that
#                 should not leave the machine); the host name and the invoking
#                 user are replaced without being asked.
#
# What is read: docs/telemetry-sources.md (hwmon, thermal zones, cpufreq, EDAC,
# powercap, /proc/stat, /proc/meminfo), the topology and the cache attributes
# (topology/cache.cpp reads coherency_line_size), the fingerprint's files, and
# nothing else. A file that cannot be read is listed in the README, not an error.
#
# What is scrubbed, in every captured file, and counted in the README:
#   MAC addresses       aa:bb:cc:dd:ee:ff            -> 00:00:00:00:00:00
#   UUIDs               8-4-4-4-12 hex digits        -> all zeros
#   the host name, the invoking user name, each --scrub-name word -> HOSTNAME, USER, SCRUBBED
#   serial numbers      a "Serial" line of cpuinfo   -> zeros; any file named *serial* or
#                       product_uuid that was captured is deleted
#   IPv4 addresses      in proc/self/mountinfo and cgroup only -> 0.0.0.0
# The temperatures, frequencies, counters and names of chips are kept: they are the evidence.
#
# Exit code: 0 captured (even if some files were unreadable); 2 usage or an
# output directory that is not empty.
set -uo pipefail

usage() {
  sed -n '4,31p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2
  exit 2
}

root=""
out=""
label="unnamed"
extra=()
while [ $# -gt 0 ]; do
  case "$1" in
    --out) [ $# -ge 2 ] || usage; out="$2"; shift 2 ;;
    --root) [ $# -ge 2 ] || usage; root="$2"; shift 2 ;;
    --label) [ $# -ge 2 ] || usage; label="$2"; shift 2 ;;
    --scrub-name) [ $# -ge 2 ] || usage; extra+=("$2"); shift 2 ;;
    *) usage ;;
  esac
done
[ -n "$out" ] || usage
root="${root:-/}"
root="${root%/}"
[ -d "${root:-/}" ] || { echo "capture-sysfs: $root is not a directory" >&2; exit 2; }
[[ "$label" =~ ^[A-Za-z0-9-]+$ ]] || { echo "capture-sysfs: the label is letters, digits and '-'" >&2; exit 2; }
if [ -e "$out" ] && [ -n "$(ls -A "$out" 2> /dev/null)" ]; then
  echo "capture-sysfs: $out exists and is not empty; a capture is never written over another" >&2
  exit 2
fi
mkdir -p "$out" || { echo "capture-sysfs: cannot create $out" >&2; exit 2; }
out="$(cd "$out" && pwd)"

patterns=(
  proc/stat proc/meminfo proc/cpuinfo proc/sys/kernel/osrelease proc/sys/kernel/perf_event_paranoid
  proc/self/cgroup proc/self/mountinfo
  'sys/class/hwmon/hwmon*/name' 'sys/class/hwmon/hwmon*/update_interval'
  'sys/class/hwmon/hwmon*/temp*_*' 'sys/class/hwmon/hwmon*/fan*_*' 'sys/class/hwmon/hwmon*/pwm[0-9]'
  'sys/class/thermal/thermal_zone*/type' 'sys/class/thermal/thermal_zone*/temp'
  'sys/class/thermal/thermal_zone*/mode' 'sys/class/thermal/thermal_zone*/policy'
  'sys/class/thermal/thermal_zone*/trip_point_*' 'sys/class/thermal/cooling_device*/type'
  'sys/class/thermal/cooling_device*/cur_state' 'sys/class/thermal/cooling_device*/max_state'
  sys/devices/system/cpu/online sys/devices/system/cpu/offline sys/devices/system/cpu/possible
  sys/devices/system/cpu/present sys/devices/system/cpu/smt/active
  'sys/devices/system/cpu/cpu[0-9]*/online'
  'sys/devices/system/cpu/cpu[0-9]*/topology/*'
  'sys/devices/system/cpu/cpu[0-9]*/cache/index*/*'
  'sys/devices/system/cpu/cpu[0-9]*/cpufreq/scaling_*' 'sys/devices/system/cpu/cpu[0-9]*/cpufreq/cpuinfo_*'
  'sys/devices/system/cpu/cpu[0-9]*/cpufreq/affected_cpus' 'sys/devices/system/cpu/cpu[0-9]*/cpufreq/related_cpus'
  'sys/devices/system/node/node[0-9]*/cpulist' 'sys/devices/system/node/node[0-9]*/distance'
  'sys/devices/system/edac/mc/mc[0-9]*/*_count' 'sys/devices/system/edac/mc/mc[0-9]*/size_mb'
  'sys/devices/system/edac/mc/mc[0-9]*/mc_name'
  'sys/class/powercap/*/name' 'sys/class/powercap/*/energy_uj' 'sys/class/powercap/*/max_energy_range_uj'
  sys/kernel/mm/transparent_hugepage/enabled
)

captured=0
unreadable=()
shopt -s nullglob
for pattern in "${patterns[@]}"; do
  for path in "$root"/$pattern; do
    [ -f "$path" ] || continue
    rel="${path#"$root"/}"
    mkdir -p "$out/$(dirname "$rel")"
    # A sysfs file reports a size of 4096 and can refuse a read (EIO, ENODATA, EACCES).
    if cat "$path" > "$out/$rel" 2> /dev/null; then
      captured=$((captured + 1))
    else
      rm -f "$out/$rel"
      unreadable+=("$rel")
    fi
  done
done
shopt -u nullglob

# ---- the scrub ---------------------------------------------------------------
# Files that are serial numbers by name never stay.
find "$out" -type f \( -iname '*serial*' -o -name product_uuid \) -delete

mac='([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}'
uuid='[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}'
ipv4='[0-9]{1,3}(\.[0-9]{1,3}){3}'

# count REGEX [FILES...]: how many matches in the captured tree.
count() {
  local regex="$1"
  shift
  { grep -rEoh -- "$regex" "$@" 2> /dev/null || true; } | wc -l
}

names=()
host="$(hostname 2> /dev/null || true)"
[ -n "$host" ] && names+=("$host")
[ -r "$root/etc/hostname" ] && names+=("$(head -1 "$root/etc/hostname")")
for who in "${SUDO_USER:-}" "${USER:-}" "$(id -un 2> /dev/null || true)"; do
  [ -n "$who" ] && [ "$who" != root ] && names+=("$who")
done
names+=("${extra[@]}")

n_mac="$(count "$mac" "$out")"
n_uuid="$(count "$uuid" "$out")"
n_serial="$(count '^[Ss]erial[[:space:]]*:' "$out")"
n_ip="$(count "$ipv4" "$out/proc/self/mountinfo" "$out/proc/self/cgroup")"
n_names=0
files=()
while IFS= read -r -d '' f; do files+=("$f"); done < <(find "$out" -type f -print0)
for f in "${files[@]}"; do
  sed -E -i \
    -e "s/$mac/00:00:00:00:00:00/g" \
    -e "s/$uuid/00000000-0000-0000-0000-000000000000/g" \
    -e 's/^([Ss]erial[[:space:]]*:).*/\1 0000000000000000/' "$f"
done
for f in "$out/proc/self/mountinfo" "$out/proc/self/cgroup"; do
  [ -f "$f" ] && sed -E -i -e "s/$ipv4/0.0.0.0/g" "$f"
done
index=0
for name in "${names[@]}"; do
  index=$((index + 1))
  [ "${#name}" -ge 3 ] || continue
  replacement=SCRUBBED
  [ "$name" = "$host" ] && replacement=HOSTNAME
  [ "$name" = "${SUDO_USER:-${USER:-}}" ] && replacement=USER
  safe="$(printf '%s' "$name" | sed -e 's/[][\.*^$/]/\\&/g')"
  hits="$(count "$safe" "$out")"
  [ "$hits" -gt 0 ] || continue
  n_names=$((n_names + hits))
  for f in "${files[@]}"; do
    [ -f "$f" ] && sed -i -e "s/$safe/$replacement/g" "$f"
  done
done

# ---- the README stub -------------------------------------------------------------
{
  echo "# Machine capture: $label"
  echo
  echo "Captured $(date -u '+%Y-%m-%d %H:%M UTC') by tools/capture-sysfs.sh on \`$(uname -srm)\`,"
  echo "$(grep -m1 '^model name\|^Model name\|^Hardware' "$out/proc/cpuinfo" 2> /dev/null | sed 's/^[^:]*: *//' | head -1), $(grep -c '^processor' "$out/proc/cpuinfo" 2> /dev/null) logical CPU(s)."
  echo
  echo "The tree is a machine root: a source built over this directory reads \`proc/...\` and \`sys/...\` as"
  echo "it would on the machine. $captured file(s) were copied as the kernel gave them, then scrubbed."
  echo
  echo "| Scrubbed | Replaced by | Occurrences |"
  echo "|---|---|---|"
  echo "| MAC addresses | 00:00:00:00:00:00 | $n_mac |"
  echo "| UUIDs | all zeros | $n_uuid |"
  echo "| \"Serial\" lines of cpuinfo | zeros | $n_serial |"
  echo "| IPv4 addresses (mountinfo, cgroup) | 0.0.0.0 | $n_ip |"
  echo "| host and user names, --scrub-name words | HOSTNAME, USER, SCRUBBED | $n_names |"
  echo "| files named *serial* or product_uuid | deleted | - |"
  echo
  if [ "${#unreadable[@]}" -gt 0 ]; then
    echo "Not readable on this machine (the kernel refused the read), so absent here:"
    echo
    printf -- '- `%s`\n' "${unreadable[@]}"
  else
    echo "Every file the patterns matched was readable."
  fi
  echo
  echo "What this machine does not have is as informative as what it has: a directory that is not"
  echo "here (no \`sys/class/hwmon\`, no \`cpufreq\`) was not on the machine."
} > "$out/README.md"

echo "capture-sysfs: $captured file(s) into $out (${#unreadable[@]} unreadable); scrubbed $n_mac MAC, $n_uuid UUID, $n_serial serial, $n_ip IPv4, $n_names name occurrence(s)"
exit 0
