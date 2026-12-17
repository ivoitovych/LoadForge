# Journal fragment 39 — the linter versions

**Written:** 2026-12-17 04:51 UTC
**Change:** `tools/linter-versions.txt`, `tools/check-linter-versions.sh` (new), `tests/tools/test_linter_pins.sh` (new), `.github/workflows/ci.yml`, `.github/workflows/coverage.yml`, `CONTRIBUTING.md`
**Closes:** ROADMAP item 41 and the remainder of item 12; review R-07 and R-32.

## What the review asked

R-32: "clang-tidy's scope (R-07) and the trust-chain job's linter versions are not pinned in the workflow the way the CMake fetches are; a toolchain bump upstream can turn the job red with no change in the tree." The reaction plan: "pin the trust-chain linter versions". R-07's scope half was answered in #36 (`tests/.clang-tidy`); `tools/` holds shell and Python only, so there is no C++ there for clang-tidy.

## What CI gets

| Tool | Installed by | Version on ubuntu-24.04 | Source |
|---|---|---|---|
| ShellCheck | `apt-get install shellcheck` (`ci.yml`, `coverage.yml`) | 0.9.0 (the noble package as I know it; not verified) | not read from a CI log: the jobs install with `-qq`, which prints no versions, and this machine has no apt index for it. The first run of the new step prints the real version; if it is not 0.9.0, the step fails once, and that one line is corrected |
| clang-format-18, clang-tidy-18 | `apt-get install` (`ci.yml`, format-and-tidy) | 18.1.3 (1:18.1.3-1ubuntu1) | the same package on this machine's 24.04 (`apt-cache policy`, `clang-format-18 --version`) |
| ruff | `pip install` pinned in `ci.yml` | 0.15.8 | the job log of the run on `b2c0fb7` ("Successfully installed ruff-0.15.8") |

The runner image on that run was `ubuntu-24.04`, version 20261111.635.

Under ShellCheck 0.9.0 the whole tree (`tools/*.sh tools/lib/*.sh tests/tools/*.sh packaging/*.sh`, and the three coverage scripts) reports nothing at `--severity=warning`. Under 0.12.0 it reports SC2337 ("the exit code of grep -q is subject to a race in pipefail mode") in `tools/check-commit-identity.sh`, `tools/check-exclusions.sh`, `packaging/build-release.sh` and `packaging/test-deb.sh`: that check does not exist in 0.9.0, so CI is green and a newer ShellCheck on a developer's machine is not. The scripts were left as they are: rewriting four working pipelines to satisfy a check CI does not run is a change with no effect on CI, and the next bump of the recorded version will report them first, where they can be fixed with it.

## Options

| # | Option | What it costs | What it breaks | Reversible |
|---|---|---|---|---|
| A | Leave the major version in the package name (today) | nothing | a newer point release on a runner image can change what clang-format prints or what ShellCheck reports, turning an unrelated change red or silently changing formatting | yes |
| B | Pin the exact apt version (`clang-format-18=1:18.1.3-1ubuntu1`) | one string per package in two workflows | the install itself fails when the archive drops that build (noble-updates replaces a version: the old one is not kept), with an apt error that names no cause, until someone bumps the string. Every runner image refresh is a chance | yes |
| C | A step that reads the installed version, prints it, and fails with a message when it differs from the recorded one | one file of four lines, one script, one step per job | the job is red when the image moves, with the message "X is V, the recorded version is W", until one line changes | yes |
| D | Install ShellCheck and clang from a checksum-pinned download (as Mull is) | a download, a checksum, a path per tool | CI depends on a third-party host; the clang tools are large | yes |

## Evidence from what the project already does

- ruff is pinned by exact version through pip (`ci.yml`): its formatter's output changes between releases. Pip keeps old releases, so the pin cannot go stale.
- Mull is a downloaded `.deb` with a SHA-256 (`mutation.yml`): there is no apt source for it, so the checksum is the only guard.
- The actions are pinned by commit SHA (`actions/checkout@11d5960…`): they are fetched code, and a tag can move.
- apt packages are the one kind of input the project leaves floating, and for a reason: the archive does not keep old builds, so an exact apt pin (B) turns into an install failure on the day the archive moves, which is more opaque than the thing it prevents.

## Chosen: C

It fails loudly (one named step, with the tool, the two versions and what to do), cheaply (a reviewed one-line change to `tools/linter-versions.txt`, after the tool has been run at the new version) and it keeps the choice of when to move with the reviewer, which is what R-32 asked for ("pinned in the workflow the way the CMake fetches are": the version is recorded in the tree and a different one is refused). It compares the upstream version the tool prints, not the distribution's build suffix: a rebuild with the same upstream release prints the same diagnostics. ruff's pip install now reads its version from the same file, so there is one place for each version.

The cost is real and stated: when a runner image ships ShellCheck 0.9.1 or clang 18.1.8, the trust-chain and format jobs go red until one line is changed, on a day nobody chose. B has that cost and a worse message; A has a cost that is silent. D was not taken: it is the right answer only for a tool that has no package, and these have.

Not covered: `canary-2604.yml` builds on a newer Ubuntu to see what a newer compiler says; it installs none of these linters and is meant to float.

## What is tested

`tests/tools/test_linter_pins.sh` (run in the trust-chain job): a tool at the recorded version passes; another version, a patch release, an unreadable version, a missing tool and an unreadable pins file each fail with their message; a tool with no recorded line and no tool at all are usage errors; one bad tool among several fails the whole.
