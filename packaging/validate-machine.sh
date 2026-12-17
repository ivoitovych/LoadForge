#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The scripted half of the hardware validation of docs/hardware-validation.md:
# runs one loadforge binary on this machine through the commands and exit codes
# the checklist lists, keeps every output, and writes the results file the owner
# completes by hand and hands back.
#
#   validate-machine.sh --binary PATH --label MACHINE --flavour static|dynamic|deb|build
#                       (--max-temperature C | --no-ceiling)
#                       [--out DIR] [--quick] [--workload-seconds N] [--soak-hours H]
#                       [--searches N] [--negative-control BINARY]
#
# Most people run packaging/validate-all.sh, which calls this with the right arguments, then
# captures the machine's sysfs, writes the summary and packs everything into one tarball.
#
#   --binary   the loadforge to validate: the one unpacked from the artifact, or
#              /usr/bin/loadforge after installing the package. Never a build tree.
#   --label    a short name for the machine, letters digits and '-': "thinkpad-t14".
#   --flavour  which artifact the binary came from (recorded, not checked).
#   --out      where the results go (default ./results). The results file is
#              DIR/m7-LABEL-FLAVOUR-YYYY-MM-DD-HHMM-UTC.md and its logs are in
#              the directory of the same name without .md.
#   --workload-seconds   how long each of the eleven workloads runs (default 20;
#              the full validation uses 60).
#   --max-temperature C   the ceiling every load this script starts is run under (the tool has
#              no default one). The machine must have a temperature the tool can read: if it has
#              none the ceiling cannot be held, and this script refuses (exit 2) and says so.
#   --no-ceiling   the owner accepts running without a ceiling. Recorded in the results file.
#              Exactly one of the two is required.
#   --quick    a first contact, in minutes: 5 s per workload, one stop-latency sample per
#              workload, a short search in place of the T11 searches, no soak.
#   --searches N   how many explore searches the thermal step (T11) runs on a machine with a
#              readable temperature (default 5 in full mode, 0 with --quick).
#   --negative-control BINARY   a dynamic binary that is expected to be refused by the loader on
#              an old userspace (docs/hardware-validation.md section 5); its output is saved.
#   --soak-hours   also run the mixed workload for this many hours and watch the
#              controller's memory, descriptors and threads (default: no soak).
#
# VALIDATE_SOAK_UNIT=m (minutes) and VALIDATE_SOAK_POLL=SECONDS exist to test the soak
# logic in minutes; a real soak leaves them unset (hours, one sample a minute).
#
# Exit code: 0 every scripted step gave the expected exit code and a clean
# verdict; 1 one did not (the results file says which); 2 usage. The script does
# not decide that the machine is good: the results file has a section only a
# person can fill in (which medium, which cooling, what the temperatures did).
set -uo pipefail

usage() {
  awk 'NR >= 4 && /^#/ {print} /^set /{exit}' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2
  exit 2
}

binary=""
label=""
flavour=""
out="./results"
seconds=20
soak_hours=0

# Read each sensor file the telemetry reads several times in a row, timing each read, and write
# min, median and max in microseconds to $1 (CSV). Back to back, because some devices answer a
# read only so often (an NVMe temperature at most twice a second on a cloud instance: the first
# two reads are fast and every later one waits 500 ms), and that shows only in reads that follow
# one another. A file whose read takes over two seconds is not read again. The whole step has a
# budget (VALIDATE_LATENCY_BUDGET_S, 60 seconds): a machine with many slow files does not turn it
# into minutes, and the files it did not get to are counted in latency_unmeasured.
latency_unmeasured=0
sensor_read_latency() {
  local out="$1" root="${VALIDATE_SYSFS:-/sys}" reps="${VALIDATE_LATENCY_READS:-8}"
  local budget_ns=$((${VALIDATE_LATENCY_BUDGET_S:-60} * 1000000000))
  local f i t0 t1 times n begun
  begun=$(date +%s%N)
  latency_unmeasured=0
  echo 'file,reads,min_us,median_us,max_us' > "$out"
  for f in "$root"/class/hwmon/hwmon*/temp*_input "$root"/class/hwmon/hwmon*/fan*_input \
    "$root"/class/thermal/thermal_zone*/temp "$root"/devices/system/cpu/cpu*/cpufreq/scaling_cur_freq \
    "$root"/class/powercap/*/energy_uj "$root"/devices/system/edac/mc/mc*/ce_count \
    "$root"/devices/system/edac/mc/mc*/ue_count; do
    [ -r "$f" ] || continue
    if [ $(($(date +%s%N) - begun)) -ge "$budget_ns" ]; then
      latency_unmeasured=$((latency_unmeasured + 1))
      continue
    fi
    times=""
    for ((i = 0; i < reps; i++)); do
      t0=$(date +%s%N)
      cat "$f" > /dev/null 2>&1
      t1=$(date +%s%N)
      times+="$(((t1 - t0) / 1000))"$'\n'
      [ $((t1 - t0)) -lt 2000000000 ] || break
    done
    n=$(printf '%s' "$times" | grep -c .)
    printf '%s' "$times" | sort -n | awk -v f="$f" -v n="$n" '{a[NR] = $1} END {printf "%s,%d,%d,%d,%d\n", f, n, a[1], a[int((n + 1) / 2)], a[n]}' >> "$out"
  done
}

