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
        cases = list(root.iter("testcase"))
        if not cases:
            raise InputError(f"Empty testcase collection in {path} for {job}")
        for case in cases:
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
        case_failures = {id(child) for case in cases for child in case.iter()
                         if child.tag in {"failure", "error"}}
        for tag in ("failure", "error"):
            if any(id(node) not in case_failures for node in root.iter(tag)):
                records.append({"name": "<suite " + tag + ">", "job": job,
                                "source": str(path), "state": "F", "has_failure": True,
                                "message": "JUnit suite contains " + tag,
                                "time": "unknown"})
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
        if "metadata" in data:
            lines.append(f"- identity: {json.dumps(data['metadata'], sort_keys=True)}")
        for key, value in data.get("evidence", {}).items():
            fence = "```"
            while fence in value:
                fence += "`"
            lines.extend((f"- {key}:", "", fence + "text", value, fence, ""))
        for key in ("S", "R", "U", "failures", "inconsistent"):
            lines.append(f"- {key}: {', '.join(data[key]) or '(none)'}")
        for row in data["records"]:
            lines.append(f"- {row['name']} [{row['state']}] {row['source']}:")
            if row["message"]:
                fence = "```"
                while fence in row["message"]:
                    fence += "`"
                lines.extend(("", fence + "text", row["message"], fence, ""))
    for key in ("C", "covered", "uncovered", "pending_baseline"):
        lines.append(f"\n{key}: {', '.join(report.get(key, [])) or '(none)'}")
    return "\n".join(lines) + "\n"


def artifact_file(directory, name):
    matches = list(Path(directory).rglob(name))
    if len(matches) != 1 or not matches[0].is_file():
        raise InputError(f"Expected one {name} in {directory}")
    return matches[0]


def verify_metadata(directory, job):
    path = artifact_file(directory, "metadata.json")
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (ValueError, OSError) as exc:
        raise InputError(f"Invalid metadata {path}: {exc}") from exc
    expected = {"job_id": job, "sha": os.environ.get("GITHUB_SHA"),
                "run_id": os.environ.get("GITHUB_RUN_ID"),
                "run_attempt": os.environ.get("GITHUB_RUN_ATTEMPT")}
    for key, value in expected.items():
        if not isinstance(data, dict) or not isinstance(data.get(key), str) or not data[key]:
            raise InputError(f"Missing or invalid metadata {key}: {path}")
        if not value or data[key] != value:
            raise InputError(f"Mismatched metadata {key}: {path}; expected={value!r}")
    return data


def read_registry(path):
    registry = json.loads(Path(path).read_text(encoding="utf-8"))
    if not isinstance(registry, dict) or not isinstance(registry.get("tests"), list):
        raise InputError(f"Invalid registry test collection: {path}")
    seen = set()
    for row in registry["tests"]:
        if (not isinstance(row, dict) or not isinstance(row.get("name"), str)
                or not row["name"] or not isinstance(row.get("job"), str)
                or not row["job"] or not isinstance(row.get("wired"), bool)):
            raise InputError(f"Invalid registry row: {path}")
        if row["name"] in seen:
            raise InputError(f"Duplicate registry name {row['name']}: {path}")
        seen.add(row["name"])
    if not seen:
        raise InputError(f"Empty registry: {path}")
    return registry


