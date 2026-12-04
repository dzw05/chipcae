#!/usr/bin/env python3
"""Compare authoritative per-job CTest JUnit records and their exported copies."""

import argparse
from collections import Counter
import json
import os
from pathlib import Path
import sys
import xml.etree.ElementTree as ET


FVM = frozenset((
    "fvm_fvm_case_e2e", "solve_fvm_thermal", "solve_fvm_thermal_cut",
    "solve_fvm_thermal_np2", "solve_fvm_elastic", "solve_fvm_bimetal",
    "solve_fvm_elastic_np2",
))


class InputError(ValueError):
    """Missing, malformed or inconsistent input/copy."""


def junit_files(inputs):
    files = set()
    for value in inputs:
        path = Path(value)
        if path.is_dir():
            found = list(path.rglob("junit*.xml"))
            if not found:
                raise InputError(f"No junit*.xml files in {path}")
            files.update(found)
        elif path.is_file():
            files.add(path)
        else:
            raise InputError(f"Missing JUnit input: {path}")
    return sorted(files)


def read_job(inputs, job):
    records = []
    roots = {}
    for path in junit_files(inputs):
        root = ET.parse(path).getroot()
        roots[path] = root
        for case in root.iter("testcase"):
            name = case.get("name")
            if not name:
                raise InputError(f"Testcase without a name: {path}")
            tags = {child.tag for child in case}
            failed = bool(tags & {"failure", "error"})
            state = "S" if "skipped" in tags else (
                "U" if case.get("status") == "disabled" else "R")
            if failed and state == "R":
                state = "F"
            messages = [child.get("message", "") or (child.text or "")
                        for child in case if child.tag in {"skipped", "failure", "error"}]
            records.append({"name": name, "job": job, "source": str(path),
                            "state": state, "has_failure": failed,
                            "message": "\n".join(messages),
                            "time": case.get("time", "unknown")})
    if not records:
        raise InputError(f"Empty testcase collection for {job}")
    records.sort(key=lambda row: (row["name"], row["source"], row["state"]))
    sets = {key: {row["name"] for row in records if row["state"] == key}
            for key in ("S", "R", "U")}
    failed = {row["name"] for row in records if row["has_failure"]}
    inconsistent = sets["R"] & (sets["S"] | sets["U"])
    sets["R"] -= failed | inconsistent
    return {**{key: sorted(value) for key, value in sets.items()},
            "failures": sorted(failed), "inconsistent": sorted(inconsistent),
            "records": records}, roots


def read_names(path, kind):
    raw = Path(path).read_text(encoding="utf-8")
    if kind == "passed":
        return {line.strip() for line in raw.splitlines() if line.strip()}
    data = json.loads(raw)
    if not isinstance(data, list):
        raise InputError(f"Expected JSON list of skip records: {path}")
    names = set()
    for entry in data:
        name = entry if isinstance(entry, str) else (
            entry.get("name") if isinstance(entry, dict) else None)
        if not isinstance(name, str) or not name:
            raise InputError(f"Invalid skip name: {path}")
        names.add(name)
    return names


def verify_written(path, expected_names, kind):
    actual = read_names(path, kind)
    if actual != expected_names:
        raise InputError(f"Copy mismatch in {path}: missing={sorted(expected_names - actual)}, "
                         f"extra={sorted(actual - expected_names)}")


def extract(args):
    job, _ = read_job(args.junit, "extract")
    expected = set(job["R"] if args.set == "passed" else job["S"] + job["U"])
    if not args.verify_only:
        if args.set == "passed":
            content = "".join(name + "\n" for name in sorted(expected))
        else:
            content = json.dumps([
                {"name": name, "records": [row for row in job["records"]
                                            if row["name"] == name]}
                for name in sorted(expected)], indent=2) + "\n"
        Path(args.out).write_text(content, encoding="utf-8")
    verify_written(args.out, expected, args.set)
    return 0