latency_only=""
quick=0
ceiling=""
no_ceiling=0
searches=""
negative=""
seconds_given=0
while [ $# -gt 0 ]; do
  case "$1" in
    --binary) [ $# -ge 2 ] || usage; binary="$2"; shift 2 ;;
    --label) [ $# -ge 2 ] || usage; label="$2"; shift 2 ;;
    --flavour) [ $# -ge 2 ] || usage; flavour="$2"; shift 2 ;;
    --out) [ $# -ge 2 ] || usage; out="$2"; shift 2 ;;
    --workload-seconds) [ $# -ge 2 ] || usage; seconds="$2"; seconds_given=1; shift 2 ;;
    --quick) quick=1; shift ;;
    --max-temperature) [ $# -ge 2 ] || usage; ceiling="$2"; shift 2 ;;
    --no-ceiling) no_ceiling=1; shift ;;
    --searches) [ $# -ge 2 ] || usage; searches="$2"; shift 2 ;;
    --negative-control) [ $# -ge 2 ] || usage; negative="$2"; shift 2 ;;
    --soak-hours) [ $# -ge 2 ] || usage; soak_hours="$2"; shift 2 ;;
    --sensor-latency) [ $# -ge 2 ] || usage; latency_only="$2"; shift 2 ;;
    *) usage ;;
  esac
done
# Only the sensor read times, to a file: what the sensors step does, and what the tests run.
if [ -n "$latency_only" ]; then
  sensor_read_latency "$latency_only"
  echo "sensor_files_not_measured=$latency_unmeasured"
  exit 0
fi
if [ -z "$binary" ] || [ -z "$label" ] || [ -z "$flavour" ]; then usage; fi
case "$flavour" in static | dynamic | deb | build) ;; *) usage ;; esac
[[ "$label" =~ ^[A-Za-z0-9-]+$ ]] || { echo "validate-machine: the label is letters, digits and '-'" >&2; exit 2; }
if ! [[ "$seconds" =~ ^[0-9]+$ ]] || [ "$seconds" -lt 5 ]; then
  echo "validate-machine: --workload-seconds is a whole number of at least 5" >&2
  exit 2
fi
[[ "$soak_hours" =~ ^[0-9]+$ ]] || { echo "validate-machine: --soak-hours is a whole number" >&2; exit 2; }
if [ -n "$ceiling" ] && [ "$no_ceiling" -eq 1 ]; then
  echo "validate-machine: --max-temperature and --no-ceiling contradict each other" >&2
  exit 2
fi
if [ -z "$ceiling" ] && [ "$no_ceiling" -eq 0 ]; then
  echo "validate-machine: LoadForge has no default temperature ceiling, so say one:" >&2
  echo "  --max-temperature C   (for example 85; the run stops when any sensor reads C or more)" >&2
  echo "  --no-ceiling          (you accept running the loads without one; the results say so)" >&2
  exit 2
fi
if [ -n "$ceiling" ] && { ! [[ "$ceiling" =~ ^[0-9]+$ ]] || [ "$ceiling" -lt 30 ] || [ "$ceiling" -gt 150 ]; }; then
  echo "validate-machine: --max-temperature is a whole number of degrees Celsius from 30 to 150" >&2
  exit 2
fi
if [ "$quick" -eq 1 ] && [ "$seconds_given" -eq 0 ]; then seconds=5; fi
if [ -z "$searches" ]; then
  if [ "$quick" -eq 1 ]; then searches=0; else searches=5; fi
fi
[[ "$searches" =~ ^[0-9]+$ ]] || { echo "validate-machine: --searches is a whole number" >&2; exit 2; }
[ -x "$binary" ] || { echo "validate-machine: $binary is not an executable" >&2; exit 2; }
binary="$(cd "$(dirname "$binary")" && pwd)/$(basename "$binary")"

# Can this machine give a temperature the tool reads? Asked of the tool itself, with a ceiling no
# machine reaches: it runs (a sensor is read) or says no temperature can be read.
probe_log="$(mktemp)"
trap 'rm -f "$probe_log"' EXIT
"$binary" stress --test sort --duration 2s --max-temperature 150 > "$probe_log" 2>&1
probe_code=$?
if [ "$probe_code" -eq 0 ]; then
  sensor=1
elif grep -q 'no temperature can be read' "$probe_log"; then
  sensor=0
else
  echo "validate-machine: the first run on this machine failed (exit $probe_code); its output:" >&2
  tail -n 15 "$probe_log" >&2
  exit 2
fi
if [ "$sensor" -eq 0 ] && [ -n "$ceiling" ]; then
  echo "validate-machine: --max-temperature $ceiling cannot be held: this machine offers no temperature the tool can read." >&2
  echo "  A ceiling nothing enforces is no ceiling. If you are sure the machine needs none (a virtual machine," >&2
  echo "  a board with no sensor you can watch by eye), run again with --no-ceiling instead." >&2
  exit 2
fi

stamp="$(date -u +%Y-%m-%d-%H%M-UTC)"
mkdir -p "$out"
out="$(cd "$out" && pwd)"
name="m7-$label-$flavour-$stamp"
logs="$out/$name"
report="$out/$name.md"
mkdir -p "$logs"

failures=0
rows=""

