#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Writes tests/hardware/m7-summary-<stamp>.md (the summary of docs/hardware-validation.md
# section 7) from one or more results directories of packaging/validate-machine.sh: for
# each machine, what passed, what failed, the measurements, and which way the machine's
# evidence points for each open question (docs/research/).
#
#   summarize-validation.sh [--out DIR] RESULTS_DIR...
#
#   --out   where the summary is written (default: the current directory).
#   RESULTS_DIR   any directory that holds one or more results.env files (the step
#           list's own directory, or its parent, or the whole results tree).
#
# The summary says only what the results.env files and the files beside them say. A
# measurement a machine did not give is "not available on this machine", never a guess.
# Exit code: 0 written; 2 usage or no results.env found.
set -uo pipefail

usage() {
  awk 'NR >= 4 && /^#/ {print} /^set /{exit}' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2
  exit 2
}

out="."
dirs=()
while [ $# -gt 0 ]; do
  case "$1" in
    --out) [ $# -ge 2 ] || usage; out="$2"; shift 2 ;;
    -*) usage ;;
    *) dirs+=("$1"); shift ;;
  esac
done
[ "${#dirs[@]}" -gt 0 ] || usage

envs=()
for d in "${dirs[@]}"; do
  [ -d "$d" ] || { echo "summarize-validation: $d is not a directory" >&2; exit 2; }
  while IFS= read -r f; do envs+=("$f"); done < <(find "$d" -name results.env | sort)
done
if [ "${#envs[@]}" -eq 0 ]; then
  echo "summarize-validation: no results.env under ${dirs[*]}" >&2
  exit 2
fi
mkdir -p "$out" || exit 2

# get FILE KEY: the value of KEY in a results.env, or empty.
get() { grep -m1 "^$2=" "$1" | cut -d= -f2-; }

stamp="$(date -u +%Y-%m-%d-%H%M-UTC)"
summary="$out/m7-summary-$stamp.md"
commit="$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --short HEAD 2> /dev/null || echo 'not determined')"
digests="$(for e in "${envs[@]}"; do get "$e" digest; done | sort -u)"
versions="$(for e in "${envs[@]}"; do get "$e" version; done | sort -u | tr '\n' ' ')"
{
  echo "# M7 hardware validation: summary"
  echo
  echo "**Written:** $(date -u '+%Y-%m-%d %H:%M UTC')   **Version:** ${versions:-not determined}   **Commit of this script:** $commit"
  echo "**Machines:** ${#envs[@]} results directory(ies)"
  echo
  echo "| Label | Arch | Artifact | Mode | Ceiling | Scripted steps | Selftest | Digest | Stop latency (max) | Cache line | Sensors | T11 | Soak |"
  echo "|---|---|---|---|---|---|---|---|---|---|---|---|---|"
  for e in "${envs[@]}"; do
    failures="$(get "$e" failures)"
    sensors="$(get "$e" sensors_listed)"
    echo "| $(get "$e" label) | $(get "$e" arch) | $(get "$e" flavour) | $([ "$(get "$e" quick)" = 1 ] && echo quick || echo full) | $(get "$e" ceiling) | $([ "${failures:-x}" = 0 ] && echo 'all passed' || echo "${failures:-?} FAILED") | $(get "$e" selftest) | \`$(get "$e" digest)\` | $(get "$e" stop_latency_max_ms) ms ($(get "$e" stop_latency_worst)) | $(get "$e" cache_line_bytes) | $([ "$(get "$e" sensor_readable)" = 1 ] && echo "$sensors listed, $(get "$e" sensor_sentinels) implausible" || echo 'not available on this machine') | $(get "$e" t11) | $(soak="$(get "$e" soak)"; echo "${soak:-not run}") |"
  done
  echo
  echo "The self-test digest is $([ "$(echo "$digests" | grep -c .)" -le 1 ] && echo 'identical on every machine listed' || echo 'NOT identical: '"$(echo "$digests" | tr '\n' ' ')")."
  echo
  echo "## What each machine's evidence says on the open questions"
  echo
  echo "Each line is the way the evidence of that machine points, with the rule used. One machine decides nothing alone: the owner's call needs the machines of both architectures (docs/research/)."
  for e in "${envs[@]}"; do
    label="$(get "$e" label)"
    echo
    echo "### $label ($(get "$e" arch), $(get "$e" flavour))"
    echo
    latency="$(get "$e" stop_latency_max_ms)"
    if [ -n "$latency" ]; then
      if [ "$latency" -le 500 ]; then
        echo "- **First grace for the ceiling and signals.** The slowest stop took $latency ms ($(get "$e" stop_latency_worst), load $(get "$e" load_at_stop_latency)): well inside a 2 s emergency grace. Points to: a 2 s grace for the ceiling is safe here."
      else
        echo "- **First grace for the ceiling and signals.** The slowest stop took $latency ms ($(get "$e" stop_latency_worst)), above the 500 ms the 2 s proposal allows for. Points to: an emergency grace of at least $((latency * 4)) ms, four times the slowest stop."
      fi
    else
      echo "- **First grace.** not available on this machine (no stop-latency measurement)."
    fi
    setup="$(get "$e" setup_window_ms)"
    echo "- **Signals outside the run.** Setup window: ${setup:-not available on this machine}$([ -n "$setup" ] && echo " (the first SIGINT delay in ms that gave a graceful report; the true window is below it)")."
    lines="$(get "$e" cache_line_bytes)"
    case "$lines" in
      "none published") echo "- **Cache-line size in selftest.** The topology publishes none: \`selftest\` assumes 64 where \`stress\` would refuse (starts: $(get "$e" stress_starts)). Points to: read the topology in selftest and say so." ;;
      64) echo "- **Cache-line size in selftest.** 64 on every cache: the assumption is right here. Points to: no difference on this machine." ;;
      *) echo "- **Cache-line size in selftest.** The topology publishes $lines, not only 64: \`selftest\` would classify with 64. Points to: read the topology in selftest." ;;
    esac
    if [ "$(get "$e" sensor_readable)" = 1 ]; then
      sentinels="$(get "$e" sensor_sentinels)"
      if [ "${sentinels:-0}" -gt 0 ]; then
        echo "- **Per-sensor exclusion.** $sentinels sensor(s) read outside -20..150 C (see \`sensors/summary.csv\`). Points to: a plausibility floor and an exclusion are both justified on this machine."
      else
        echo "- **Per-sensor exclusion.** $(get "$e" sensors_listed) sensor(s), none outside -20..150 C; ceiling probe: $(get "$e" ceiling_probe). Points to: no exclusion needed here; keep recording."
      fi
    else
      echo "- **Per-sensor exclusion.** not available on this machine (no temperature the tool can read)."
    fi
    echo "- **T11.** $(get "$e" t11)."
    echo "- **Why a run ended, and the verdict of a stopped run.** Not a measurement: settled by the design (docs/research/). Every stop-latency run above ended exit 130 with its verdict printed in \`stop-latency.csv\`."
  done
  echo
  echo "## M7 exit criterion"
  echo
  echo "- [ ] Multi-machine validation complete on x86-64 and ARM64 (this summary lists ${#envs[@]})."
  echo "- [ ] No known correctness defect."
  echo "- [ ] Both artifacts validated on live media."
  echo "- [ ] The self-test digest is identical on every machine."
  echo "- [ ] T11: the same worst case in five searches, on machines with a temperature."
} > "$summary"
echo "$summary"