def acceptance_errors(roots):
    matches = [root for path, root in roots.items() if path.name == "junit-fvm-acceptance.xml"]
    if len(matches) != 1:
        raise InputError("Expected one junit-fvm-acceptance.xml in gate artifact")
    root = matches[0]
    cases = list(root.iter("testcase"))
    counts = Counter(case.get("name") for case in cases)
    errors = []
    if len(cases) != 7 or set(counts) != FVM:
        errors.append(f"Acceptance requires exactly seven cases: missing={sorted(FVM - counts.keys())}, "
                      f"extra={sorted(counts.keys() - FVM)}, "
                      f"duplicates={sorted(name for name, count in counts.items() if count > 1)}")
    for case in cases:
        print(f"{case.get('name')}: {case.get('time', 'unknown')} seconds")
        if case.get("status") == "disabled" or any(
                child.tag in {"skipped", "failure", "error"} for child in case):
            errors.append(f"Acceptance did not run and pass: {case.get('name')}")
    for tag in ("skipped", "failure", "error"):
        if list(root.iter(tag)):
            errors.append(f"Acceptance XML contains {tag} elements")
    return errors


def summary(report):
    lines = ["### PETSc FVM coverage", f"Result: {report['result']}"]
    for error in report.get("errors", []):
        lines.append(f"- {error}")
    for job, data in report.get("jobs", {}).items():
        lines.append(f"\n{job}:")
        for key in ("S", "R", "U", "failures", "inconsistent"):
            lines.append(f"- {key}: {', '.join(data[key]) or '(none)'}")
        for row in data["records"]:
            lines.append(f"- {row['name']} [{row['state']}] {row['source']}:")
            if row["message"]:
                fence = "```"
                while fence in row["message"]:
                    fence += "`"
                lines.extend(("", fence + "text", row["message"], fence, ""))
    for key in ("C", "covered", "uncovered"):
        lines.append(f"\n{key}: {', '.join(report.get(key, [])) or '(none)'}")
    return "\n".join(lines) + "\n"


def compare(args):
    report = {"result": "input error", "errors": [], "jobs": {}}
    status = 2
    try:
        for directory in (args.default_junit, args.gate_junit):
            if not Path(directory).is_dir():
                raise InputError(f"Expected JUnit job directory: {directory}")
        default, _ = read_job([args.default_junit], "default")
        report["jobs"]["default"] = default
        gate, roots = read_job([args.gate_junit], "gate")
        report["jobs"]["gate"] = gate
        skipped = set(default["S"]) | set(default["U"])
        passed = set(gate["R"])
        required = FVM | (passed & skipped)
        report.update(C=sorted(required), covered=sorted(required & passed),
                      uncovered=sorted(skipped - passed))
        errors = report["errors"]
        errors.extend(acceptance_errors(roots))
        coverage = read_names(args.coverage_names, "passed")
        if coverage != passed:
            errors.append(f"coverage-names differs from gate R: missing={sorted(passed - coverage)}, "
                          f"extra={sorted(coverage - passed)}")
        if args.skips_default:
            verify_written(args.skips_default, skipped, "skips")
        if required - passed:
            errors.append(f"Missing required execution: {sorted(required - passed)}")
        for job, data in report["jobs"].items():
            for key in ("failures", "inconsistent"):
                if data[key]:
                    errors.append(f"{job} {key}: {data[key]}")
        status = 1 if errors else 0
        report["result"] = "failed" if errors else "passed"
    except (OSError, ValueError, ET.ParseError) as exc:
        report["errors"].append(str(exc))
    Path(args.json_out).write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    rendered = summary(report)
    print(rendered, end="")
    target = args.summary_out or os.environ.get("GITHUB_STEP_SUMMARY")
    if target:
        with Path(target).open("a", encoding="utf-8") as stream:
            stream.write(rendered)
    return status


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    export = commands.add_parser("extract")
    export.add_argument("--junit", nargs="+", required=True)
    export.add_argument("--out", required=True)
    export.add_argument("--set", choices=("skips", "passed"), default="skips")
    export.add_argument("--verify-only", action="store_true")
    check = commands.add_parser("compare")
    for option in ("default-junit", "gate-junit", "coverage-names", "json-out"):
        check.add_argument("--" + option, required=True)
    check.add_argument("--skips-default")
    check.add_argument("--summary-out")
    args = parser.parse_args()
    try:
        return extract(args) if args.command == "extract" else compare(args)
    except (OSError, ValueError, ET.ParseError) as exc:
        print(f"Input error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