# step ID EXPECTED_EXIT [--clean] COMMAND...
# Runs the command with its output kept in LOGS/ID.log; records its real exit code and,
# with --clean, that the output holds "verdict: clean".
step() {
  local id="$1" want="$2" clean=0
  shift 2
  if [ "${1:-}" = "--clean" ]; then clean=1; shift; fi
  local started finished code verdict ok
  started="$(date -u +%H:%M:%S)"
  "$@" > "$logs/$id.log" 2>&1
  code=$?
  finished="$(date -u +%H:%M:%S)"
  verdict="-"
  ok="PASS"
  if [ "$code" -ne "$want" ]; then ok="FAIL"; fi
  if [ "$clean" -eq 1 ]; then
    if grep -q '^verdict: clean$' "$logs/$id.log"; then
      verdict="clean"
    else
      verdict="$(grep -m1 '^verdict:' "$logs/$id.log" | sed 's/^verdict: //')"
      verdict="${verdict:-none printed}"
      ok="FAIL"
    fi
  fi
  [ "$ok" = PASS ] || failures=$((failures + 1))
  rows+="| $id | \`${*:1:6}\` | $want | $code | $verdict | $started-$finished | $ok |"$'\n'
  echo "$ok  $id (exit $code, wanted $want, verdict $verdict)"
}

lf="$binary"
# The ceiling every load below runs under, as arguments (empty with --no-ceiling).
ceil=()
[ -z "$ceiling" ] || ceil=(--max-temperature "$ceiling")
if [ -n "$ceiling" ]; then ceiling_text="--max-temperature $ceiling"; else ceiling_text="NONE (--no-ceiling: the owner accepted running without one)"; fi
# helper NAME: the path of a script that ships beside this one (the release tarball) or in tools/ (a checkout), or nothing.
helper() {
  local here
  here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
  if [ -x "$here/$1" ]; then echo "$here/$1"; elif [ -x "$here/../tools/$1" ]; then echo "$here/../tools/$1"; fi
}
now_ns() {
  if [ -n "${EPOCHREALTIME:-}" ]; then
    local t="${EPOCHREALTIME/./}"
    echo "$((t * 1000))"
  else
    date +%s%N
  fi
}

# ---- the machine ---------------------------------------------------------
{
  echo '$ uname -a';           uname -a
  echo '$ cat /etc/os-release'; cat /etc/os-release 2>&1
  echo '$ lscpu';              lscpu 2>&1
  echo '$ free -h';            free -h 2>&1
  echo '$ cat /proc/sys/kernel/perf_event_paranoid'; cat /proc/sys/kernel/perf_event_paranoid 2>&1
  echo '$ hwmon chips';        for f in /sys/class/hwmon/hwmon*/name; do echo "$f: $(cat "$f" 2>&1)"; done
  echo '$ thermal zones';      for f in /sys/class/thermal/thermal_zone*/type; do echo "$f: $(cat "$f" 2>&1)"; done
  echo '$ cpufreq governor';   cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor 2>&1
  echo '$ powercap';           ls /sys/class/powercap 2>&1
  echo '$ edac';               ls /sys/devices/system/edac/mc 2>&1
  echo '$ dmidecode (needs root)'; dmidecode -t system -t baseboard -t memory 2>&1 | head -80
  echo '$ id';                 id
} > "$logs/machine.log" 2>&1

# ---- the artifact ---------------------------------------------------------
{
  echo '$ sha256sum'; sha256sum "$lf"
  echo '$ ls -l';     ls -l "$lf"
  echo '$ file';      file "$lf" 2>&1
  echo '$ readelf -d | NEEDED'; readelf -d "$lf" 2>&1 | grep -E 'NEEDED|no dynamic section'
  echo '$ command -v loadforge'; command -v loadforge 2>&1
} > "$logs/artifact.log" 2>&1

# ---- the scripted steps ---------------------------------------------------
step version 0 "$lf" --version
step help 0 "$lf" --help
step selftest 0 "$lf" selftest
step selftest-digest 0 "$lf" --selftest-digest
step usage-error 2 "$lf" nonsense
step unknown-workload 2 "$lf" stress --test nosuch --duration 1s

cat > "$logs/quick.toml" <<'TOML'
schema_version = 1

[run]
mode     = "stress"
duration = "5s"

[[workload]]
name    = "sort"
threads = "all"
TOML
if [ -n "$ceiling" ]; then
  printf '\n[limits]\nmax_temperature_c = %s\n' "$ceiling" >> "$logs/quick.toml"
fi
step check-config 0 "$lf" --check-config "$logs/quick.toml"
step stress-config 0 --clean "$lf" stress --config "$logs/quick.toml" --output json,csv --output-dir "$logs"

step capabilities 0 --clean "$lf" stress --test sort --duration 3s "${ceil[@]}"

for workload in adaptive_mesh compression dense_linear fft graph monte_carlo particles raytrace sort sparse stencil; do
  mkdir -p "$logs/$workload"
  step "workload-$workload" 0 --clean "$lf" stress --test "$workload" --duration "${seconds}s" "${ceil[@]}" \
    --output json,csv --output-dir "$logs/$workload" --journal "$logs/$workload/journal"
done

mkdir -p "$logs/mixed" "$logs/cycling"
rotation=$((seconds / 4))
[ "$rotation" -ge 2 ] || rotation=2
step mixed 0 --clean "$lf" stress --test mixed --duration "$((seconds * 3))s" --rotation "${rotation}s" "${ceil[@]}" \
  --output json --output-dir "$logs/mixed" --journal "$logs/mixed/journal"
step cycling 0 --clean "$lf" stress --test cycling --workload dense_linear --duration "$((seconds * 3))s" \
  --dwell "${rotation}s" "${ceil[@]}" --output json --output-dir "$logs/cycling" --journal "$logs/cycling/journal"
step journal-clean 0 "$lf" journal "$logs/mixed/journal"
step journal-missing 1 "$lf" journal "$logs/does-not-exist"
step output-dir-missing 1 "$lf" stress --test sort --duration 1s --output json --output-dir "$logs/does-not-exist"

