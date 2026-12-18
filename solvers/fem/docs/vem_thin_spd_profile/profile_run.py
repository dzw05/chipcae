#!/usr/bin/env python3
"""Offline evidence parser and serial collector for the frozen sym_spd gate.

No product instrumentation or CTest registration is installed. Raw artifacts are
kept in the caller's output directory; only sanitized summaries are publishable.
All timestamps are monotonic ns, never inferred from buffered stdout arrival.
"""
from __future__ import annotations

import argparse
import copy
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import time
import uuid

TEST = "solve_vem_thin_amg_sym_spd"
CASES = ((3.3, 1), (3.3, 47000), (33, 1), (33, 47000), (83, 1), (83, 47000))
IDENTITY = ("run_id", "pid", "process_start")
KEY = (*IDENTITY, "case_index", "pc", "stage", "invocation")
SCHEMA = "1.0"
MISSING = "not exposed by frozen stdout; external entry/return trace unavailable"
# The box dispatch contract fixes this trust root; an arbitrary directory named
# shim (or an environment-supplied substitute) does not identify the shared slot.
QUEUE_SHIM_DIR = Path("/workspace/tasks/shim")
SUMMARY_LIMIT_BYTES = 60000
EXTERNAL_FIELDS = ("diagnostic", "unavailable_measurements", "historical", "stages",
                   "comparison", "loaded_libraries", "artifact_manifest")
REVISIONS = ("resource_gate_revision", "missing_target_memory_revision", "shim_path_revision")
REVISION_DETAILS = ("tools", "artifacts", "tests", "synthetic_example", "current_dispatch")


def fields(line):
    result = {}
    for name, value in re.findall(r"(\w+)=([^\s]+)", line):
        try:
            result[name] = int(value) if re.fullmatch(r"[-+]?\d+", value) else float(value)
        except ValueError:
            result[name] = value
        if isinstance(result[name], float) and not math.isfinite(result[name]):
            result[name] = None
            result[name + "_unavailable_reason"] = "non-finite emitted value: " + value
    return result


def parse_ctest(text):
    """Classify explicit evidence, independently of the subprocess return code."""
    matches = re.findall(r"Test\s+#\d+:\s+(\S+)\s+\.+\s*(\*\*\*Not Run|\*\*\*Exception:\s*\w+|\*\*\*\w+|Passed|Not Run)\s+([\d.]+)\s+sec", text)
    matching = [m for m in matches if m[0] == TEST]
    if len(matching) > 1:
        raise ValueError("multiple original test outcomes in one run")
    match = matching[0] if matching else None
    outcome = match[1].replace("***", "").lower() if match else None
    wall = float(match[2]) if match else None
    classification = "abnormal_exit"
    if "preflight failed" in text or "预检失败" in text or "undefined symbol:" in text:
        classification = "infrastructure_failure"
    elif "not-run:" in text:
        classification = "not_run"
    elif "STOP resource gate:" in text or "external resource stop:" in text:
        classification = "resource_interception"
    elif outcome == "timeout":
        classification = "timeout"
    elif re.search(r"FAIL (?:\[rank \d+\] )?vem_thin_amg_sym_spd:", text):
        classification = "numerical_failure"
    elif outcome == "passed":
        classification = "passed"
    elif outcome in ("not run", "skipped"):
        classification = "not_run"
    return {"classification": classification, "outcome": outcome, "wall_s": wall,
            "skipped": outcome in ("skipped", "not run"), "original_test_found": bool(match)}


def check_record(completed=False):
    return {"completion": "complete" if completed else "unknown",
            "duration_s": None, "boundary_source": "frozen_control_flow" if completed else None,
            "unavailable_reason": MISSING, "uncertainty": "completion proof has no timing boundary"}


