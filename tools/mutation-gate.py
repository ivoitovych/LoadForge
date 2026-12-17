#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The mutation gate: ZERO UNEXPLAINED SURVIVING MUTANTS (docs/PLAN.md §7.3).

Not a percentage. A mutation-score threshold licenses a standing population of
unexamined survivors, which is the same defect the 100% coverage rule avoids.
Every survivor is either killed by a better test, or listed in
tools/mutation-allowlist.txt with a written justification.

WHY THIS IS PYTHON AND READS TWO REPORTS
----------------------------------------
The previous gate was shell, and scraped Mull's human-readable IDE output with a
regular expression modelled on a fixture somebody wrote by hand. It was wrong.
Mull's IDEReporter emits (lib: rust/mull-reporters/src/ide_reporter.rs):

    {path}:{line}:{col}: warning: {label}: {message} [{mutator}]

with the mutator in the trailing brackets and the message shaped
"Replaced X with Y". The old parser captured the first word after "Survived:",
which on real output is the word "Replaced" — so every mutant at one source
location collapsed to the same key, and one reviewed allowlist entry would have
excused all of them. The protection the key was widened to provide was absent
in exactly the case it existed for.

Every fixture test passed throughout, because the fixtures modelled the tool
incorrectly in the same way the parser did. That is the lesson worth keeping:
a test suite written against your own idea of an external tool cannot tell you
that your idea is wrong. The fixtures under tests/tools/fixtures/mull/ are now
taken from Mull's own integration tests, and tests/tools/mutation_integration.sh
runs the real binary end to end.

So this gate reads TWO renderings of the same run and requires them to agree:

    IDE    human-readable text — carries the totals (killed/survived/score)
    Sarif  SARIF 2.1.0 JSON   — carries machine-readable ruleId per result

Neither alone is sufficient. SARIF omits killed mutants entirely, so an empty
SARIF file cannot be told apart from a crashed run; the IDE text has totals but
must be parsed out of prose. Requiring both to describe the same set of mutants
is the same doctrine the project applies to its workloads: never verify
something by re-reading the one artifact it produced. Any disagreement between
the two is a failure of the gate, not a pass (docs/PLAN.md F20).