step explore 0 "$lf" explore --objective frequency.busy_ticks:rate:higher \
  --candidate one:sort:1 --candidate all:sort:2 --duration 4s --replicates 1 \
  --final-replicates 2 --reference-replicates 1 "${ceil[@]}"

# An objective on a metric no machine has is refused before anything runs.
step explore-refused 1 "$lf" explore --objective nosuch.metric:max:higher --candidate a:sort:1

# The controller killed: no worker may outlive it, and the journal must say how it ended.
killed_ok=1
mkdir -p "$logs/killed"
"$lf" stress --test sort --duration 120s "${ceil[@]}" --journal "$logs/killed/journal" > "$logs/killed.log" 2>&1 &
controller=$!
sleep 8
before="$(pgrep -P "$controller" | wc -l)"
kill -KILL "$controller"
wait "$controller" 2> /dev/null
sleep 2
left=0
for pid in $(pgrep -x "$(basename "$lf")" || true); do
  # A process of this binary that is a worker of the killed controller.
  if grep -q -- "--supervisor-pid $controller " <<< "$(tr '\0' ' ' < "/proc/$pid/cmdline" 2> /dev/null)"; then
    left=$((left + 1))
  fi
done
"$lf" journal "$logs/killed/journal" > "$logs/killed-journal.log" 2>&1
journal_code=$?
grep -q 'ended abnormally' "$logs/killed-journal.log" || killed_ok=0
[ "$left" -eq 0 ] || killed_ok=0
[ "$before" -gt 0 ] || killed_ok=0
if [ "$killed_ok" -eq 1 ] && [ "$journal_code" -eq 0 ]; then
  rows+="| controller-killed | SIGKILL the controller 8 s in | workers left 0 | $left (of $before) | journal: ended abnormally | - | PASS |"$'\n'
  echo "PASS  controller-killed (workers left $left of $before)"
else
  failures=$((failures + 1))
  rows+="| controller-killed | SIGKILL the controller 8 s in | workers left 0 | $left (of $before) | journal exit $journal_code | - | FAIL |"$'\n'
  echo "FAIL  controller-killed (workers left $left of $before, journal exit $journal_code)"
fi

# VALIDATE_SYSFS names another tree for /sys (a copy made by capture-sysfs.sh); unset, the machine's own.
sysfs="${VALIDATE_SYSFS:-/sys}"
# record NAME STATUS WANTED GOT NOTE: one row of the table, for the measurements that are not one command
record() {
  local id="$1" status="$2" want="$3" got="$4" note="$5"
  [ "$status" != FAIL ] || failures=$((failures + 1))
  rows+="| $id | $note | $want | $got | - | - | $status |"$'\n'
  echo "$status  $id ($note)"
}
env_file="$logs/results.env"
{
  echo "label=$label"
  echo "flavour=$flavour"
  echo "arch=$(uname -m)"
  echo "quick=$quick"
  echo "ceiling=${ceiling:-none}"
  echo "sensor_readable=$sensor"
} > "$env_file"

# ---- the cache line the topology publishes (research page 4) --------------------
{
  echo '$ cat "$sysfs"/devices/system/cpu/cpu0/cache/index*/coherency_line_size'
  for f in "$sysfs"/devices/system/cpu/cpu0/cache/index*/coherency_line_size; do
    [ -r "$f" ] && echo "$f: $(cat "$f" 2>&1)"
  done
  echo '$ distinct values over every CPU'
  cat "$sysfs"/devices/system/cpu/cpu*/cache/index*/coherency_line_size 2> /dev/null | sort -n | uniq -c
} > "$logs/cache-line.log" 2>&1
line_sizes="$(cat "$sysfs"/devices/system/cpu/cpu*/cache/index*/coherency_line_size 2> /dev/null | sort -nu | tr '\n' ' ' | sed 's/ $//')"
echo "cache_line_bytes=${line_sizes:-none published}" >> "$env_file"
echo "selftest_exit=$(grep -m1 '^| selftest |' <<< "$rows" | awk -F'|' '{gsub(/ /,"",$5); print $5}')" >> "$env_file"
stress_started=$([ -s "$logs/capabilities.log" ] && grep -q '^verdict:' "$logs/capabilities.log" && echo yes || echo no)
echo "stress_starts=$stress_started" >> "$env_file"