def parse_test_log(text):
    """Retain only observed cases, in frozen order; never shift missing summaries."""
    groups = []
    final = {"completion": "unknown", "spectrum": None,
             "rigid_mode_rejection_proven": False, "translation_witness_proven": False,
             "duration_s": None, "unavailable_reason": MISSING}
    suite_pass = False
    suite_finish = False
    current = None
    for raw in text.splitlines():
        line = re.sub(r"^\s*\d+:\s?", "", raw).strip()
        values = fields(line)
        if line.startswith("fixture "):
            index = len(groups)
            if index >= len(CASES) or (values.get("AR"), values.get("E_ratio")) != CASES[index]:
                raise ValueError("duplicate or reordered fixture")
            current = {"case_index": index, "ar": values["AR"], "e_ratio": values["E_ratio"],
                       "fixture": values, "pcs": [], "spectrum": None, "symmetry": None,
                       "lu": {}, "total_seconds": None, "summary_interval_s": None,
                       "summary_interval_unavailable_reason": "summary missing",
                       "fixture_duration_s": None, "fixture_duration_unavailable_reason": MISSING,
                       "durations": {"symmetry_s": None, "spectrum_s": None, "lu_s": None},
                       "checks": {"perturbation": check_record(), "matrix_rhs_equality": check_record()},
                       "matrix_dimension": None, "matrix_nnz": None, "factor_backend": None,
                       "factor_fill": None, "matrix_metadata_unavailable_reason": MISSING}
            groups.append(current)
        elif line.startswith("symmetry ") and current:
            if current["symmetry"] is not None:
                raise ValueError("duplicate symmetry record")
            current["symmetry"] = values
            current["durations"]["symmetry_s"] = values.get("seconds")
        elif line.startswith("spectrum "):
            # The final spectrum follows all six summaries, without a fixture line.
            if current and current["spectrum"] is None:
                current["spectrum"] = values
                current["durations"]["spectrum_s"] = values.get("seconds")
                # Reaching spectrum proves symmetry() returned, including perturbation.
                current["checks"]["perturbation"] = check_record(True)
            elif len(groups) == 6 and current["total_seconds"] is not None and final["spectrum"] is None:
                final["spectrum"] = values
                final["rigid_mode_rejection_proven"] = True
            else:
                raise ValueError("unassociated or duplicate spectrum")
        elif line.startswith("LU ") and current:
            if any(k in current["lu"] for k in values):
                raise ValueError("duplicate LU record")
            current["lu"].update(values)
            if "seconds" in values:
                current["durations"]["lu_s"] = values["seconds"]
        elif line.startswith("AMG AR="):
            if not current or (values.get("AR"), values.get("E_ratio")) != (current["ar"], current["e_ratio"]):
                raise ValueError("PC case identity mismatch")
            pcs = current["pcs"]
            if len(pcs) >= 2 or values.get("pc") != ("gamg", "boomeramg")[len(pcs)]:
                raise ValueError("duplicate or reordered PC")
            values["relative_solution_error"] = None
            values["solution_error_unavailable_reason"] = "not emitted (nonconvergence or interruption)"
            values["diagnostic"] = line.split(" ", 3)[-1]
            pcs.append(values)
            if len(pcs) == 2:
                current["checks"]["matrix_rhs_equality"] = check_record(True)
        elif line.startswith("AMG relative_solution_error="):
            if not current or not current["pcs"] or current["pcs"][-1]["relative_solution_error"] is not None:
                raise ValueError("unassociated or duplicate solution error")
            current["pcs"][-1].update(values)
            current["pcs"][-1]["solution_error_unavailable_reason"] = None
        elif line.startswith("case_peak_rss_mib="):
            if not current or current["total_seconds"] is not None:
                raise ValueError("unassociated or duplicate summary")
            current.update(values)
            index = current["case_index"]
            previous = groups[index - 1]["total_seconds"] if index else 0
            if previous is not None:
                interval = current["total_seconds"] - previous
                if interval < 0:
                    raise ValueError("decreasing cumulative summary")
                current["summary_interval_s"] = interval
                current["summary_interval_unavailable_reason"] = None
            else:
                current["summary_interval_unavailable_reason"] = "previous summary missing"
        elif line == "PASS vem_thin_amg_sym_spd":
            suite_pass = True
        elif line == "acceptance cases: 1 passed, 0 failed":
            suite_finish = True
    completed = suite_pass and suite_finish
    if completed and len(groups) == 6 and final["spectrum"] is not None:
        final["completion"] = "complete"
        final["translation_witness_proven"] = True
    return {"groups": groups, "unconstrained": final, "suite_completed": completed}


def read_samples(path):
    """Read flushed JSONL; tolerate only an incomplete final (unflushed) record."""
    lines = Path(path).read_text(encoding="utf-8").splitlines(keepends=True)
    result = []
    for index, line in enumerate(lines):
        try:
            row = json.loads(line)
        except json.JSONDecodeError:
            if index == len(lines) - 1 and not line.endswith("\n"):
                break
            raise
        if not isinstance(row, dict):
            raise ValueError("sample must be an object")
        if result and row["monotonic_ns"] <= result[-1]["monotonic_ns"]:
            raise ValueError("nonincreasing sample timestamps")
        result.append(row)
    return result


def resource_report(samples, host_samples=()):
    # Host and target streams have independent sampling times/gaps. Combine only their
    # limit observations, never treat host records as target memory probes.
    observations = [*samples, *host_samples]
    if not observations:
        return {"within_limits": None, "current_rss_mib": None, "lifetime_peak_rss_mib": None,
                "sampled_max_rss_mib": None, "sampled_max_is_lower_bound": True,
                "max_sample_gap_s": None, "host_sample_count": 0,
                "incomplete_target_memory": [],
                "unavailable_reason": "no target-process samples"}
    def maximum(key, rows=samples):
        values = [s[key] for s in rows if s.get(key) is not None]
        return max(values) if values else None
    def mib(value):
        return value / 1024 if value is not None else None
    incomplete_memory = [{"monotonic_ns": s["monotonic_ns"], "missing_fields": missing}
                         for s in samples
                         if (missing := [k for k in ("rss_kib", "vmhwm_kib") if s.get(k) is None])]
    # Absence is unknown, never zero. Retain every known breach even when the
    # other memory field is absent or a later sample is complete and in range.
    breaches = sorted({s["monotonic_ns"] for s in observations if
                s.get("load1", 0) > 6 or s.get("mem_available_kib", 4194304) < 4194304 or
                any(s.get(k) is not None and s[k] > 4194304 for k in ("rss_kib", "vmhwm_kib"))})
    gaps = [(b["monotonic_ns"] - a["monotonic_ns"]) / 1e9 for a, b in zip(samples, samples[1:])]
    host_gaps = [(b["monotonic_ns"] - a["monotonic_ns"]) / 1e9
                 for a, b in zip(host_samples, host_samples[1:])]
    return {"within_limits": False if breaches else None if incomplete_memory else True,
            "breach_timestamps_ns": breaches, "incomplete_target_memory": incomplete_memory,
            "current_rss_mib": mib(samples[-1].get("rss_kib")) if samples else None,
            "lifetime_peak_rss_mib": mib(maximum("vmhwm_kib")),
            "sampled_max_rss_mib": mib(maximum("rss_kib")), "sampled_max_is_lower_bound": True,
            "sample_count": len(samples), "max_sample_gap_s": max(gaps) if gaps else None,
            "host_sample_count": len(host_samples),
            "max_host_sample_gap_s": max(host_gaps) if host_gaps else None,
            "host_scope": "submission through CTest exit, including queue observations",
            "min_load1": min(s["load1"] for s in observations),
            "max_load1": maximum("load1", observations),
            "min_mem_available_kib": min(s["mem_available_kib"] for s in observations),
            "max_tasks": maximum("tasks"),
            "unavailable_reason": "target-process samples missing rss_kib or vmhwm_kib; memory limits unknown"
                                  if incomplete_memory else
                                  None if samples else "no target-process samples; host limits only",
            "uncertainty": "100 ms requested; actual gaps recorded; transient peaks can be missed"}


