#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The one command of the hardware validation on one machine (docs/hardware-validation.md
# section 1): given a release tarball (or a binary, or a build directory), it runs the whole
# checklist non-interactively, writes everything under one timestamped directory, and packs it
# into a single tarball to copy off the machine. It never needs the network.
#
#   validate-all.sh --artifact FILE|--binary FILE|--build-dir DIR --label MACHINE
#                   (--max-temperature C | --no-ceiling)
#                   [--quick] [--out DIR] [--soak-hours H] [--searches N]
#                   [--negative-control BINARY] [--dry-run]
#
#   --artifact   loadforge-VERSION-linux-ARCH-static.tar.gz or ...-dynamic.tar.gz, as built by
#                packaging/build-release.sh. A SHA256SUMS file beside it is checked.
#   --binary     a loadforge binary (the .deb's /usr/bin/loadforge, or one unpacked by hand).
#   --build-dir  a build tree that holds loadforge (the machine is validated with what you built).
#   --label      a short name for the machine, letters digits and '-': "thinkpad-t14".
#   --max-temperature C | --no-ceiling   the tool has no default ceiling, so one of the two is
#                required: the loads stop when any sensor reads C degrees or more, or you accept
#                running without one (the results say so). A machine with no readable
#                temperature cannot hold a ceiling and is refused unless --no-ceiling is given.
#   --quick      a first contact, in minutes; the full mode adds the long runs.
#   --soak-hours H   the mixed run of M5 criterion 1 and the soak (default 5 in full mode, none
#                with --quick).
#   --searches N     the T11 searches on a machine with a readable temperature (default 5 in
#                full mode, none with --quick).
#   --negative-control BINARY   the dynamic binary to try on an old userspace (section 5).
#   --dry-run    say what would run and how long it takes, and stop.
#
# Results: OUT/validation-LABEL-YYYY-MM-DD-HHMM-UTC/ (default OUT is ./validation-results) holds the
# results file and the logs of validate-machine.sh, fixture-LABEL/ (tools/capture-sysfs.sh),
# and the summary m7-summary-<stamp>.md; the same directory packed is OUT/validation-LABEL-<stamp>.tar.gz.
#
# Exit code: 0 every scripted step passed; 1 one did not (the results file says which);
# 2 usage, or something the machine lacks (said, with what to do).
set -uo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

usage() {
  awk 'NR >= 4 && /^#/ {print} /^set /{exit}' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2
  exit 2
}
die() {
  echo "validate-all: $*" >&2
  exit 2
}

artifact=""
binary=""
build_dir=""
label=""
out="./validation-results"
quick=0
dry=0
ceiling=""
no_ceiling=0
soak=""
searches=""
negative=""
while [ $# -gt 0 ]; do
  case "$1" in
    --artifact) [ $# -ge 2 ] || usage; artifact="$2"; shift 2 ;;
    --binary) [ $# -ge 2 ] || usage; binary="$2"; shift 2 ;;
    --build-dir) [ $# -ge 2 ] || usage; build_dir="$2"; shift 2 ;;
    --label) [ $# -ge 2 ] || usage; label="$2"; shift 2 ;;
    --out) [ $# -ge 2 ] || usage; out="$2"; shift 2 ;;
    --quick) quick=1; shift ;;
    --dry-run) dry=1; shift ;;
    --max-temperature) [ $# -ge 2 ] || usage; ceiling="$2"; shift 2 ;;
    --no-ceiling) no_ceiling=1; shift ;;
    --soak-hours) [ $# -ge 2 ] || usage; soak="$2"; shift 2 ;;
    --searches) [ $# -ge 2 ] || usage; searches="$2"; shift 2 ;;
    --negative-control) [ $# -ge 2 ] || usage; negative="$2"; shift 2 ;;
    -h | --help) usage ;;
    *) usage ;;
  esac
done