# ---- the sensors (research page 5) -------------------------------------------------
sentinels=0
if [ "$sensor" -eq 1 ]; then
  mkdir -p "$logs/sensors"
  # Before anything loads the machine: how long each sensor file takes to read, back to back.
  sensor_read_latency "$logs/sensors/latency.csv"
  slowest_ms="$(awk -F, 'NR>1 && $5 + 0 > m {m = $5} END {printf "%d", m / 1000}' "$logs/sensors/latency.csv")"
  slow_files="$(awk -F, 'NR>1 && $5 + 0 >= 50000 {n++} END {print n + 0}' "$logs/sensors/latency.csv")"
  {
    echo "sensor_slowest_read_ms=$slowest_ms"
    echo "sensor_files_slower_than_50_ms=$slow_files"
    echo "sensor_files_not_measured=$latency_unmeasured"
  } >> "$env_file"
  {
    echo '$ every hwmon and thermal-zone file the kernel gives a temperature, with its value'
    for f in "$sysfs"/class/hwmon/hwmon*/name "$sysfs"/class/hwmon/hwmon*/temp*_* "$sysfs"/class/hwmon/hwmon*/update_interval \
      "$sysfs"/class/thermal/thermal_zone*/type "$sysfs"/class/thermal/thermal_zone*/temp "$sysfs"/class/thermal/thermal_zone*/trip_point_*; do
      [ -e "$f" ] && echo "$f: $(cat "$f" 2>&1)"
    done
    echo '$ resolved chips'
    for d in "$sysfs"/class/hwmon/hwmon*; do [ -e "$d" ] && echo "$d -> $(readlink -f "$d")"; done
  } > "$logs/sensors/dump.log" 2>&1
  # Readings once a second: ten seconds idle, then thirty under load. A reading is
  # millidegrees; the file name says which sensor it came from.
  sample_temperatures() { # OUTPUT SECONDS
    local end=$((SECONDS + $2)) f
    : > "$1"
    while [ "$SECONDS" -lt "$end" ]; do
      for f in "$sysfs"/class/hwmon/hwmon*/temp*_input "$sysfs"/class/thermal/thermal_zone*/temp; do
        [ -r "$f" ] && echo "$(date -u +%s),$f,$(cat "$f" 2> /dev/null)" >> "$1"
      done
      sleep 1
    done
  }
  sample_temperatures "$logs/sensors/idle.csv" 10
  sample_temperatures "$logs/sensors/load.csv" 32 &
  sampler=$!
  sleep 1
  "$lf" stress --test dense_linear --duration 30s "${ceil[@]}" > "$logs/sensors/load-run.log" 2>&1
  load_code=$?
  wait "$sampler"
  record sensors-load-run "$([ "$load_code" -eq 0 ] && echo PASS || echo FAIL)" 0 "$load_code" "30 s of dense_linear with every temperature read once a second"
  # Per sensor: the lowest and highest reading idle and under load, in degrees.
  awk -F, 'FNR==1 {phase = (FILENAME ~ /\/idle\.csv$/) ? "idle" : "load"}
    $3 ~ /^-?[0-9]+$/ {v = $3 / 1000; key = $2
      if (!((phase, key) in lo) || v < lo[phase, key]) lo[phase, key] = v
      if (!((phase, key) in hi) || v > hi[phase, key]) hi[phase, key] = v
      seen[key] = 1}
    END {
         for (k in seen) printf "%s,%s,%s,%s,%s\n", k, lo["idle", k], hi["idle", k], lo["load", k], hi["load", k]}' \
    "$logs/sensors/idle.csv" "$logs/sensors/load.csv" | sort > "$logs/sensors/summary.body"
  { echo "sensor,idle_min_c,idle_max_c,load_min_c,load_max_c"; cat "$logs/sensors/summary.body"; } > "$logs/sensors/summary.csv"
  rm -f "$logs/sensors/summary.body"
  # A reading outside -20..150 C is a sentinel or a fault, not a temperature.
  sentinels="$(awk -F, 'NR>1 && ($2 + 0 < -20 || $3 + 0 > 150 || $5 + 0 > 150 || $4 + 0 < -20) {n++} END {print n + 0}' "$logs/sensors/summary.csv")"
  idle_max="$(awk -F, 'NR>1 && $3 + 0 >= -20 && $3 + 0 <= 150 && $3 + 0 > m {m = $3} END {printf "%d", m}' "$logs/sensors/summary.csv")"
  {
    echo "sensors_listed=$(($(wc -l < "$logs/sensors/summary.csv") - 1))"
    echo "sensor_sentinels=$sentinels"
    echo "idle_max_c=$idle_max"
    echo "load_max_c=$(awk -F, 'NR>1 && $5 + 0 <= 150 && $5 + 0 > m {m = $5} END {printf "%d", m}' "$logs/sensors/summary.csv")"
  } >> "$env_file"

  # A ceiling no machine reaches runs; one at the idle temperature is refused before any worker starts.
  step ceiling-150-runs 0 --clean "$lf" stress --test sort --duration 3s --max-temperature 150
  if [ "$idle_max" -ge 3 ]; then
    below=$((idle_max - 1))
    above=$((idle_max + 10))
    step "ceiling-below-idle-refused" 1 "$lf" stress --test sort --duration 3s --max-temperature "$below"
    grep -q 'already at its ceiling' "$logs/ceiling-below-idle-refused.log" || {
      record ceiling-below-idle-words FAIL "already at its ceiling" none "the refusal does not name the ceiling"
    }
    step "ceiling-above-idle-runs" 0 --clean "$lf" stress --test sort --duration 3s --max-temperature "$above"
    echo "ceiling_probe=idle ${idle_max} C: refused at $below, ran at $above" >> "$env_file"
  else
    echo "validate-machine: the idle maximum ($idle_max C) is not a plausible temperature; the idle-ceiling checks are skipped" >&2
    echo "ceiling_probe=skipped (implausible idle reading $idle_max C)" >> "$env_file"
  fi
  step ceiling-1-refused 1 "$lf" stress --test sort --duration 3s --max-temperature 1
else
  echo "NOTE  sensors: not available on this machine (no temperature the tool can read); the sensor steps are skipped"
  echo "sensors_listed=0" >> "$env_file"
  echo "ceiling_probe=not available on this machine" >> "$env_file"
  {
    echo '$ ls "$sysfs"/class/hwmon "$sysfs"/class/thermal'
    ls "$sysfs"/class/hwmon "$sysfs"/class/thermal 2>&1
  } > "$logs/sensors-none.log"
fi