def sanitize(value):
    if isinstance(value, dict):
        return {k: sanitize(v) for k, v in value.items() if k.lower() not in ("hostname", "host", "username")}
    if isinstance(value, list):
        return [sanitize(v) for v in value]
    if isinstance(value, str):
        return re.sub(r"(?<![\w.>])/(?:[^\s\"':;,]+)", lambda m: "<private>/" + Path(m[0]).name, value)
    return value


def spans(envelope, samples):
    opened, closed, keys = {}, {}, set()
    for event in envelope.get("trace", []):
        if any(event.get(k) != envelope.get(k) for k in IDENTITY):
            raise ValueError("trace process/run identity mismatch")
        span_id = event["span_id"]
        if event["kind"] == "enter":
            key = tuple(event.get(k) for k in KEY)
            if span_id in opened or key in keys:
                raise ValueError("duplicate trace measurement identity")
            keys.add(key)
            opened[span_id] = event
        elif event["kind"] == "return":
            if span_id not in opened or span_id in closed:
                raise ValueError("unpaired or duplicate return")
            entry = opened[span_id]
            if any(entry.get(k) != event.get(k) for k in (*KEY, "tid", "parent_id")):
                raise ValueError("return identity mismatch")
            if event["monotonic_ns"] < entry["monotonic_ns"]:
                raise ValueError("negative span")
            closed[span_id] = event
        else:
            raise ValueError("unknown trace kind")
    result = []
    for span_id, entry in opened.items():
        end = closed.get(span_id, {}).get("monotonic_ns")
        start = entry["monotonic_ns"]
        if start < envelope["start_ns"] or (end is not None and end > envelope["end_ns"]):
            raise ValueError("trace outside run bounds")
        parent = entry.get("parent_id")
        if parent:
            if parent not in opened or opened[parent]["tid"] != entry["tid"]:
                raise ValueError("invalid trace parent")
            parent_end = closed.get(parent, {}).get("monotonic_ns", envelope["end_ns"])
            if start < opened[parent]["monotonic_ns"] or (end or envelope["end_ns"]) > parent_end:
                raise ValueError("child outside parent")
        duration = (end - start) / 1e9 if end is not None else None
        children = [closed[c]["monotonic_ns"] - e["monotonic_ns"] for c, e in opened.items()
                    if e.get("parent_id") == span_id and c in closed]
        exclusive = duration - sum(children) / 1e9 if duration is not None else None
        if exclusive is not None and exclusive < -1e-9:
            raise ValueError("overlapping children exceed parent")
        result.append({**{k: entry.get(k) for k in (*KEY, "tid", "parent_id", "stack")},
                       "span_id": span_id, "start_ns": start, "end_ns": end,
                       "duration_s": duration, "exclusive_s": exclusive,
                       "completion": "complete" if end is not None else "entered_without_return",
                       "elapsed_lower_bound_s": (envelope["end_ns"] - start) / 1e9 if end is None else None,
                       "boundary_source": entry.get("boundary_source", "external_entry_return"),
                       "unavailable_reason": None if end is not None else "return not observed",
                       "resource_samples": [s for s in samples if start <= s["monotonic_ns"] <= (end if end is not None else envelope["end_ns"])],
                       "uncertainty": "external trace clock; open intervals have no completion duration"})
    # Wall-time accounting is meaningful only for nonoverlapping spans in one thread.
    for i, a in enumerate(result):
        if a["end_ns"] is None:
            continue
        for b in result[i + 1:]:
            if b["end_ns"] is None:
                continue
            overlap = min(a["end_ns"], b["end_ns"]) - max(a["start_ns"], b["start_ns"])
            contains = ((a["start_ns"] <= b["start_ns"] and a["end_ns"] >= b["end_ns"]) or
                        (b["start_ns"] <= a["start_ns"] and b["end_ns"] >= a["end_ns"]))
            if overlap > 0:
                def ancestors(stage):
                    chain = set()
                    parent = stage.get("parent_id")
                    while parent is not None:
                        if parent in chain:
                            raise ValueError("cyclic trace hierarchy")
                        chain.add(parent)
                        parent = opened[parent].get("parent_id")
                    return chain
                related = a["span_id"] in ancestors(b) or b["span_id"] in ancestors(a)
                if not contains or not related or a["tid"] != b["tid"]:
                    raise ValueError("overlapping trace cannot be summed as exclusive wall time")
    return result


def logged_stages(envelope, parsed):
    result = []
    for group in parsed["groups"]:
        for pc in group["pcs"]:
            for field, stage in (("setup_s", "pc_setup"), ("solve_s", "product_solve")):
                if pc.get(field) is not None:
                    result.append((group["case_index"], pc["pc"], stage, pc[field]))
            if pc["pc"] == "gamg":
                for field, stage in (("symmetry_s", "symmetry_norm"), ("spectrum_s", "spectrum"), ("lu_s", "lu_reference")):
                    if group["durations"][field] is not None:
                        result.append((group["case_index"], None, stage, group["durations"][field]))
        if not group["pcs"]:
            # First PC diagnostic is buffered until after LU; earlier timers still exist.
            for field, stage in (("symmetry_s", "symmetry_norm"), ("spectrum_s", "spectrum"), ("lu_s", "lu_reference")):
                if group["durations"][field] is not None:
                    result.append((group["case_index"], None, stage, group["durations"][field]))
    if parsed["unconstrained"]["spectrum"]:
        result.append((None, None, "unconstrained_spectrum", parsed["unconstrained"]["spectrum"]["seconds"]))
    return [{**{k: envelope.get(k) for k in IDENTITY}, "case_index": case, "pc": pc,
             "stage": stage, "invocation": 1, "duration_s": duration, "exclusive_s": duration,
             "start_ns": None, "end_ns": None, "completion": "complete",
             "boundary_source": "original_steady_clock_field", "resource_samples": [],
             "unavailable_reason": "absolute boundaries not exposed; resource samples cannot be assigned",
             "uncertainty": "printed timer may exclude adjacent validation; nested subphases unavailable"}
            for case, pc, stage, duration in result]