def compare(args):
    report = {"result": "input error", "errors": [], "jobs": {}}
    status = 2
    try:
        specs = [("petsc-fvm-gate", args.gate_junit, args.coverage_names, args.required_names)]
        specs.extend(args.required_job)
        ids = ["build-test", *(spec[0] for spec in specs)]
        if len(ids) != len(set(ids)):
            raise InputError(f"Duplicate required job IDs: {ids}")
        if {spec[0] for spec in args.required_job} & {"default", "gate"}:
            raise InputError("Required job ID collides with reserved default/gate report IDs")
        for directory in (args.default_junit, *(spec[1] for spec in specs)):
            if not Path(directory).is_dir():
                raise InputError(f"Expected JUnit job directory: {directory}")
        default, _ = read_job([args.default_junit], "default")
        report["jobs"]["default"] = default
        skipped = set(default["S"]) | set(default["U"])
        passed, assigned = set(), set()
        errors = report["errors"]
        # Legacy seven-only CLI fixtures need no run identity. Expanded artifacts
        # and every hosted comparison require it, including the default job.
        identity = bool(args.registry or args.required_names or args.required_job
                        or os.environ.get("GITHUB_SHA") or
                        list(Path(args.gate_junit).rglob("required-names.txt")))
        if identity:
            default["metadata"] = verify_metadata(args.default_junit, "build-test")
        expected_jobs = None
        if args.registry:
            registry = read_registry(args.registry)
            expected_jobs = {}
            for row in registry["tests"]:
                if row["wired"]:
                    expected_jobs.setdefault(row["job"], set()).add(row["name"])
            if set(expected_jobs) != set(ids) - {"build-test"}:
                raise InputError(f"Registry expected jobs {sorted(expected_jobs)}, got {ids[1:]}")
            default_copy = artifact_file(args.default_junit, "coverage-names.txt")
            if read_names(default_copy, "passed") != set(default["R"]):
                errors.append("build-test coverage-names differs from default R")
            for directory in (args.default_junit, *(spec[1] for spec in specs)):
                for filename in ("timings.txt", "cache.txt", "required-names.txt"):
                    artifact_file(directory, filename)
            default["evidence"] = {
                name: artifact_file(args.default_junit, name).read_text(encoding="utf-8")
                for name in ("timings.txt", "cache.txt")}
        for index, (job_id, directory, coverage_file, required_file) in enumerate(specs):
            label = "gate" if index == 0 else job_id
            data, roots = read_job([directory], label)
            report["jobs"][label] = data
            if identity:
                data["metadata"] = verify_metadata(directory, job_id)
            if expected_jobs is not None:
                data["evidence"] = {
                    name: artifact_file(directory, name).read_text(encoding="utf-8")
                    for name in ("timings.txt", "cache.txt")}
            if required_file is None:
                requirements = (read_names(artifact_file(directory, "required-names.txt"), "passed")
                                if identity else set(FVM))
            else:
                requirements = read_names(required_file, "passed")
            if not requirements:
                raise InputError(f"Empty required-names for {job_id}")
            if index == 0:
                errors.extend(acceptance_errors(roots))
                if identity and not FVM <= requirements:
                    errors.append(f"{job_id} missing assigned FVM names: {sorted(FVM - requirements)}")
            if expected_jobs is not None:
                expected = expected_jobs[job_id] | (FVM if index == 0 else set())
                if requirements != expected:
                    raise InputError(f"{job_id} required-names differs from registry: "
                                     f"missing={sorted(expected - requirements)}, "
                                     f"extra={sorted(requirements - expected)}")
            own_passed = set(data["R"])
            coverage = read_names(coverage_file, "passed")
            if coverage != own_passed:
                errors.append(f"{job_id} coverage-names differs from R: "
                              f"missing={sorted(own_passed - coverage)}, "
                              f"extra={sorted(coverage - own_passed)}")
            missing = requirements - own_passed
            if missing:
                errors.append(f"{job_id} missing required execution: {sorted(missing)}")
            data["required"] = sorted(requirements)
            # Failures outside testcase elements must not vanish from evidence.
            for path, root in roots.items():
                if any(list(root.iter(tag)) for tag in ("failure", "error")):
                    errors.append(f"{job_id} failure/error elements in {path}")
            passed |= own_passed
            assigned |= requirements
        required = FVM | assigned | (passed & skipped)
        report.update(mode=args.mode, C=sorted(required), covered=sorted(required & passed),
                      uncovered=sorted((skipped | required) - passed))
        baseline = read_registry(Path(__file__).with_name("ci_skip_jobs.json"))
        report["pending_baseline"] = sorted({row["name"] for row in baseline["tests"]} - passed)
        if args.skips_default:
            verify_written(args.skips_default, skipped, "skips")
        if required - passed:
            errors.append(f"Missing required execution: {sorted(required - passed)}")
        if args.mode == "full-b" and skipped - passed:
            errors.append(f"Full B missing default S/U execution: {sorted(skipped - passed)}")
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
    check.add_argument("--mode", choices=("conditional-c", "full-b"), default="conditional-c")
    check.add_argument("--required-job", nargs=4, action="append", default=[],
                       metavar=("ID", "JUNIT_DIR", "COVERAGE_FILE", "REQUIRED_NAMES_FILE"))
    check.add_argument("--required-names", help="Primary PETSc required-name copy")
    check.add_argument("--registry", help="Require every wired registry job and its exact assigned names")
    args = parser.parse_args()
    try:
        return extract(args) if args.command == "extract" else compare(args)
    except (OSError, ValueError, ET.ParseError) as exc:
        print(f"Input error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