ONE SHARD AT A TIME
-------------------
The sweep over src/ runs as one CI job per shard (tools/mutation-shard.py), each
mutating only its own sources. Given --scope, the gate judges one shard: every
mutant in the report must lie under one of the scope's paths -- a mutant
outside it means Mull mutated what the shard did not ask for, and the run is
refused -- and only the allowlist entries under the scope are applied or can be
stale. Entries for other shards are left to their own shard; the shard plan
checks that every entry belongs to some shard, so none escapes review that way.
Every other refusal holds within a shard exactly as it does without one.
"""

import argparse
import json
import pathlib
import posixpath
import re
import subprocess
import sys
import urllib.parse

# All four shapes below are taken from Mull 0.34.0's
# rust/mull-reporters/src/ide_reporter.rs, not from a guess at its output.
#
# Mutant records go through diag_raw!, which writes the line with NO prefix.
# Headers and the score go through diag_info!, which prefixes "[info] ". Getting
# that backwards is not cosmetic: an anchored-but-lazy path group would swallow
# the prefix into the filename, and every allowlist key would carry it.
#
# The message quotes source text and may itself contain brackets, so the mutator
# is the LAST bracketed group on the line and may not contain brackets.
RECORD_RE = re.compile(
    r"^(?P<path>\S.*?):(?P<line>\d+):(?P<col>\d+): warning: "
    r"(?P<label>Killed|Survived|Not Covered): (?P<message>.*) \[(?P<mutator>[^\[\]]+)\]$"
)
INFO = r"^(?:\[info\] )?"
HEADER_RE = re.compile(
    INFO + r"(?P<label>Killed|Survived|Not Covered) mutants \((?P<n>\d+)/(?P<total>\d+)\):"
)
SCORE_RE = re.compile(INFO + r"Mutation score: (?P<score>\d+)%")
ALL_KILLED_RE = re.compile(INFO + r"All mutations have been killed")
# Mull colours the "[info]" prefix when writing to a terminal. The file report is
# written uncoloured, but stripping is cheap and a coloured report must not read
# as an unparseable one.
ANSI_RE = re.compile(r"\x1b\[[0-9;]*m")
# Any line that announces a mutant must parse. Catching these separately is how
# the gate notices that its own regex has fallen behind Mull's output.
ANNOUNCE_RE = re.compile(r": warning: (?:Killed|Survived|Not Covered):")

LABELS = ("Killed", "Survived", "Not Covered")

# An allowlist key, as the parsers above build it. The path may itself contain
# colons, so the three trailing fields are taken from the right.
KEY_RE = re.compile(r"^(?P<path>\S.*):(?P<line>\d+):(?P<col>\d+):(?P<mutator>[A-Za-z0-9_]+)$")

# How the gate runs Mull. Both timeouts are Mull's own (mull-runner 0.34.2,
# rust/mull-tools/mull-runner.rs):
#
#   --timeout          bounds the two unmutated runs (warm-up and baseline).
#                      Mull's default is 3 s; a run that exceeds it is an error,
#                      and the gate fails on Mull's non-zero exit.
#   --minimum-timeout  is the floor of the per-mutant timeout, which Mull sets to
#                      max(10 x baseline, floor). A mutant that outlives it is
#                      killed and reported as killed: a hang is detected
#                      breakage, by Mull's semantics and by this gate's.
#
# The floor is the dangerous one, in the direction that matters here: a timeout
# counts as a kill, so a timeout short enough to cut off a healthy run would
# turn survivors into kills and the gate would pass a mutant nobody detected.
# So the floor is set far above any healthy run of the tests of the modules that
# have no process-creating tests of their own (under half a second,
# docs/JOURNAL.md §1.26), and a timeout means a hang, not a slow machine.
#
# The test programs of the workloads and the oracles are another size. Their
# unmutated run took up to two minutes and more on GitHub's runners (the first
# scheduled run, docs/journal/35-mutation-gate-infra.md), which the 120 s bound
# on the warm-up and the baseline cut off: the run failed before it mutated
# anything. The bound is now ten minutes. It costs nothing when the run is
# healthy, and a baseline that hangs costs ten minutes where it cost two.
RUN_TIMEOUT_MS = 600_000
MUTANT_TIMEOUT_MS = 20_000


class GateFailure(Exception):
    """Raised for every refusal, so that no code path can fail open by falling
    through to the end of the script."""


def relative(path: str, root: pathlib.Path) -> str:
    """Allowlist keys must survive moving between machines.

    Mull reports the path the compiler saw, which in CI is an absolute path
    under the runner's workspace. Keying the allowlist on that would make every
    reviewed entry valid on exactly one machine.
    """
    try:
        return pathlib.PurePath(path).relative_to(root).as_posix()
    except ValueError:
        return pathlib.PurePath(path).as_posix()


def parse_ide_report(text: str, root: pathlib.Path) -> dict:
    """Parse the IDE text report, insisting the parse is total."""
    records = {label: [] for label in LABELS}
    headers: dict[str, tuple[int, int]] = {}
    score = None
    all_killed = False
    unparsed = []

    for raw_line in text.splitlines():
        line = ANSI_RE.sub("", raw_line.rstrip("\r"))
        match = RECORD_RE.match(line)
        if match:
            records[match["label"]].append(
                {
                    "key": f"{relative(match['path'], root)}:{match['line']}:{match['col']}"
                    f":{match['mutator']}",
                    "path": relative(match["path"], root),
                    "line": int(match["line"]),
                    "col": int(match["col"]),
                    "mutator": match["mutator"],
                }
            )
            continue
        if ANNOUNCE_RE.search(line):
            # A mutant was announced in a shape this parser does not recognise.
            # An unparsed mutant is an unexamined mutant, not an absent one.
            unparsed.append(line)
            continue
        header = HEADER_RE.match(line)
        if header:
            if header["label"] in headers:
                raise GateFailure(
                    f"the IDE report states the {header['label']!r} header twice; "
                    "refusing to guess which one counts"
                )
            headers[header["label"]] = (int(header["n"]), int(header["total"]))
            continue
        found_score = SCORE_RE.match(line)
        if found_score:
            score = int(found_score["score"])
            continue
        if ALL_KILLED_RE.match(line):
            all_killed = True

    if unparsed:
        raise GateFailure(
            f"{len(unparsed)} mutant line(s) in the IDE report did not parse. The first is:\n"
            f"    {unparsed[0]}\n"
            "  Mull's output format has changed, or this parser was never right. Either way "
            "the gate cannot pronounce on a report it has only partly read. Fix RECORD_RE in "
            "tools/mutation-gate.py against the pinned Mull's ide_reporter.rs."
        )
    return {"records": records, "headers": headers, "score": score, "all_killed": all_killed}


def reconcile_ide(report: dict) -> None:
    """Demand internal consistency of every total the report states.

    Mull prints a header per non-empty category, a score always, and
    "All mutations have been killed" when nothing survived. Each of those is an
    independent claim about the same run; wherever two of them are present they
    must agree, or the gate is reading something it does not understand.
    """
    records, headers, score = report["records"], report["headers"], report["score"]

    if score is None and not report["all_killed"]:
        raise GateFailure(
            "no Mull summary line in the report. It carries no evidence that a mutation "
            "run completed, so there is nothing to certify. A truncated, empty or "
            "unrecognised report is a FAILURE, never a clean sweep."
        )

    for label in LABELS:
        counted = len(records[label])
        if label in headers:
            stated = headers[label][0]
            if stated != counted:
                raise GateFailure(
                    f"the report says {stated} {label!r} mutant(s) but lists {counted}. "
                    "Either it is truncated or this parser is misreading it; both are failures."
                )
        elif counted:
            raise GateFailure(
                f"{counted} {label!r} mutant(s) are listed with no {label!r} header. "
                "The report is not shaped the way this gate understands it."
            )

    totals = {total for _, total in headers.values()}
    if len(totals) > 1:
        raise GateFailure(
            f"the report's headers disagree about how many mutants were generated: "
            f"{sorted(totals)}. Refusing to certify an incoherent report."
        )
    if not totals:
        # Every category empty: only legal when everything was killed and the
        # killed list was suppressed. Mull says so explicitly in that case.
        if not report["all_killed"] or score != 100:
            raise GateFailure(
                "the report lists no mutants at all and does not state that all mutations "
                "were killed. A run that generated nothing is not a clean sweep."
            )
        return

    total = totals.pop()
    if total == 0:
        raise GateFailure(
            "the report says zero mutants were generated. Mutation testing that mutated "
            "nothing measures nothing, so this is a failure, not a pass."
        )

    counts = {label: len(records[label]) for label in LABELS}
    if "Killed" in headers:
        accounted = sum(counts.values())
        if accounted != total:
            raise GateFailure(
                f"{accounted} mutant(s) accounted for ({counts}) out of {total} generated. "
                f"{total - accounted} went unreported, so the gate has not seen the whole run."
            )
        killed = counts["Killed"]
    else:
        # Killed mutants were not printed; derive them and check against the score.
        killed = total - counts["Survived"] - counts["Not Covered"]
        if killed < 0:
            raise GateFailure(
                f"more mutants are listed as survived or not-covered than the {total} "
                "the report says were generated. Refusing to certify an incoherent report."
            )

    if score is not None:
        expected = killed * 100 // total  # integer division, as Mull computes it
        if score != expected:
            raise GateFailure(
                f"the report states a mutation score of {score}% but {killed} killed of "
                f"{total} is {expected}%. The score and the mutant lists describe different runs."
            )
    if report["all_killed"] and (counts["Survived"] or counts["Not Covered"]):
        raise GateFailure(
            "the report says all mutations were killed while listing "
            f"{counts['Survived']} survivor(s) and {counts['Not Covered']} not-covered mutant(s)."
        )


def file_uri_path(uri: str) -> str:
    """The filesystem path a file: URI names, or a refusal.

    A file URI's host is the machine it lives on, and only "this one" is
    meaningful here: empty, "localhost", or "." -- the last being what Mull
    writes. Anything else names a file this gate cannot read the way the
    report means it.
    """
    parsed = urllib.parse.urlparse(uri)
    if parsed.scheme != "file" or parsed.netloc not in ("", "localhost", "."):
        raise GateFailure(
            f"the SARIF report locates files relative to {uri!r}, which is not a local "
            "file URI; its paths cannot be read without guessing."
        )
    return urllib.parse.unquote(parsed.path)


def sarif_path(artifact: dict, run: dict) -> str:
    """Resolve an artifactLocation to a filesystem path, as SARIF 2.1.0 says.

    A uri with a scheme is absolute. A relative uri is resolved against the
    base its uriBaseId names in run.originalUriBaseIds; one with no
    uriBaseId is taken as written. Mull 0.34.2 writes every location as the
    file's absolute path without its leading slash, relative to a base of
    "file://./", whose path is "/": resolved by the rule, that is the
    absolute path the IDE report prints. Captured from a real run in
    tests/tools/fixtures/mull/real-0.34.2. A base this gate cannot resolve is
    refused rather than ignored, because ignoring it is how a path that names
    the wrong file gets compared and found to match nothing.
    """
    uri = artifact["uri"]
    if urllib.parse.urlparse(uri).scheme:
        return file_uri_path(uri)
    base_id = artifact.get("uriBaseId")
    if base_id is None:
        return uri
    base = ((run.get("originalUriBaseIds") or {}).get(base_id) or {}).get("uri")
    if base is None:
        raise GateFailure(
            f"a SARIF location is relative to {base_id!r}, which the report never defines."
        )
    return posixpath.join(file_uri_path(base), uri)


def parse_sarif(text: str, root: pathlib.Path) -> dict:
    """Parse the SARIF rendering of the same run.

    Mull emits level=warning for survived and level=note for not-covered, and
    puts the mutator in ruleId — machine-readable, so no prose is scraped here.
    Killed mutants are not emitted at all, which is why SARIF cannot stand alone.
    """
    try:
        document = json.loads(text)
    except json.JSONDecodeError as error:
        raise GateFailure(f"the SARIF report does not parse as JSON: {error}") from error

    runs = document.get("runs")
    if not isinstance(runs, list) or len(runs) != 1:
        raise GateFailure(
            "the SARIF report does not contain exactly one run; this gate judges one "
            "mutation run at a time and will not guess which."
        )

    by_level = {"warning": [], "note": []}
    for result in runs[0].get("results") or []:
        level = result.get("level")
        if level not in by_level:
            raise GateFailure(
                f"the SARIF report contains a result at level {level!r}, which this gate "
                "does not recognise. An unclassified result is an unexamined one."
            )
        mutator = result.get("ruleId")
        locations = result.get("locations") or []
        if not mutator or len(locations) != 1:
            raise GateFailure(
                "a SARIF result is missing its ruleId or does not have exactly one location; "
                "it cannot be matched against the IDE report."
            )
        physical = locations[0].get("physicalLocation") or {}
        artifact = physical.get("artifactLocation") or {}
        region = physical.get("region") or {}
        if "uri" not in artifact or "startLine" not in region or "startColumn" not in region:
            raise GateFailure("a SARIF result is missing its file, line or column.")
        path = sarif_path(artifact, runs[0])
        by_level[level].append(
            f"{relative(path, root)}:{region['startLine']}:{region['startColumn']}:{mutator}"
        )
    return {"Survived": by_level["warning"], "Not Covered": by_level["note"]}


def cross_check(ide: dict, sarif: dict) -> None:
    """The two renderings must describe the same mutants.

    This is the reason the gate reads both. A parser bug, a truncated file, or a
    Mull change that moves a field shows up here as a disagreement rather than
    as a quietly wrong verdict.
    """
    for label in ("Survived", "Not Covered"):
        from_ide = sorted(record["key"] for record in ide["records"][label])
        from_sarif = sorted(sarif[label])
        if from_ide != from_sarif:
            only_ide = sorted(set(from_ide) - set(from_sarif))
            only_sarif = sorted(set(from_sarif) - set(from_ide))
            raise GateFailure(
                f"the IDE and SARIF reports disagree about {label!r} mutants.\n"
                f"    only in the IDE report:   {only_ide or '-'}\n"
                f"    only in the SARIF report: {only_sarif or '-'}\n"
                "  Two renderings of one run cannot both be right, and the gate cannot tell "
                "which is wrong. Neither is trusted."
            )


def load_allowlist(path: pathlib.Path) -> list[str]:
    if not path.exists():
        return []
    entries = []
    for number, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
        line = raw.strip()
        if line and not line.startswith("#"):
            if not KEY_RE.match(line):
                # A line that is not a key names no mutant, so it could never be
                # applied, and no shard could say whether it is stale.
                raise GateFailure(
                    f"{path}:{number}: {line!r} is not an allowlist key. Each entry is "
                    "path:line:column:mutator, exactly as the gate prints a survivor."
                )
            entries.append(line)
    duplicates = {entry for entry in entries if entries.count(entry) > 1}
    if duplicates:
        raise GateFailure(
            f"tools/mutation-allowlist.txt lists {sorted(duplicates)} more than once; "
            "one reviewed decision per line."
        )
    return entries


def parse_scope(raw: str) -> str:
    """A shard's path prefix, relative to the repository root, without a
    trailing slash. Refused rather than guessed at when it could name the wrong
    thing: an absolute path, a parent reference, or nothing at all."""
    text = raw.strip().rstrip("/")
    parts = text.split("/")
    if (
        not text
        or raw.strip().startswith("/")
        or "\\" in text
        or any(part in ("", ".", "..") for part in parts)
    ):
        raise GateFailure(
            f"--scope {raw!r} is not a path below the repository root, such as "
            "src/platform; a scope that could mean something else is not applied."
        )
    return text


def in_scope(path: str, scopes: list[str]) -> bool:
    """Whether a repository-relative path lies under one of the scopes. A prefix
    matches whole components only: src/core does not contain src/core_extra."""
    return any(path == scope or path.startswith(scope + "/") for scope in scopes)


def key_path(key: str) -> str:
    match = KEY_RE.match(key)
    if not match:  # load_allowlist admits nothing else; refuse rather than assume
        raise GateFailure(f"{key!r} is not an allowlist key")
    return match["path"]


def check_scope(ide: dict, scopes: list[str]) -> int:
    """Refuse a shard's report that is not wholly about the shard.

    Every mutant must be listed for that to be decidable, so a report that hides
    its killed mutants is refused under a scope: a killed mutant in another
    module's code is still Mull mutating what this shard did not ask for, and the
    gate cannot say it did not happen without seeing it. Returns the number of
    mutants in scope.
    """
    records, headers = ide["records"], ide["headers"]
    if "Killed" not in headers:
        listed = len(records["Survived"]) + len(records["Not Covered"])
        total = next(iter(headers.values()))[1] if headers else None
        if total is None or total != listed:
            raise GateFailure(
                "the report does not list its killed mutants, so the gate cannot check that "
                "every mutant lies in this shard's scope. Run Mull with "
                "--ide-reporter-show-killed, as run_mull does."
            )
    outside = sorted(
        {
            record["key"]
            for label in LABELS
            for record in records[label]
            if not in_scope(record["path"], scopes)
        }
    )
    if outside:
        for key in outside:
            print(f"  MUTANT OUTSIDE THE SHARD: {key}", file=sys.stderr)
        raise GateFailure(
            f"{len(outside)} mutant(s) lie outside this shard's scope ({', '.join(scopes)}). "
            "Mull mutated sources the shard did not ask for, so its mull.yml was not the one "
            "it was given, or was not read. No verdict on a run that is not the run asked for."
        )
    return sum(len(records[label]) for label in LABELS)


def merge_runs(runs: list[dict]) -> dict:
    """One view of several runs of the same project, one per test executable.

    Every executable is built from the same instrumented libraries, so a mutant
    sits at the same place in each of those that link its code, and each run
    reports what that executable's tests made of it. A mutant that ANY
    executable's tests killed is killed: the tests that detect it need not be
    the ones in the executable that happened to be run first. Otherwise it
    survived if any executable ran it and none detected it, and was not covered
    only if no executable ran it at all. Each run was judged whole before it
    came here (parsed, reconciled, cross-checked), so nothing is merged that was
    not first believed.

    The merged view lists its killed mutants (the scope check needs them), and
    states one total, the number of distinct mutants, in every header.
    """
    chosen: dict[str, tuple[int, dict]] = {}
    for run in runs:
        for rank, label in enumerate(("Killed", "Survived", "Not Covered")):
            for record in run["records"][label]:
                best = chosen.get(record["key"])
                if best is None or rank < best[0]:
                    chosen[record["key"]] = (rank, record)
    records = {label: [] for label in LABELS}
    for key in sorted(chosen):
        rank, record = chosen[key]
        records[("Killed", "Survived", "Not Covered")[rank]].append(record)
    total = len(chosen)
    headers = {label: (len(records[label]), total) for label in LABELS if records[label]}
    killed = len(records["Killed"])
    return {
        "records": records,
        "headers": headers,
        "score": killed * 100 // total if total else None,
        "all_killed": total > 0 and killed == total,
    }


# What mull-runner prints when the executable holds no mutant of the configured
# paths, and then writes no report at all (mull-runner 0.34.2 returns before
# the reporters run).
REPORT_NAMES = ("mutation.txt", "mutation.sarif")
# Written in place of a report by --collect for an executable that held no mutant.
NO_MUTANTS_MARKER = "no-mutants"
NO_MUTANTS_RE = re.compile(r"^(?:\[info\] )?No mutants found\b", re.M)


def nothing_swept(count: int) -> "GateFailure":
    return GateFailure(
        f"none of the {count} executable run(s) held a mutant, so nothing was swept: the "
        "paths given to Mull match no code any of them links, and a gate that judged an "
        "empty run would be a green tick with nothing behind it."
    )


def run_mull(
    binary: str,
    runner: str,
    report_dir: pathlib.Path,
    test_args: list[str],
) -> tuple[str, str] | None:
    """Run Mull, asking for both renderings in one pass.

    --allow-surviving because survivors are this gate's business, not an exit
    code: Mull exits non-zero on any survivor, which once killed the shell
    version of this script before it reached its own allowlist logic.
    --ide-reporter-show-killed because without it the killed total is never
    printed and the report cannot be reconciled against its own score.
    --include-not-covered because a mutant on an unexecuted line contradicts the
    100% coverage gate and the project would rather hear about it.
    --timeout and --minimum-timeout as RUN_TIMEOUT_MS and MUTANT_TIMEOUT_MS say.
    --no-mutant-output because Mull reads a mutant's output through pipes until
    EOF, after its timeout has killed the program: a process the program forked
    that outlives it holds those pipes open, and Mull then waits on them for
    ever, with no timeout left to fire. Nothing the gate reads comes from that
    output. The test program's arguments follow "--", after which Mull takes
    nothing as its own option.

    Returns None for an executable that holds no mutant of the configured paths:
    one of a unit's several executables may link none of the unit's code (a
    test program of a neighbouring module that happens to sit in the unit's
    tests), and Mull says so and writes no report. That is the executable's
    result and not the run's: main() refuses a unit whose executables all say
    it, because then nothing was swept.
    """
    report_dir.mkdir(parents=True, exist_ok=True)
    # A report left by an earlier run is not this run's: without this, a run that
    # writes none (below) would be judged on the one that was there before it.
    for name in REPORT_NAMES:
        (report_dir / name).unlink(missing_ok=True)
    command = [
        runner,
        "--reporters",
        "IDE",
        "--reporters",
        "Sarif",
        "--report-dir",
        str(report_dir),
        "--report-name",
        "mutation",
        "--ide-reporter-show-killed",
        "--include-not-covered",
        "--allow-surviving",
        "--timeout",
        str(RUN_TIMEOUT_MS),
        "--minimum-timeout",
        str(MUTANT_TIMEOUT_MS),
        "--no-mutant-output",
        binary,
        "--",
        *test_args,
    ]
    print("mutation gate: " + " ".join(command))
    completed = subprocess.run(command, capture_output=True, text=True, check=False)
    sys.stdout.write(completed.stdout)
    sys.stderr.write(completed.stderr)
    if completed.returncode != 0:
        raise GateFailure(
            f"{runner} exited {completed.returncode}. With --allow-surviving that is a "
            "genuine failure to run, not a surviving mutant."
        )
    if NO_MUTANTS_RE.search(completed.stdout + completed.stderr) and not any(
        (report_dir / name).exists() for name in REPORT_NAMES
    ):
        print(f"mutation gate: {binary} holds no mutant of this run's paths; no report to judge")
        return None
    return _read_reports(report_dir)


def _read_reports(report_dir: pathlib.Path) -> tuple[str, str]:
    ide_path = report_dir / "mutation.txt"
    sarif_path = report_dir / "mutation.sarif"
    for path in (ide_path, sarif_path):
        if not path.exists():
            raise GateFailure(
                f"expected report {path} does not exist. The gate requires both the IDE and "
                "SARIF renderings; one of them is missing, so the run cannot be cross-checked."
            )
    return (
        ide_path.read_text(encoding="utf-8", errors="replace"),
        sarif_path.read_text(encoding="utf-8", errors="replace"),
    )


def collect(
    binary: str,
    runner: str,
    directory: pathlib.Path,
    scopes: list[str],
    test_args: list[str],
    root: pathlib.Path,
) -> int:
    """One run of the unit, as one CI job: Mull on one executable, its reports kept.

    The reports are parsed, reconciled and cross-checked here, so that a run Mull
    garbled fails in its own job, and held to the scope, so that Mull mutating
    what was not asked for does too. What the survivors are made of is not judged:
    a mutant this executable's tests miss may be killed by another's.
    """
    try:
        report = run_mull(binary, runner, directory, test_args)
        if report is None:
            (directory / NO_MUTANTS_MARKER).write_text(
                f"{binary} holds no mutant of this run's paths\n", encoding="utf-8"
            )
            return 0
        one = parse_ide_report(report[0], root)
        reconcile_ide(one)
        cross_check(one, parse_sarif(report[1], root))
        count = check_scope(one, scopes) if scopes else sum(len(r) for r in one["records"].values())
        survived = len({record["key"] for record in one["records"]["Survived"]})
        print(f"mutation gate: collected {count} mutant(s) from {binary}, {survived} survived it")
    except GateFailure as failure:
        print(f"mutation gate: FAILED — {failure}", file=sys.stderr)
        return 1
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "binary",
        nargs="*",
        help="the test executable(s) to mutate; with several, a mutant is killed when any of "
        "them kills it",
    )
    parser.add_argument("--runner", default="mull-runner-18", help="Mull runner executable")
    parser.add_argument(
        "--report-dir",
        type=pathlib.Path,
        action="append",
        default=[],
        help="read mutation.txt and mutation.sarif from here instead of running Mull "
        "(repeatable: one directory per test executable, merged as for several binaries)",
    )
    parser.add_argument(
        "--collect",
        type=pathlib.Path,
        metavar="DIR",
        help="run Mull on the one test binary and keep its reports in DIR, checked to be "
        "well-formed and in scope but not judged: a survivor is the judge's business, and "
        "the judge sees every executable of the unit at once (--report-dir, repeatable)",
    )
    parser.add_argument("--allowlist", type=pathlib.Path, help="reviewed-survivor file")
    parser.add_argument(
        "--root",
        type=pathlib.Path,
        default=pathlib.Path(__file__).resolve().parent.parent,
        help="repository root, used to make report paths relative",
    )
    parser.add_argument(
        "--scope",
        action="append",
        default=[],
        metavar="PATH",
        help="judge one shard: the repository-relative path(s) its mutants must lie under "
        "and whose allowlist entries it owns (repeatable)",
    )
    parser.add_argument(
        "--test-arg",
        action="append",
        default=[],
        metavar="ARG",
        help="argument for the test program, passed after Mull's '--' (repeatable; write "
        "--test-arg=--gtest_filter=... so the value is not read as an option)",
    )
    args = parser.parse_args()

    root = args.root.resolve()
    allowlist_path = args.allowlist or root / "tools" / "mutation-allowlist.txt"

    try:
        scopes = [parse_scope(raw) for raw in args.scope]
        runs = []
        if args.collect:
            if len(args.binary) != 1 or args.report_dir:
                parser.error("--collect takes exactly one test binary, and no --report-dir")
            return collect(args.binary[0], args.runner, args.collect, scopes, args.test_arg, root)
        if args.report_dir:
            report_texts = [
                _read_reports(directory)
                for directory in args.report_dir
                if not (directory / NO_MUTANTS_MARKER).exists()
            ]
            if not report_texts:
                raise nothing_swept(len(args.report_dir))
        elif args.binary:
            report_texts = []
            for index, binary in enumerate(args.binary):
                # One executable keeps the directory the workflow has always
                # uploaded; several each get one of their own.
                directory = root / "build" / "mutation"
                if len(args.binary) > 1:
                    directory = directory / f"{index}-{pathlib.Path(binary).name}"
                report = run_mull(binary, args.runner, directory, args.test_arg)
                if report is not None:
                    report_texts.append(report)
            if not report_texts:
                raise nothing_swept(len(args.binary))
        else:
            parser.error("give a test binary to mutate, or --report-dir to judge existing reports")
        for ide_text, sarif_text in report_texts:
            one = parse_ide_report(ide_text, root)
            reconcile_ide(one)
            cross_check(one, parse_sarif(sarif_text, root))
            runs.append(one)
        ide = runs[0] if len(runs) == 1 else merge_runs(runs)
        allowed = load_allowlist(allowlist_path)
        if scopes:
            in_shard = check_scope(ide, scopes)
            elsewhere = [key for key in allowed if not in_scope(key_path(key), scopes)]
            allowed = [key for key in allowed if in_scope(key_path(key), scopes)]
            print(
                f"mutation gate: shard {', '.join(scopes)}: {in_shard} mutant(s), all in scope; "
                f"{len(elsewhere)} allowlist entr{'y' if len(elsewhere) == 1 else 'ies'} "
                "for other shards, neither applied nor checked here"
            )

        not_covered = sorted(record["key"] for record in ide["records"]["Not Covered"])
        if not_covered:
            # Not allowlistable on purpose. A mutant on a line the tests never
            # execute contradicts the 100% line-coverage gate, measured by an
            # entirely different mechanism. That disagreement is the finding.
            for key in not_covered:
                print(f"  NOT-COVERED MUTANT: {key}", file=sys.stderr)
            raise GateFailure(
                f"{len(not_covered)} mutant(s) sit on lines the tests never executed, while "
                "the coverage gate reports 100% line coverage. Two independent measurements "
                "of the same property disagree; resolve that before trusting either."
            )

        survivors = sorted({record["key"] for record in ide["records"]["Survived"]})
        unexplained, used = [], set()
        for key in survivors:
            if key in allowed:
                print(f"  allowed (reviewed): {key}")
                used.add(key)
            else:
                print(f"  UNEXPLAINED SURVIVOR: {key}", file=sys.stderr)
                unexplained.append(key)

        # A stale entry is a defect too: an allowlist that outlives its mutant
        # quietly grants permission for something that no longer exists.
        stale = [key for key in allowed if key not in used]
        for key in stale:
            print(f"  STALE ALLOWLIST ENTRY (mutant no longer survives): {key}", file=sys.stderr)

        print(
            f"mutation gate: {len(unexplained)} unexplained, {len(allowed)} allowed, "
            f"{len(stale)} stale"
        )
        if unexplained or stale:
            raise GateFailure(
                "kill each survivor with a better test, or add its key to "
                "tools/mutation-allowlist.txt with a written justification. Remove stale "
                "entries — an allowlist that outlives its mutant is a permission nobody reviewed."
            )
    except GateFailure as failure:
        print(f"mutation gate: FAILED — {failure}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