def unavailable_stages(envelope, parsed):
    """Enumerate requested splits without inventing durations or sample alignment."""
    result = []
    def add(case, pc, names, completed, source):
        for name in names:
            result.append({**{k: envelope.get(k) for k in IDENTITY}, "case_index": case,
                "pc": pc, "stage": name, "invocation": 1, "start_ns": None, "end_ns": None,
                "duration_s": None, "exclusive_s": None, "duration_bounds_s": None,
                "completion": "complete" if completed else "unknown",
                "boundary_source": source, "unavailable_reason": MISSING, "resource_samples": [],
                "uncertainty": "control-flow completion only; stdout reception is not an execution clock"})
    for group in parsed["groups"]:
        index = group["case_index"]
        add(index, None, ["fixture_construction"], group["symmetry"] is not None,
            "vem_thin_amg.cpp:764-785")
        for pc in ("gamg", "boomeramg"):
            observed = next((p for p in group["pcs"] if p["pc"] == pc), None)
            complete = observed is not None or (pc == "gamg" and group["symmetry"] is not None)
            add(index, pc, ["product_preparation_assembly", "observation_assembly_copy", "observation_solution_copy_validation"],
                complete, "product_thermoelastic.cpp:621-1068,1266; vem_thin_amg.cpp:385-473")
            add(index, pc, ["amg_record_validation", "lu_solution_comparison"],
                parsed["suite_completed"], "vem_thin_amg.cpp:805-831")
        add(index, None, ["perturbation_scan", "perturbation_reassembly", "perturbation_rejection"],
            group["checks"]["perturbation"]["completion"] == "complete", "vem_thin_amg.cpp:546-570")
        add(index, None, ["spectrum_cg", "spectrum_eigenvalues", "spectrum_singular_values", "spectrum_overhead"],
            group["spectrum"] is not None, "vem_thin_amg.cpp:477-527")
        add(index, None, ["lu_factorization", "lu_first_solve", "lu_residual", "inverse_norm_transpose_solves",
                         "inverse_norm_forward_solves", "inverse_norm_safeguard", "lu_refinement_1",
                         "lu_refinement_2", "lu_refinement_3"],
            group["durations"]["lu_s"] is not None, "vem_thin_amg.cpp:572-687")
        add(index, "boomeramg", ["second_branch_matrix_rhs_equality"],
            group["checks"]["matrix_rhs_equality"]["completion"] == "complete", "vem_thin_amg.cpp:795-803")
    add(None, None, ["unconstrained_fixture", "unconstrained_rejection", "translation_witness"],
        parsed["unconstrained"]["completion"] == "complete", "vem_thin_amg.cpp:689-729,834-835")
    add(None, None, ["initialization", "cleanup"], parsed["suite_completed"], "main/PetscSession")
    return result


def attribute(events, samples):
    """One run envelope only; independent gate and evidence-completeness verdicts."""
    envelope = events
    for i, sample in enumerate(samples):
        if any(sample.get(k) != envelope.get(k) for k in IDENTITY):
            raise ValueError("sample process/run identity mismatch")
        if i and sample["monotonic_ns"] <= samples[i - 1]["monotonic_ns"]:
            raise ValueError("nonincreasing sample timestamps")
    host_samples = envelope.get("host_samples", [])
    for i, sample in enumerate(host_samples):
        # Legacy host.jsonl records are bound by their containing run directory.
        # New collectors also put run_id on every flushed host observation.
        if sample.get("run_id", envelope.get("run_id")) != envelope.get("run_id"):
            raise ValueError("host sample run identity mismatch")
        if i and sample["monotonic_ns"] <= host_samples[i - 1]["monotonic_ns"]:
            raise ValueError("nonincreasing host sample timestamps")
    resources = resource_report(samples, host_samples)
    parsed = parse_test_log(envelope.get("test_log", ""))
    ctest_text = envelope.get("ctest_log", "")
    test_text = envelope.get("test_log", "")
    # collect retains the full CTest stream in both fields. Parse it once, while
    # still accepting separate test-only failure context from offline fixtures.
    ctest = parse_ctest(ctest_text if ctest_text == test_text else ctest_text + "\n" + test_text)
    rc = envelope.get("returncode")
    complete = (len(parsed["groups"]) == 6 and parsed["suite_completed"] and
                all(len(g["pcs"]) == 2 and g["total_seconds"] is not None and
                    all(v is not None for v in g["durations"].values()) and
                    g["checks"]["perturbation"]["completion"] == "complete" for g in parsed["groups"]) and
                parsed["unconstrained"]["completion"] == "complete")
    wall = ctest["wall_s"]
    classification = ctest["classification"]
    if resources["within_limits"] is False:
        classification = "resource_interception"
    queue_shims = envelope.get("queue_shims")
    if queue_shims is not None and queue_shims.get("verified") is not True:
        classification = "infrastructure_failure"
    passed = (classification == "passed" and rc == 0 and not ctest["skipped"] and
              wall is not None and wall <= 600 and complete and
              not resources["incomplete_target_memory"])
    if classification == "passed" and not passed:
        classification = "incomplete" if rc == 0 and (not complete or resources["incomplete_target_memory"]) else "abnormal_exit"
    traced = spans(envelope, samples)
    stages = traced if envelope.get("trace") else logged_stages(envelope, parsed)
    elapsed = max(0, (envelope["end_ns"] - envelope["start_ns"]) / 1e9)
    exclusive = sum(s["exclusive_s"] or 0 for s in stages)
    if exclusive > elapsed + 0.1:
        raise ValueError("attributed duration exceeds observed wall")
    completed_stages = [s for s in stages if s["completion"] == "complete"]
    active = [s for s in traced if s["completion"] != "complete"]
    report = {"schema_version": SCHEMA, **{k: envelope.get(k) for k in IDENTITY},
              "mode": envelope.get("mode"), "returncode": rc, "ctest": ctest,
              "wall_s": wall, "observed_elapsed_s": elapsed,
              "gate": {"passed": passed, "classification": classification, "suite_complete": complete},
              **parsed, "stages": stages, "unavailable_measurements": unavailable_stages(envelope, parsed),
              "exclusive_total_s": exclusive,
              "unattributed_s": max(0, elapsed - exclusive),
              "active_stage": active[-1] if active else None,
              "last_completed_stage": (max(completed_stages, key=lambda s: s["end_ns"])["stage"] if traced else completed_stages[-1]["stage"]) if completed_stages else None,
              "remaining_budget_s": max(0, 600 - elapsed), "observed_overrun_bound_s": max(0, elapsed - 600),
              "resources": resources, "evidence_complete": False,
              "queue_shims": queue_shims,
              "queue_shims_unavailable_reason": "legacy run did not record canonical shim verification"
                                                if queue_shims is None else None,
              "evidence_gaps": [MISSING, "sampled resource extrema do not prove continuous limits"],
              "provenance": sanitize(copy.deepcopy(envelope.get("provenance", {}))),
              "uncertainty": "logged cumulative summaries are inter-summary intervals, not fixture times; no active stage inferred from stdout"}
    report["interruption"] = None if passed else {
        "last_completed_stage": report["last_completed_stage"],
        "active_stage": report["active_stage"],
        "elapsed_lower_bound_s": report["active_stage"]["elapsed_lower_bound_s"] if active else None,
        "remaining_budget_s": report["remaining_budget_s"],
        "candidate_interval": None if active else {
            "after": report["last_completed_stage"], "before": "suite_completion",
            "reason": "buffered stdout proves no active stage; all later work remains possible"},
        "unobserved_work": [s["stage"] for s in report["unavailable_measurements"] if s["completion"] != "complete"]}
    return sanitize(report)