sources=0
[ -z "$artifact" ] || sources=$((sources + 1))
[ -z "$binary" ] || sources=$((sources + 1))
[ -z "$build_dir" ] || sources=$((sources + 1))
[ "$sources" -eq 1 ] || die "give exactly one of --artifact, --binary, --build-dir"
[ -n "$label" ] || die "--label is required (a short name for this machine)"
[[ "$label" =~ ^[A-Za-z0-9-]+$ ]] || die "the label is letters, digits and '-'"
if [ -n "$ceiling" ] && [ "$no_ceiling" -eq 1 ]; then die "--max-temperature and --no-ceiling contradict each other"; fi
if [ -z "$ceiling" ] && [ "$no_ceiling" -eq 0 ]; then
  echo "validate-all: LoadForge has no default temperature ceiling, so say one:" >&2
  echo "  --max-temperature C   (for example 85: a load stops when any sensor reads C degrees or more)" >&2
  echo "  --no-ceiling          (you accept running without one; the results say so)" >&2
  exit 2
fi
if [ -n "$ceiling" ] && { ! [[ "$ceiling" =~ ^[0-9]+$ ]] || [ "$ceiling" -lt 30 ] || [ "$ceiling" -gt 150 ]; }; then
  die "--max-temperature is a whole number of degrees Celsius from 30 to 150"
fi
[ -n "$soak" ] || { if [ "$quick" -eq 1 ]; then soak=0; else soak=5; fi; }
[ -n "$searches" ] || { if [ "$quick" -eq 1 ]; then searches=0; else searches=5; fi; }
[[ "$soak" =~ ^[0-9]+$ ]] || die "--soak-hours is a whole number"
[[ "$searches" =~ ^[0-9]+$ ]] || die "--searches is a whole number"

# ---- what this machine must have -----------------------------------------------------
[ "$(uname -s)" = Linux ] || die "this is for Linux; this is $(uname -s)"
missing=()
for tool in bash tar gzip sha256sum awk sed grep find sort date nproc pgrep mktemp; do
  command -v "$tool" > /dev/null 2>&1 || missing+=("$tool")
done
[ "${#missing[@]}" -eq 0 ] || die "these tools are missing from this machine: ${missing[*]}. Install them (on a live medium the package is usually procps for pgrep, coreutils for the rest) and run again."
[ -x "$here/validate-machine.sh" ] || die "validate-machine.sh is not beside this script ($here): copy the scripts together"
capture="$here/capture-sysfs.sh"
[ -x "$capture" ] || capture="$here/../tools/capture-sysfs.sh"
summarize="$here/summarize-validation.sh"
[ -x "$summarize" ] || summarize="$here/../tools/summarize-validation.sh"
[ -x "$capture" ] || echo "validate-all: capture-sysfs.sh was not found; the machine's fixture will not be captured" >&2
[ -x "$summarize" ] || echo "validate-all: summarize-validation.sh was not found; no summary will be written" >&2

# ---- the artifact -------------------------------------------------------------------
flavour=""
if [ -n "$artifact" ]; then
  [ -f "$artifact" ] || die "$artifact is not a file"
  case "$(basename "$artifact")" in
    *-static.tar.gz) flavour=static ;;
    *-dynamic.tar.gz) flavour=dynamic ;;
    *) die "$(basename "$artifact") is not a loadforge-VERSION-linux-ARCH-static|dynamic.tar.gz tarball" ;;
  esac
  sums="$(ls "$(dirname "$artifact")"/*SHA256SUMS 2> /dev/null | head -1)"
  if [ -n "$sums" ]; then
    if (cd "$(dirname "$artifact")" && grep -F "$(basename "$artifact")" "$sums" | sha256sum -c - > /dev/null 2>&1); then
      echo "checksum: $(basename "$artifact") matches $(basename "$sums")"
    else
      die "the checksum of $(basename "$artifact") does not match $(basename "$sums"): the file was damaged on the way. Copy it again."
    fi
  else
    echo "checksum: no SHA256SUMS beside the artifact; not checked (copy it next to the tarball to check)"
  fi
elif [ -n "$binary" ]; then
  [ -x "$binary" ] || die "$binary is not an executable"
  # Recorded, not checked: the installed package, else what the file says it is.
  if [ "$binary" = /usr/bin/loadforge ]; then
    flavour=deb
  elif ! command -v readelf > /dev/null 2>&1; then
    flavour=build
  elif grep -q INTERP <<< "$(readelf -l "$binary" 2> /dev/null)"; then
    flavour=dynamic
  else
    flavour=static
  fi
else
  [ -d "$build_dir" ] || die "$build_dir is not a directory"
  binary="$(find "$build_dir" -maxdepth 3 -name loadforge -type f -perm -u+x 2> /dev/null | head -1)"
  [ -n "$binary" ] || die "no loadforge executable under $build_dir: build it first"
  flavour=build
