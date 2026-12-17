#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The T11 criterion, checked mechanically (docs/hardware-validation.md 6.1.3):
# "the five searches name the same worst case and their intervals overlap".
#
#   check-t11.sh REPORT REPORT...      (at least two; five for the criterion)
#
# Each REPORT is the whole text of one `loadforge explore` run. The line read is
#   worst case: ID: MEAN +/- HALF (95% CI, n=N, sd S, correction sd C)
# Exit code: 0 met (same candidate in every report, every pair of intervals
# overlaps); 1 not met (said which; that is a result, not an error); 2 a report
# that has no worst-case line, or fewer than two reports (the evidence cannot be
# read: never a pass).
set -uo pipefail

if [ $# -lt 2 ]; then
  echo "check-t11: at least two reports are needed (five for the criterion)" >&2
  exit 2
fi

ids=()
means=()
halves=()
for report in "$@"; do
  line="$(grep -m1 '^worst case: ' "$report" 2> /dev/null || true)"
  if [ -z "$line" ]; then
    echo "check-t11: $report has no 'worst case:' line" >&2
    exit 2
  fi
  if [[ "$line" =~ ^worst\ case:\ none ]]; then
    echo "check-t11: $report: the search named no worst case ($line)" >&2
    exit 1
  fi
  if ! [[ "$line" =~ ^worst\ case:\ ([^:]+):\ ([-0-9.eE+]+)\ \+/-\ ([-0-9.eE+]+)\  ]]; then
    echo "check-t11: $report: cannot read '$line'" >&2
    exit 2
  fi
  ids+=("${BASH_REMATCH[1]}")
  means+=("${BASH_REMATCH[2]}")
  halves+=("${BASH_REMATCH[3]}")
done

for ((i = 1; i < ${#ids[@]}; i++)); do
  if [ "${ids[$i]}" != "${ids[0]}" ]; then
    echo "T11 NOT MET: the searches name different worst cases: ${ids[*]}"
    exit 1
  fi
done

lo_max=-1e300
hi_min=1e300
for ((i = 0; i < ${#ids[@]}; i++)); do
  read -r lo hi < <(awk -v m="${means[$i]}" -v h="${halves[$i]}" 'BEGIN {printf "%.9g %.9g\n", m - h, m + h}')
  lo_max="$(awk -v a="$lo_max" -v b="$lo" 'BEGIN {print (b > a) ? b : a}')"
  hi_min="$(awk -v a="$hi_min" -v b="$hi" 'BEGIN {print (b < a) ? b : a}')"
done
# Every pair of intervals overlaps when the largest lower bound is below the smallest upper bound.
if awk -v lo="$lo_max" -v hi="$hi_min" 'BEGIN {exit !(lo <= hi)}'; then
  echo "T11 MET: ${#ids[@]} searches name ${ids[0]}; the intervals share [$lo_max, $hi_min]"
  exit 0
fi
echo "T11 NOT MET: the intervals do not all overlap (largest lower bound $lo_max, smallest upper bound $hi_min)"
exit 1