def validate_evidence(report, raw_directory=None):
    """Validate serialization/provenance, without certifying a solver gate."""
    if "raw_evidence" in report:
        return verify_evidence(report, raw_directory)["valid"]
    try:
        json.dumps(report, allow_nan=False)
        if report.get("schema_version") != SCHEMA:
            return False
        required = ("gate", "groups", "stages", "provenance", "resources", "evidence_complete")
        if any(k not in report for k in required):
            return False
        provenance = report["provenance"]
        if not re.fullmatch(r"[0-9a-f]{40}", provenance.get("source_sha", "")):
            return False
        if not provenance.get("artifacts"):
            return False
        if any(not re.fullmatch(r"[0-9a-f]{64}", a.get("sha256", "")) for a in provenance["artifacts"]):
            return False
        if report["exclusive_total_s"] < 0 or report["unattributed_s"] < 0:
            return False
        for index, group in enumerate(report["groups"]):
            if (index >= 6 or group["case_index"] != index or
                    (group["ar"], group["e_ratio"]) != CASES[index] or
                    [p["pc"] for p in group["pcs"]] != ["gamg", "boomeramg"][:len(group["pcs"])]):
                return False
        if report["gate"]["passed"] and (report["returncode"] != 0 or
                report["ctest"]["outcome"] != "passed" or report["wall_s"] > 600 or
                report["resources"]["within_limits"] is False or
                (report["resources"].get("sample_count", 0) > 0 and
                 report["resources"]["within_limits"] is not True) or
                report["resources"].get("incomplete_target_memory") or
                (report.get("queue_shims") is not None and
                 report["queue_shims"].get("verified") is not True) or
                not report["gate"]["suite_complete"] or len(report["groups"]) != 6):
            return False
        keys = [tuple(s.get(k) for k in KEY) for s in report["stages"]]
        if len(set(keys)) != len(keys):
            return False
        return True
    except (ValueError, TypeError, KeyError):
        return False


def write_json(path, value):
    Path(path).write_text(json.dumps(value, ensure_ascii=False, indent=2, allow_nan=False) + "\n", encoding="utf-8")


def review_summary(report):
    """Keep measured numbers and verdicts; omit repeated text and local details."""
    summary = copy.deepcopy({k: v for k, v in report.items() if k not in EXTERNAL_FIELDS})
    for group in summary["groups"]:
        for pc in group["pcs"]:
            pc.pop("diagnostic", None)  # The same fields already have typed values.
        for check in group["checks"].values():
            check.pop("unavailable_reason", None)
            check.pop("uncertainty", None)
        for key in ("fixture_duration_unavailable_reason", "matrix_metadata_unavailable_reason",
                    "summary_interval_unavailable_reason"):
            group.pop(key, None)
    for key in REVISIONS:
        if key in summary:
            summary[key] = {k: v for k, v in summary[key].items() if k not in REVISION_DETAILS}
    if "diagnostic" in report:
        summary["diagnostic_summary"] = review_summary(report["diagnostic"])
    if "comparison" in report:
        summary["comparison_summary"] = {k: v for k, v in report["comparison"].items()
                                         if k not in ("records", "group_checks")}
    return summary


def external_values(report):
    values = {k: report[k] for k in EXTERNAL_FIELDS if k in report}
    values["group_details"] = report["groups"]
    if any(key in report for key in REVISIONS):
        values["revision_details"] = {key: report[key] for key in REVISIONS if key in report}
    return values


def json_bytes(value, *, indent=2):
    return (json.dumps(value, ensure_ascii=False, indent=indent, allow_nan=False) + "\n").encode("utf-8")