fi

# ---- the plan and how long it takes ------------------------------------------------------
if [ "$quick" -eq 1 ]; then
  seconds=5
  mode="quick (a first contact)"
else
  seconds=60
  mode="full"
fi
# Seconds: the fixed steps, eleven workloads, two schedules of three times that, the kill and
# explore steps, 13 stop-latency samples of about 5 s, then the soak and the searches.
base=$((60 + 11 * (seconds + 3) + 2 * (3 * seconds + 3) + 13 * 5 + 40))
total=$((base + soak * 3600))
searches_text=""
if [ "$searches" -gt 0 ]; then searches_text=" plus $searches thermal search(es) of 30 to 90 minutes each on a machine with a readable temperature"; fi
human() { awk -v s="$1" 'BEGIN {if (s < 5400) printf "about %d minutes", (s + 59) / 60; else printf "about %.1f hours", s / 3600}'; }
echo "validate-all: machine $label, mode $mode"
echo "  binary:   ${binary:-from the tarball}"
echo "  ceiling:  $([ -n "$ceiling" ] && echo "$ceiling C" || echo "NONE (--no-ceiling)")"
echo "  expected: $(human "$total")${searches_text}"
echo "  steps:    selftest, the checklist's commands, eleven workloads, mixed, cycling, journal, explore,"
echo "            controller killed, cache line, sensors and the ceiling checks, stop latency of every"
echo "            workload, setup window$([ "$searches" -gt 0 ] && echo ", T11 searches")$([ "$soak" -gt 0 ] && echo ", ${soak}-hour mixed run and soak"), sysfs capture, summary, tarball"
if [ "$dry" -eq 1 ]; then
  echo "validate-all: --dry-run: nothing was run"
  exit 0
fi

stamp="$(date -u +%Y-%m-%d-%H%M-UTC)"
mkdir -p "$out" || die "cannot create $out"
out="$(cd "$out" && pwd)"
results="$out/validation-$label-$stamp"
[ ! -e "$results" ] || die "$results exists already (a second run in the same minute): wait a minute, or give another --out"
mkdir -p "$results" || die "cannot create $results"

if [ -n "$artifact" ]; then
  mkdir -p "$results/artifact"
  tar -xzf "$artifact" -C "$results/artifact" || die "cannot unpack $artifact"
  binary="$(find "$results/artifact" -maxdepth 3 -name loadforge -type f | head -1)"
  [ -n "$binary" ] || die "no loadforge in $artifact"
fi
binary="$(cd "$(dirname "$binary")" && pwd)/$(basename "$binary")"
echo "validate-all: results in $results"

args=(--binary "$binary" --label "$label" --flavour "$flavour" --out "$results" --searches "$searches")
[ "$quick" -eq 0 ] || args+=(--quick)
[ -z "$ceiling" ] || args+=(--max-temperature "$ceiling")
[ "$no_ceiling" -eq 0 ] || args+=(--no-ceiling)
[ "$soak" -eq 0 ] || args+=(--soak-hours "$soak")
[ -z "$negative" ] || args+=(--negative-control "$negative")

started="$(date -u +%s)"
"$here/validate-machine.sh" "${args[@]}" 2>&1 | tee "$results/console.log"
code=${PIPESTATUS[0]}
if [ "$code" -eq 2 ]; then
  echo "validate-all: validate-machine.sh refused to run (see above); nothing was packed" >&2
  rm -rf "$results"
  exit 2
fi

if [ -x "$capture" ]; then
  "$capture" --out "$results/fixture-$label" --label "$label" 2>&1 | tee -a "$results/console.log"
fi
if [ -x "$summarize" ]; then
  "$summarize" --out "$results" "$results" 2>&1 | tee -a "$results/console.log"
fi

tarball="$out/validation-$label-$stamp.tar.gz"
tar -czf "$tarball" -C "$out" "validation-$label-$stamp" || die "cannot write $tarball"
elapsed=$(($(date -u +%s) - started))
echo
echo "validate-all: done in $((elapsed / 60)) min $((elapsed % 60)) s; scripted steps: $([ "$code" -eq 0 ] && echo 'all passed' || echo 'SOME FAILED')"
echo "validate-all: copy this one file off the machine: $tarball"
exit "$code"
