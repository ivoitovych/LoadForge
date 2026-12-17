#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Prints the version of each named linter and fails when it is not the one recorded in
# tools/linter-versions.txt, so that a runner image that moves a package shows up as one
# red step with its own message, not as new warnings or a changed format somewhere else.
#
#   check-linter-versions.sh TOOL...        (shellcheck, clang-format-18, clang-tidy-18, ruff)
#
# Exit code: 0 every named tool is at its recorded version; 1 one is not, or is missing, or its
# version cannot be read (never a pass); 2 usage or an unknown tool.
set -uo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
pins="${LINTER_VERSIONS_FILE:-$here/linter-versions.txt}"

[ $# -ge 1 ] || { echo "usage: check-linter-versions.sh TOOL..." >&2; exit 2; }
[ -r "$pins" ] || { echo "check-linter-versions: cannot read $pins" >&2; exit 1; }

# installed TOOL: the upstream version the tool reports, or nothing.
installed() {
  case "$1" in
    shellcheck) "$1" --version 2> /dev/null | sed -n 's/^version: *//p' ;;
    clang-format-18 | clang-tidy-18) "$1" --version 2> /dev/null | sed -n 's/.*version \([0-9][0-9.]*\).*/\1/p' | head -1 ;;
    ruff) "$1" --version 2> /dev/null | sed -n 's/^ruff \([0-9][0-9.]*\).*/\1/p' ;;
    *) return 2 ;;
  esac
}

status=0
for tool in "$@"; do
  want="$(awk -v t="$tool" '$1 == t {print $2}' "$pins")"
  if [ -z "$want" ]; then
    echo "check-linter-versions: $tool has no line in $pins" >&2
    exit 2
  fi
  if ! command -v "$tool" > /dev/null 2>&1; then
    echo "::error::$tool is not installed (recorded version $want)"
    status=1
    continue
  fi
  got="$(installed "$tool")"
  if [ -z "$got" ]; then
    echo "::error::cannot read the version of $tool (recorded $want)"
    status=1
  elif [ "$got" = "$want" ]; then
    echo "$tool $got (as recorded)"
  else
    echo "::error::$tool is $got, the recorded version is $want. The runner image or the package changed. Run the checks with $got; if they pass, change the line in tools/linter-versions.txt (one reviewed line); if not, fix what the new version reports first."
    status=1
  fi
done
exit "$status"