def evidence_reference(name, data):
    return {"name": name, "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}


def write_evidence(path, report, raw_directory=None, *, original_bytes=None):
    """Write a bounded review summary plus lossless local originals and hashes."""
    path = Path(path)
    raw_directory = Path(raw_directory) if raw_directory is not None else path.with_name(path.stem + "-raw")
    if "raw_evidence" in report:
        raise ValueError("input must be full original evidence, not an existing summary")
    original = json_bytes(report) if original_bytes is None else original_bytes
    if json.loads(original) != report:
        raise ValueError("original bytes do not match the report")
    files = {"evidence-original.json": original}
    refs = []
    for field, value in external_values(report).items():
        name, data = field + ".json", json_bytes(value)
        files[name] = data
        refs.append({"field": field, **evidence_reference(name, data)})
    summary = review_summary(report)
    summary["raw_evidence"] = {"format": "review-summary-1",
                               "original": evidence_reference("evidence-original.json", original),
                               "external_fields": refs}
    serialized = json_bytes(summary, indent=1)
    if len(serialized) > SUMMARY_LIMIT_BYTES:
        raise ValueError(f"review summary exceeds {SUMMARY_LIMIT_BYTES} bytes; no values truncated")
    # Never overwrite a previous collection with different bytes.
    raw_directory.mkdir(parents=True, exist_ok=True)
    for name, data in files.items():
        target = raw_directory / name
        if target.exists() and target.read_bytes() != data:
            raise ValueError(f"existing original differs: {name}")
    for name, data in files.items():
        (raw_directory / name).write_bytes(data)
    path.write_bytes(serialized)
    return summary


def verify_evidence(summary, raw_directory=None):
    """Fail closed on missing originals, hash failures or changed summary values."""
    verdict = {"valid": False, "gate_passed": False, "summary_valid": False,
               "raw_data_status": "原始数据不可核", "errors": []}
    try:
        # Gate checks use retained values even if local originals are unavailable.
        verdict["summary_valid"] = validate_evidence({k: v for k, v in summary.items()
                                                       if k != "raw_evidence"} | {"stages": []})
        if not verdict["summary_valid"]:
            raise ValueError("invalid summary gate/provenance")
        if raw_directory is None:
            raise ValueError("local original directory not supplied")
        manifest = summary["raw_evidence"]
        if manifest["format"] != "review-summary-1":
            raise ValueError("unknown summary format")
        contents = {}
        refs = [manifest["original"], *manifest["external_fields"]]
        for ref in refs:
            name = ref["name"]
            if not name or Path(name).name != name or name in (".", "..") or name in contents:
                raise ValueError("invalid or duplicate local artifact name")
            data = (Path(raw_directory) / name).read_bytes()
            if evidence_reference(name, data) != {k: ref[k] for k in ("name", "bytes", "sha256")}:
                raise ValueError(f"bytes/sha256 mismatch: {name}")
            contents[name] = json.loads(data)
        original = contents[manifest["original"]["name"]]
        values = external_values(original)
        if ([r["field"] for r in manifest["external_fields"]] != list(values) or
                any(contents[r["name"]] != values[r["field"]] for r in manifest["external_fields"])):
            raise ValueError("external fields do not match full original")
        expected = review_summary(original) | {"raw_evidence": manifest}
        if summary != expected:
            raise ValueError("summary differs from full original")
        if not validate_evidence(original) or ("diagnostic" in original and
                                               not validate_evidence(original["diagnostic"])):
            raise ValueError("invalid original gate/provenance")
        verdict.update(valid=True, gate_passed=summary["gate"]["passed"], raw_data_status="原始数据已核对")
    except (OSError, ValueError, TypeError, KeyError) as exc:
        verdict["errors"].append(str(exc))
    return verdict


def summarize_run(directory):
    """Attribute both flushed streams from one run, including failed runs."""
    envelope = json.loads((directory / "run.json").read_text(encoding="utf-8"))
    samples_path = directory / "samples.jsonl"
    host_path = directory / "host.jsonl"
    if host_path.exists():
        envelope["host_samples"] = read_samples(host_path)
    return attribute(envelope, read_samples(samples_path) if samples_path.exists() else [])


def sha256(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def validate_registration(registration):
    tests = registration.get("tests", [])
    if len(tests) != 1 or tests[0].get("name") != TEST:
        raise ValueError("registration must select exactly the original test")
    test = tests[0]
    command = test.get("command", [])
    props = {p["name"]: p["value"] for p in test.get("properties", [])}
    if (len(command) != 2 or Path(command[0]).name != "chipcae_test_vem_thin_amg" or
            command[1] != "sym_spd" or props.get("TIMEOUT") != 600 or
            set(props.get("LABELS", [])) != {"solve", "numerical", "module", "owner:M3"} or
            not {"OPENBLAS_NUM_THREADS=1", "OMP_NUM_THREADS=1"}.issubset(props.get("ENVIRONMENT", []))):
        raise ValueError("frozen command, labels, threads or TIMEOUT drift")
    return command


def host_resources(proc=Path("/proc")):
    memory = re.search(r"^MemAvailable:\s+(\d+)", (proc / "meminfo").read_text(), re.M)
    return {"monotonic_ns": time.monotonic_ns(),
            "load1": float((proc / "loadavg").read_text().split()[0]),
            "mem_available_kib": int(memory[1])}


def quiet(row):
    return row["load1"] <= 6 and row["mem_available_kib"] >= 4194304


def proc_sample(pid, run_id, proc=Path("/proc")):
    target = proc / str(pid)
    stat = (target / "stat").read_text().rsplit(")", 1)[1].split()
    status = (target / "status").read_text()
    if re.search(r"^State:\s+Z", status, re.M):
        raise ProcessLookupError("target has exited")
    def number(name):
        match = re.search(r"^" + name + r":\s+(\d+)", status, re.M)
        if not match:
            raise ValueError("missing target status field " + name)
        return int(match[1])
    return {"run_id": run_id, "pid": pid, "process_start": int(stat[19]),
            **host_resources(proc), "rss_kib": number("VmRSS"),
            "vmhwm_kib": number("VmHWM"), "tasks": number("Threads")}


def descendants(pid):
    result = [pid]
    for parent in result:
        try:
            children = Path(f"/proc/{parent}/task/{parent}/children").read_text().split()
            result.extend(int(c) for c in children if int(c) not in result)
        except (FileNotFoundError, ProcessLookupError):
            pass
    return result


def collect(args):
    """Fail closed, without retries; never terminate a queued shim command.

    Set CHIPCAE_UCX_PREFLIGHT to the existing host preflight script. A diagnostic
    requires its successful baseline in the sibling baseline directory. Baseline
    only monitors host resources; diagnostic additionally samples target /proc.
    """
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    build = args.build.resolve(strict=True)
    repo = Path(__file__).resolve().parents[4]
    env = dict(os.environ, OPENBLAS_NUM_THREADS="1", OMP_NUM_THREADS="1")
    run = {"run_id": args.mode + "-" + uuid.uuid4().hex, "mode": args.mode,
           "pid": None, "process_start": None, "start_ns": time.monotonic_ns(),
           "end_ns": time.monotonic_ns(), "trace": [], "returncode": None,
           "test_log": "", "ctest_log": "", "build": str(build), "prechecks": [],
           "queue_shims": {"verified": False, "tools": {}, "failure_reason": "not yet verified"}}
    def command(argv, filename):
        with (out / filename).open("w") as log:
            proc = subprocess.run(argv, env=env, cwd=repo, stdout=log, stderr=subprocess.STDOUT, check=False)
        if proc.returncode:
            raise RuntimeError(f"preflight failed: {filename} exit={proc.returncode}")
        return (out / filename).read_text()
    frozen = ["solvers/fem/tests/vem_thin_amg.cpp", "solvers/fem/src/product_thermoelastic.cpp",
              "solvers/fem/CMakeLists.txt"]
    source_hashes = {p: sha256(repo / p) for p in frozen}
    run["provenance"] = {"source_sha": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=repo, text=True).strip(),
                         "main_sha": subprocess.check_output(["git", "rev-parse", "origin/main"], cwd=repo, text=True).strip(),
                         "source_hashes": source_hashes, "collector_sha256": sha256(__file__),
                         "artifacts": []}
    try:
        # Resolve symlinks as well as PATH. The real wrappers live in the fixed
        # shared-slot directory (both tool symlinks normally lead to _slot.sh).
        # Verify both before dispatching any command, without modifying PATH.
        for tool in ("cmake", "ctest"):
            selected = shutil.which(tool, path=env.get("PATH"))
            real = Path(selected).resolve(strict=True) if selected else None
            run["queue_shims"]["tools"][tool] = {"selected_path": selected,
                "real_path": str(real) if real else None}
            if real is None or real.parent != QUEUE_SHIM_DIR:
                run["queue_shims"]["failure_reason"] = tool + " does not resolve inside the trusted queue shim directory"
                raise RuntimeError("preflight failed: " + run["queue_shims"]["failure_reason"])
            run["queue_shims"]["tools"][tool]["sha256"] = sha256(real)
        run["queue_shims"].update(verified=True, failure_reason=None)
        command(["git", "status", "--porcelain"], "source-status.log")
        command(["git", "merge-base", "--is-ancestor", "198d421ca1bb", "origin/main"], "upstream.log")
        for tool in (["cmake", "--version"], ["ctest", "--version"], ["c++", "--version"]):
            command(tool, tool[0] + "-version.log")
        shutil.copyfile(build / "CMakeCache.txt", out / "CMakeCache.txt")
        cache = (out / "CMakeCache.txt").read_text()
        if "CMAKE_BUILD_TYPE:STRING=Release" not in cache:
            raise RuntimeError("preflight failed: Release configuration required")
        preflight = Path(env["CHIPCAE_UCX_PREFLIGHT"]).resolve(strict=True)
        run["provenance"]["preflight_sha256"] = sha256(preflight)
        precheck = host_resources()
        run["prechecks"].append(precheck)
        if not quiet(precheck):
            run["ctest_log"] = "not-run: quiet window unavailable"
            return 2
        with (out / "preflight.log").open("w") as log:
            checked = subprocess.run([sys.executable, str(preflight), str(build)], env=env,
                                     stdout=subprocess.PIPE, stderr=log, text=True, check=False)
        if checked.returncode:
            raise RuntimeError("preflight failed: library unification")
        pin = checked.stdout.strip()
        (out / "preflight.pin").write_text(pin + "\n")
        if pin:
            env["LD_PRELOAD"] = pin + (":" + env["LD_PRELOAD"] if env.get("LD_PRELOAD") else "")
        run["library_environment"] = {k: env.get(k) for k in ("LD_LIBRARY_PATH", "LD_PRELOAD", "OPENBLAS_NUM_THREADS", "OMP_NUM_THREADS")}
        command(["ctest", "--test-dir", str(build), "-N", "-V", "-R", "^" + TEST + "$"], "discovery.log")
        registration = json.loads(command(["ctest", "--test-dir", str(build), "--show-only=json-v1", "-R", "^" + TEST + "$"], "registration.json"))
        executable = Path(validate_registration(registration)[0]).resolve(strict=True)
        run["provenance"]["binary_sha256"] = sha256(executable)
        run["provenance"]["registration_sha256"] = sha256(out / "registration.json")
        # These are the same build and resolved library inputs used for each run.
        command(["ldd", str(executable)], "ldd.log")
        libraries = {}
        for path in re.findall(r"(?:=>\s+|^\s*)(/\S+)", (out / "ldd.log").read_text(), re.M):
            real = Path(path).resolve(strict=True)
            libraries[str(real)] = sha256(real)
        run["library_hashes"] = libraries
        if args.mode == "diagnostic":
            baseline = json.loads((out.parent / "baseline" / "run.json").read_text())
            baseline_report = summarize_run(out.parent / "baseline")
            if not baseline_report["gate"]["passed"]:
                raise RuntimeError("preflight failed: baseline did not pass; no automatic retry")
            for key in ("build", "library_environment", "library_hashes"):
                if baseline[key] != run[key]:
                    raise RuntimeError("preflight failed: baseline/diagnostic mismatch: " + key)
            for key in ("source_sha", "source_hashes", "binary_sha256", "registration_sha256", "preflight_sha256"):
                if baseline["provenance"][key] != run["provenance"][key]:
                    raise RuntimeError("preflight failed: baseline/diagnostic provenance mismatch: " + key)
        run["prechecks"].append(host_resources())
        if not quiet(run["prechecks"][-1]):
            run["ctest_log"] = "not-run: quiet window unavailable"
            return 2
        argv = ["ctest", "--test-dir", str(build), "-j1", "-V", "--no-tests=error", "-R", "^" + TEST + "$", "--output-on-failure"]
        run["command"] = argv
        run["submitted_ns"] = time.monotonic_ns()
        actual_ctest = None
        samples = []
        with (out / "ctest.log").open("w") as log, (out / "samples.jsonl").open("w", buffering=1) as sample_log, (out / "host.jsonl").open("w", buffering=1) as host_log:
            proc = subprocess.Popen(argv, env=env, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
            run["shim_pid"] = proc.pid
            stopped = False
            while proc.poll() is None:
                host = {"run_id": run["run_id"], **host_resources()}
                host_log.write(json.dumps(host, allow_nan=False) + "\n")
                for pid in descendants(proc.pid):
                    try:
                        exe = Path(f"/proc/{pid}/exe").resolve(strict=True)
                        if exe.name == "ctest" and actual_ctest is None:
                            actual_ctest = host["monotonic_ns"]
                            run["postqueue_resources"] = host
                        if exe == executable and run["pid"] is None:
                            first = proc_sample(pid, run["run_id"])
                            run.update({k: first[k] for k in IDENTITY})
                            run["start_ns"] = int(first["process_start"] * 1e9 / os.sysconf("SC_CLK_TCK"))
                            run["target_first_seen_ns"] = first["monotonic_ns"]
                            run["target_start_resources"] = host
                            (out / "process.maps").write_text(Path(f"/proc/{pid}/maps").read_text())
                            (out / "process.status").write_text(Path(f"/proc/{pid}/status").read_text())
                    except (OSError, ProcessLookupError):
                        continue
                breach = not quiet(host)
                if run["pid"] is not None and args.mode == "diagnostic":
                    try:
                        row = proc_sample(run["pid"], run["run_id"])
                        if row["process_start"] != run["process_start"]:
                            raise ValueError("target PID reused")
                        sample_log.write(json.dumps(row, allow_nan=False) + "\n")
                        samples.append(row)
                        breach |= max(row["vmhwm_kib"], row["rss_kib"]) > 4194304
                    except (FileNotFoundError, ProcessLookupError):
                        pass
                # Stop only after real ctest/target dispatch; never kill a queued command.
                if breach and actual_ctest is not None and not stopped:
                    run["external_stop"] = {"reason": "external resource stop: host or target exceeds frozen limit", **host}
                    os.killpg(proc.pid, signal.SIGTERM)
                    stopped = True
                time.sleep(.1)
            run["returncode"] = proc.wait()
        run["end_ns"] = time.monotonic_ns()
        run["queue_delay_upper_bound_s"] = (actual_ctest - run["submitted_ns"]) / 1e9 if actual_ctest else None
        run["queue_uncertainty"] = "real ctest first observed at 100 ms polling resolution; includes launcher initialization"
        run["ctest_log"] = (out / "ctest.log").read_text(errors="replace")
        if run.get("external_stop"):
            run["ctest_log"] += "\n" + run["external_stop"]["reason"]
        run["test_log"] = run["ctest_log"]
        if source_hashes != {p: sha256(repo / p) for p in frozen} or run["provenance"]["binary_sha256"] != sha256(executable):
            raise RuntimeError("preflight failed: frozen inputs changed during execution")
        parsed_wall = parse_ctest(run["ctest_log"])["wall_s"]
        run["process_observed_elapsed_s"] = (run["end_ns"] - run["start_ns"]) / 1e9
        if parsed_wall is not None:
            # Log timers are compared to authoritative CTest wall, excluding queue/cleanup.
            run["end_ns"] = run["start_ns"] + round(parsed_wall * 1e9)
        return run["returncode"]
    except (OSError, KeyError, ValueError, RuntimeError) as exc:
        run["ctest_log"] += "\npreflight failed: " + str(exc)
        run["end_ns"] = time.monotonic_ns()
        return 2
    finally:
        if run["end_ns"] < run["start_ns"]:
            run["end_ns"] = time.monotonic_ns()
        # Even rejection before the first command leaves a hashable artifact;
        # run.json itself cannot carry its own hash.
        write_json(out / "queue-shims.json", run["queue_shims"])
        run["provenance"]["artifacts"] = [{"name": p.name, "sha256": sha256(p)} for p in sorted(out.iterdir()) if p.is_file()]
        write_json(out / "run.json", run)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    summary = sub.add_parser("summarize")
    summary.add_argument("--run", type=Path, required=True)
    summary.add_argument("--out", type=Path, required=True)
    summary.add_argument("--raw-dir", type=Path)
    compact = sub.add_parser("compact", help="split existing evidence without running the solver")
    compact.add_argument("--input", type=Path, required=True)
    compact.add_argument("--out", type=Path, required=True)
    compact.add_argument("--raw-dir", type=Path)
    verify = sub.add_parser("verify", help="check summary verdicts against local originals")
    verify.add_argument("--evidence", type=Path, required=True)
    verify.add_argument("--raw-dir", type=Path)
    collector = sub.add_parser("collect")
    collector.add_argument("--build", type=Path, required=True)
    collector.add_argument("--out", type=Path, required=True)
    collector.add_argument("--mode", choices=("baseline", "diagnostic"), required=True)
    args = parser.parse_args()
    if args.command == "summarize":
        report = summarize_run(args.run)
        write_evidence(args.out, report, args.raw_dir)
        return 0
    if args.command == "compact":
        original = args.input.read_bytes()
        write_evidence(args.out, json.loads(original), args.raw_dir, original_bytes=original)
        return 0
    if args.command == "verify":
        raw = args.raw_dir if args.raw_dir is not None else args.evidence.with_name(args.evidence.stem + "-raw")
        verdict = verify_evidence(json.loads(args.evidence.read_text(encoding="utf-8")), raw)
        print(json.dumps(verdict, ensure_ascii=False, allow_nan=False))
        return 0 if verdict["valid"] else 1
    return collect(args)


if __name__ == "__main__":
    sys.exit(main())
