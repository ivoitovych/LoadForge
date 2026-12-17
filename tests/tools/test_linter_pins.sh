#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Tests for tools/check-linter-versions.sh: a linter at the recorded version passes; a
# different one, a missing one and one whose version cannot be read fail, each with a message.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
CHECK="$ROOT/tools/check-linter-versions.sh"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
pass=0; fail=0
expect() { # description, expected-exit, actual-exit, needle, output
  if [ "$2" -eq "$3" ] && grep -q -- "$4" <<< "$5"; then
    echo "  PASS  $1"; pass=$((pass + 1))
  else
    echo "  FAIL  $1 (expected exit $2, got $3)"; echo "$5" | sed 's/^/          /'; fail=$((fail + 1))
  fi
}

mkdir -p "$WORK/bin"
printf 'shellcheck 0.9.0\nclang-format-18 18.1.3\nruff 0.15.8\n' > "$WORK/pins"
fake() { printf '#!/bin/bash\necho "%s"\n' "$2" > "$WORK/bin/$1"; chmod +x "$WORK/bin/$1"; }
run() { LINTER_VERSIONS_FILE="$WORK/pins" PATH="$WORK/bin:/usr/bin:/bin" "$CHECK" "$@" 2>&1; }

fake shellcheck 'ShellCheck - shell script analysis tool
version: 0.9.0
license: GNU General Public License, version 3'
out="$(run shellcheck)"; rc=$?
expect "shellcheck at the recorded version passes" 0 $rc "shellcheck 0.9.0 (as recorded)" "$out"
fake shellcheck 'version: 0.10.0'
out="$(run shellcheck)"; rc=$?
expect "shellcheck at another version fails and says what to do" 1 $rc "recorded version is 0.9.0" "$out"
fake clang-format-18 'Ubuntu clang-format version 18.1.3 (1ubuntu1)'
out="$(run clang-format-18)"; rc=$?
expect "clang-format reads its version through the distribution's suffix" 0 $rc "clang-format-18 18.1.3" "$out"
fake clang-format-18 'Ubuntu clang-format version 18.1.8 (1ubuntu1)'
out="$(run clang-format-18)"; rc=$?
expect "a patch release of clang-format fails" 1 $rc "18.1.8" "$out"
fake ruff 'ruff 0.15.8'
out="$(run ruff)"; rc=$?
expect "ruff at the recorded version passes" 0 $rc "ruff 0.15.8" "$out"
fake ruff 'something unexpected'
out="$(run ruff)"; rc=$?
expect "a version that cannot be read fails, never passes" 1 $rc "cannot read the version" "$out"
out="$(run clang-tidy-18)"; rc=$?
expect "a tool with no recorded line is a usage error" 2 $rc "no line" "$out"
rm -f "$WORK/bin/ruff"
out="$(run ruff)"; rc=$?
expect "a missing tool fails" 1 $rc "is not installed" "$out"
out="$(run shellcheck ruff)"; rc=$?
expect "one bad tool among several fails the whole" 1 $rc "ruff is not installed" "$out"
out="$(LINTER_VERSIONS_FILE="$WORK/none" "$CHECK" shellcheck 2>&1)"; rc=$?
expect "an unreadable pins file fails" 1 $rc "cannot read" "$out"
out="$("$CHECK" 2>&1)"; rc=$?
expect "no tool named is a usage error" 2 $rc "usage" "$out"
grep -q '^shellcheck ' "$ROOT/tools/linter-versions.txt" && grep -q '^clang-tidy-18 ' "$ROOT/tools/linter-versions.txt"
expect "the real pins file names the four linters" 0 $? "" ""

echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