# ---- the stop latency of every workload (research page 2) ----------------------------
mkdir -p "$logs/stop-latency"
echo "workload,sigint_to_exit_ms,first_worker_exit_ms,last_worker_exit_ms,run_ended_ms,exit,verdict" > "$logs/stop-latency.csv"
latency_max=0
latency_worst=""
load_at_start="$(cut -d' ' -f1-3 /proc/loadavg 2> /dev/null)"
for w in adaptive_mesh compression dense_linear fft graph monte_carlo particles raytrace sort sparse stencil mixed cycling; do
  llog="$logs/stop-latency/$w.log"
  case "$w" in
    mixed) shape=(--rotation 5s) ;;
    cycling) shape=(--workload dense_linear --dwell 5s) ;;
    *) shape=() ;;
  esac
  "$lf" stress --test "$w" --duration 120s "${shape[@]}" "${ceil[@]}" > "$llog" 2>&1 &
  lpid=$!
  for _ in $(seq 1 120); do
    grep -q '^\[' "$llog" 2> /dev/null && break
    sleep 0.25
  done
  sleep 2
  t0="$(now_ns)"
  kill -INT "$lpid" 2> /dev/null
  wait "$lpid"
  lcode=$?
  t1="$(now_ns)"
  wall_ms=$(((t1 - t0) / 1000000))
  read -r first last ended < <(awk '
    /^\[[0-9.]+ s\] SIGINT received/ {gsub(/[\[ s\]]/, "", $1); t = $1 + 0; next}
    t != "" && /^\[[0-9.]+ s\] worker [0-9]+ .*(exited|killed)/ {s = $1; gsub(/[\[ s\]]/, "", s); d = (s - t) * 1000
      if (f == "" || d < f) f = d; if (d > l) l = d}
    /^run ended after/ {e = $4; sub(/s$/, "", e); r = e}
    END {printf "%d %d %d\n", f, l, (r != "" && t != "") ? (r - t) * 1000 : -1}' "$llog")
  lverdict="$(grep -m1 '^verdict:' "$llog" | sed 's/^verdict: //')"
  echo "$w,$wall_ms,$first,$last,$ended,$lcode,${lverdict:-none}" >> "$logs/stop-latency.csv"
  lok=PASS
  { [ "$lcode" -eq 130 ] && [ "$wall_ms" -le 12000 ]; } || lok=FAIL
  [ "$wall_ms" -le "$latency_max" ] || { latency_max=$wall_ms; latency_worst=$w; }
  [ "$lok" = PASS ] || failures=$((failures + 1))
  rows+="| stop-latency-$w | SIGINT 2 s after the first line | 130 within 12 s | $lcode in $wall_ms ms | ${lverdict:-none} | - | $lok |"$'\n'
  echo "$lok  stop-latency-$w (exit $lcode, ${wall_ms} ms from SIGINT to exit)"
done
{
  echo "stop_latency_max_ms=$latency_max"
  echo "stop_latency_worst=$latency_worst"
  echo "load_at_stop_latency=$load_at_start"
} >> "$env_file"

# ---- the setup window: how soon after the start a SIGINT is caught (research page 3) ---------
# A SIGINT before the handler is installed has the default action (no report). The first delay
# at which the run reports "SIGINT received" is an upper bound of that window on this machine.
setup_window=">2000"
for delay in 0.01 0.02 0.05 0.1 0.2 0.5 1 2; do
  "$lf" stress --test sort --duration 30s "${ceil[@]}" > "$logs/setup-window.log" 2>&1 &
  spid=$!
  sleep "$delay"
  kill -INT "$spid" 2> /dev/null
  wait "$spid" 2> /dev/null
  if grep -q 'SIGINT received' "$logs/setup-window.log"; then
    setup_window="$(awk -v d="$delay" 'BEGIN {printf "%d", d * 1000}')"
    break
  fi
done
echo "setup_window_ms=$setup_window" >> "$env_file"
echo "NOTE  setup window: a SIGINT $setup_window ms after the start is caught and reported"

# ---- T11: the thermal searches (docs/hardware-validation.md 6.1) --------------------------
t11_status="not available on this machine"
if [ "$sensor" -eq 1 ] && [ "$searches" -gt 0 ]; then
  mkdir -p "$logs/t11"
  cpus="$(nproc)"
  metric=""
  probe_args=(--candidate a:sort:1 --duration 1s --replicates 1 --final-replicates 2 --reference-replicates 1)
  if "$lf" explore --objective thermal.package:max:higher "${probe_args[@]}" "${ceil[@]}" > "$logs/t11/probe-package.log" 2>&1; then
    metric="thermal.package"
  else
    chosen=""
    for z in /sys/class/thermal/thermal_zone*; do
      [ -r "$z/type" ] || continue
      if grep -qiE 'cpu|x86_pkg|soc|package' "$z/type"; then chosen="${z##*thermal_zone}"; break; fi
      [ -n "$chosen" ] || first="${z##*thermal_zone}"
    done
    chosen="${chosen:-${first:-}}"
    if [ -n "$chosen" ] && "$lf" explore --objective "thermal.zone@$chosen:max:higher" "${probe_args[@]}" "${ceil[@]}" > "$logs/t11/probe-zone.log" 2>&1; then
      metric="thermal.zone@$chosen"
    fi
  fi
  if [ -z "$metric" ]; then
    t11_status="not available on this machine (no series the search can use; see t11/probe-*.log)"
  else
    echo "T11: $searches search(s) on $metric, $cpus CPU(s); each search takes about 30 to 90 minutes"
    for i in $(seq 1 "$searches"); do
      "$lf" explore --objective "$metric:max:higher" \
        --settle "$metric" --settle-window 30s --settle-max 300s \
        --candidate dense-1:dense_linear:1 --candidate "dense-all:dense_linear:$cpus" \
        --candidate dense-1-pinned:dense_linear:1:0 --candidate sort-1:sort:1 \
        --candidate "sort-all:sort:$cpus" --candidate sort-1-pinned:sort:1:0 \
        --duration 120s --replicates 2 --final-replicates 4 --reference-replicates 3 --interleave 2 \
        "${ceil[@]}" > "$logs/t11/search-$i.txt" 2>&1
      echo "     search $i exit $? ($(grep -m1 '^worst case:' "$logs/t11/search-$i.txt" | cut -c1-80))"
    done
    t11_helper="$(helper check-t11.sh)"
    if [ -n "$t11_helper" ] && [ "$searches" -ge 2 ]; then
      "$t11_helper" "$logs"/t11/search-*.txt > "$logs/t11/verdict.txt" 2>&1
      t11_code=$?
      t11_status="$(head -1 "$logs/t11/verdict.txt") (metric $metric, $searches searches, check-t11 exit $t11_code)"
      [ "$searches" -ge 5 ] || t11_status="$t11_status; fewer than five searches: not the criterion"
      [ "$t11_code" -eq 0 ] || [ "$t11_code" -eq 1 ] || failures=$((failures + 1))
    else
      t11_status="searches run, not checked (check-t11.sh was not found beside this script)"
    fi
  fi
elif [ "$sensor" -eq 1 ]; then
  t11_status="not run (--quick or --searches 0); run without --quick for the criterion"
fi
echo "t11=$t11_status" >> "$env_file"
echo "NOTE  T11: $t11_status"

# ---- the loader's refusal on an old userspace (section 5, the negative control) ---------------
if [ -n "$negative" ]; then
  "$negative" --version > "$logs/negative-control.log" 2>&1
  neg_code=$?
  {
    echo "exit code $neg_code"
    echo '$ ldd --version'; ldd --version 2>&1 | head -1
  } >> "$logs/negative-control.log"
  echo "negative_control=exit $neg_code: $(head -1 "$logs/negative-control.log" | cut -c1-120)" >> "$env_file"
  echo "NOTE  negative control: exit $neg_code (a loader refusal is expected on a userspace older than Ubuntu 24.04; either result is information)"
fi

# ---- the soak, when asked ---------------------------------------------------
soak_text=""
if [ "$soak_hours" -gt 0 ]; then
  mkdir -p "$logs/soak"
  "$lf" stress --test mixed --duration "${soak_hours}${VALIDATE_SOAK_UNIT:-h}" --rotation 60s --sample-interval 10s "${ceil[@]}" \
    --journal "$logs/soak/journal" --output json --output-dir "$logs/soak" > "$logs/soak.log" 2>&1 &
  soak_pid=$!
  echo "time_utc,rss_kib,fds,threads,processes" > "$logs/soak-monitor.csv"
  while kill -0 "$soak_pid" 2> /dev/null; do
    if [ -r "/proc/$soak_pid/status" ]; then
      rss="$(awk '/^VmRSS:/ {print $2}' "/proc/$soak_pid/status")"
      threads="$(awk '/^Threads:/ {print $2}' "/proc/$soak_pid/status")"
      fds="$(find "/proc/$soak_pid/fd" -mindepth 1 2> /dev/null | wc -l)"
      procs="$(pgrep -P "$soak_pid" | wc -l)"
      echo "$(date -u +%H:%M:%S),${rss:-0},$fds,${threads:-0},$procs" >> "$logs/soak-monitor.csv"
    fi
    sleep "${VALIDATE_SOAK_POLL:-60}"
  done
  wait "$soak_pid"
  soak_code=$?
  # Compare the sample five minutes in (warm) with the last: growth is the finding.
  read -r first_rss first_fds first_threads < <(awk -F, 'NR==7 {print $2, $3, $4}' "$logs/soak-monitor.csv")
  read -r last_rss last_fds last_threads < <(awk -F, 'END {print $2, $3, $4}' "$logs/soak-monitor.csv")
  max_rss="$(awk -F, 'NR>1 && $2>m {m=$2} END {print m+0}' "$logs/soak-monitor.csv")"
  verdict_line="$(grep -m1 '^verdict:' "$logs/soak.log" || echo 'verdict: none printed')"
  soak_ok=PASS
  [ "$soak_code" -eq 0 ] || soak_ok=FAIL
  grep -q '^verdict: clean$' "$logs/soak.log" || soak_ok=FAIL
  if [ -z "${first_rss:-}" ] || [ -z "${last_rss:-}" ]; then
    soak_ok=FAIL
  else
    [ "$last_rss" -le $((first_rss + first_rss / 10 + 4096)) ] || soak_ok=FAIL
    [ "$last_fds" -le "$first_fds" ] || soak_ok=FAIL
    [ "$last_threads" -le "$first_threads" ] || soak_ok=FAIL
  fi
  [ "$soak_ok" = PASS ] || failures=$((failures + 1))
  soak_text="Soak of ${soak_hours} h, mixed workload, rotation 60 s: exit $soak_code, $verdict_line.
Controller at the sixth sample (about five minutes in) and at the end: resident ${first_rss:-?} -> ${last_rss:-?} KiB (peak $max_rss), descriptors ${first_fds:-?} -> ${last_fds:-?}, threads ${first_threads:-?} -> ${last_threads:-?}. Result: $soak_ok. The samples are in soak-monitor.csv."
  echo "$soak_ok  soak ($soak_text)"
  echo "soak=$soak_ok ${soak_hours} h (rss ${first_rss:-?} -> ${last_rss:-?} KiB, fds ${first_fds:-?} -> ${last_fds:-?}, threads ${first_threads:-?} -> ${last_threads:-?})" >> "$env_file"
fi

echo "failures=$failures" >> "$env_file"
{
  echo "version=$("$lf" --version 2>&1 | head -1)"
  echo "digest=$(head -1 "$logs/selftest-digest.log" 2> /dev/null)"
  echo "selftest=$(grep -E '^selftest (passed|FAILED)' "$logs/selftest.log" 2> /dev/null | cut -d. -f1 | head -1)"
  echo "report=$name.md"
} >> "$env_file"

# ---- the results file -------------------------------------------------------
digest="$(head -1 "$logs/selftest-digest.log" 2> /dev/null)"
version_text="$("$lf" --version 2>&1)"
sha="$(sha256sum "$lf" | cut -d' ' -f1)"
{
  echo "# Hardware validation: $label, $flavour artifact"
  echo
  echo "**Written:** $(date -u '+%Y-%m-%d %H:%M UTC') (script part; the sections marked OWNER are filled in by hand)"
  echo "**Machine label:** $label"
  echo "**Artifact:** $flavour, $version_text, sha256 $sha"
  echo "**Architecture:** $(uname -m)"
  echo "**Selftest:** $(grep -E '^selftest (passed|FAILED)' "$logs/selftest.log" 2> /dev/null | cut -d. -f1 | head -1)"
  echo "**Selftest digest:** \`$digest\` (must be identical on x86-64 and ARM64 for one version)"
  echo "**Temperature ceiling:** $ceiling_text"
  echo "**Mode:** $([ "$quick" -eq 1 ] && echo 'quick (a first contact, not the validation)' || echo 'full')"
  echo "**Scripted steps:** $([ "$failures" -eq 0 ] && echo 'all passed' || echo "$failures FAILED")"
  echo
  echo "Raw outputs of every step are in the directory \`$name/\` beside this file."
  echo
  echo "## Scripted steps"
  echo
  echo "| Step | Command | Wanted exit | Exit | Verdict | UTC | Result |"
  echo "|---|---|---|---|---|---|---|"
  printf '%s' "$rows"
  echo
  if [ -n "$soak_text" ]; then
    echo "## Soak"
    echo
    echo "$soak_text"
    echo
  fi
  echo "## Measurements that settle open questions"
  echo
  echo "| Question | This machine's evidence | Where |"
  echo "|---|---|---|"
  echo "| Stop latency, SIGINT to exit (sets the emergency grace) | slowest workload: ${latency_worst:-none} at ${latency_max} ms; load average at the start $load_at_start | \`$name/stop-latency.csv\` |"
  echo "| Cache-line size the topology publishes (selftest assumes 64) | ${line_sizes:-none published}; \`stress\` starts: $stress_started | \`$name/cache-line.log\` |"
  if [ "$sensor" -eq 1 ]; then
    echo "| Sensors: which misreport (per-sensor exclusion) | $(($(wc -l < "$logs/sensors/summary.csv") - 1)) sensor file(s), $sentinels implausible (outside -20..150 C) | \`$name/sensors/summary.csv\`, \`dump.log\` |"
    echo "| Ceiling just above and below the idle temperature | $(grep '^ceiling_probe=' "$env_file" | cut -d= -f2-) | \`$name/ceiling-*.log\` |"
  else
    echo "| Sensors and the ceiling checks | not available on this machine (no temperature the tool can read) | \`$name/sensors-none.log\` |"
  fi
  echo "| T11: the same worst case in five searches | $t11_status | \`$name/t11/\` |"
  echo
  echo "## Machine and artifact"
  echo
  echo '```text'
  sed -n '2p' "$logs/machine.log"
  grep -m1 '^PRETTY_NAME' "$logs/machine.log"
  grep -E '^(Architecture|Model name|CPU\(s\)|Thread\(s\) per core|Core\(s\) per socket|Socket\(s\)):' "$logs/machine.log"
  echo '```'
  echo
  echo '```text'
  cat "$logs/artifact.log"
  echo '```'
  echo
  echo "## Capability report of this machine"
  echo
  echo '```text'
  sed -n '/^telemetry capability/,/^loadforge /p' "$logs/capabilities.log" | grep -v '^loadforge ' | grep -E '^telemetry|^  [a-z]+: '
  echo '```'
  echo
  echo "## OWNER: the medium and the observations"
  echo
  echo "- Booted from (live medium, its version, how it was booted; or the installed system):"
  echo "- How the artifact reached the machine (USB stick, network), and the sha256 checked there against the release's SHA256SUMS:"
  echo "- Cooling and ambient (fans heard, laptop on a table, room temperature):"
  echo "- Temperatures seen (idle, under the mixed run, peak) and with what tool:"
  echo "- Anything odd on the console, in dmesg, or on the machine (a fan that changed, a throttle, a shutdown):"
  echo "- Any step above that failed, and what you did about it:"
  echo
  echo "## OWNER: verdict for this machine and artifact"
  echo
  echo "- [ ] Every scripted step passed (or each failure is explained above and filed as an issue)."
  echo "- [ ] No unexplained finding, corrected error, or timed-out worker in any run."
  echo "- [ ] Observations above are filled in."
} > "$report"

echo
echo "results: $report"
[ "$failures" -eq 0 ]
