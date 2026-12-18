"""Standalone acceptance tests; run with ``python3 -B test_profile_run.py``.

The proposed Python interface is intentionally local to this optional tool:
parse_test_log -> groups, unconstrained, suite_completed; parse_ctest ->
classification, outcome, wall_s, skipped. attribute consumes a run envelope
(identity, raw test/CTest text, returncode, monotonic bounds, trace events) and
samples, and returns the evidence report. validate_evidence returns a bool.
Invalid order/identity must raise ValueError rather than silently merge data.

Trace records use enter/return, span_id/parent_id, stage and monotonic_ns;
identity is (run_id, pid, process_start, case_index, pc, stage, invocation).
An offline run directory contains run.json (the envelope), samples.jsonl.
All fixtures below are synthetic; no solver execution or host tools required.
"""

from __future__ import annotations

import copy
import hashlib
import importlib.util
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock


DIRECTORY = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location("thin_spd_profile", DIRECTORY / "profile_run.py")
PROFILE = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = PROFILE
SPEC.loader.exec_module(PROFILE)

CASES = ((3.3, 1), (3.3, 47000), (33, 1), (33, 47000), (83, 1), (83, 47000))
IDENTITY = {"run_id": "synthetic-baseline", "pid": 42, "process_start": 12345}
SUITE_PASS = "PASS vem_thin_amg_sym_spd\nacceptance cases: 1 passed, 0 failed\n"
FINAL_SPECTRUM = (
    "spectrum lambda_min=-1e-9 lambda_max=1e6 kappa_ritz=-1e15 "
    "sigma_min=1e-9 sigma_max=1e6 iterations=24 seconds=0.05\n"
)


def group_text(ar, contrast, total=10, boomer_s=2, reason=2):
    """Match the frozen executable's output grammar, including silent checks."""
    lines = [
        f"fixture nx=48 ny=16 nz=8 AR={ar} E_ratio={contrast} "
        "nu=.3 alpha_soft=1e-5 alpha_stiff=2e-5 delta_T=100",
        "symmetry norm_inf=1e8 relative_defect=0 seconds=0.02",
        "spectrum lambda_min=1 lambda_max=1e8 kappa_ritz=1e8 "
        "sigma_min=1 sigma_max=1e8 iterations=1000 seconds=0.5",
        "LU kappa_inf=1e9 kappa_u=1.1102230246251565e-7 residual_before=1e-13",
        "LU residual_after=1e-14 refinement_steps=3 seconds=3 rss_mib=600",
    ]
    for pc, levels, complexity, solve_s in (("gamg", 4, 1.15, 1), ("boomeramg", -1, -1, boomer_s)):
        message = "vem/solver: diag" if reason > 0 else "KSP/PC failed explicit product solver contract"
        lines.append(
            f"AMG AR={ar} E_ratio={contrast} {message} reason={reason} iterations=96 "
            f"ksp_residual=1e-17 true_residual=5e-12 pc={pc} levels={levels} "
            f"operator_complexity={complexity} setup_s=0.25 solve_s={solve_s} "
            "rss_after_assembly_mib=200 rss_after_setup_mib=250 rss_after_solve_mib=300"
        )
        if reason > 0:
            lines.append("AMG relative_solution_error=1e-9")
    lines.append(f"case_peak_rss_mib=600 total_seconds={total}")
    return "\n".join(lines) + "\n"


def complete_log(*, final=True, suite=True, reason=2):
    text = "".join(group_text(ar, ratio, 10 * (i + 1), reason=reason)
                   for i, (ar, ratio) in enumerate(CASES))
    return text + (FINAL_SPECTRUM if final else "") + (SUITE_PASS if suite else "")


def ctest_text(outcome="Passed", wall="60.10"):
    return (
        "    Start 84: solve_vem_thin_amg_sym_spd\n"
        f"1/1 Test #84: solve_vem_thin_amg_sym_spd ....... {outcome} {wall} sec\n"
        f"Total Test time (real) = {wall} sec\n"
    )


def run_envelope(test_log=None, *, outcome="Passed", rc=0, wall="60.10", trace=()):
    return {
        **IDENTITY,
        "mode": "baseline",
        "test_log": complete_log() if test_log is None else test_log,
        "ctest_log": ctest_text(outcome, wall),
        "returncode": rc,
        "start_ns": 0,
        "end_ns": int(float(wall) * 1_000_000_000),
        "trace": list(trace),
        "provenance": {
            "source_sha": "b079ce13b2260ced653a47e01f996f6150592297",
            "artifacts": [{"name": "synthetic.log", "sha256": hashlib.sha256(b"synthetic").hexdigest()}],
        },
    }


def sample(at=0, **overrides):
    return {
        **IDENTITY, "monotonic_ns": at, "rss_kib": 204800, "vmhwm_kib": 307200,
        "tasks": 1, "load1": 1, "mem_available_kib": 8388608, **overrides,
    }


def trace_event(kind, span_id, stage, at, parent_id=None, **overrides):
    return {
        **IDENTITY, "tid": 42, "case_index": 0, "pc": "gamg", "invocation": 1,
        "kind": kind, "span_id": span_id, "parent_id": parent_id,
        "stage": stage, "monotonic_ns": int(at * 1_000_000_000),
        "boundary_source": "external_entry_return", "stack": ["numerical", stage], **overrides,
    }


class ProfileAcceptance(unittest.TestCase):
    def test_summary_archives_exact_original_and_checks_every_sha256(self):
        report = self.report()
        report["diagnostic"] = copy.deepcopy(report)
        report["comparison"] = {"records": [{"seconds": 12}], "same_binary": True}
        original = (json.dumps(report, indent=4) + "\n").encode()
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            output, raw = root / "evidence.json", root / "raw"
            PROFILE.write_evidence(output, report, raw, original_bytes=original)
            summary = json.loads(output.read_text())
            self.assertNotIn("stages", summary)
            self.assertNotIn("diagnostic", summary)
            self.assertNotIn("unavailable_measurements", summary)
            for actual, original_group in zip(summary["groups"], report["groups"]):
                for pc, original_pc in zip(actual["pcs"], original_group["pcs"]):
                    self.assertEqual(pc, {k: v for k, v in original_pc.items() if k != "diagnostic"})
                self.assertEqual(actual["lu"], original_group["lu"])
            self.assertEqual(summary["diagnostic_summary"]["resources"], report["resources"])
            manifest = summary["raw_evidence"]
            self.assertEqual((raw / manifest["original"]["name"]).read_bytes(), original)
            refs = [manifest["original"], *manifest["external_fields"]]
            for ref in refs:
                data = (raw / ref["name"]).read_bytes()
                self.assertEqual(ref["bytes"], len(data))
                self.assertEqual(ref["sha256"], hashlib.sha256(data).hexdigest())
            self.assertTrue(PROFILE.validate_evidence(summary, raw))
            self.assertTrue(PROFILE.verify_evidence(summary, raw)["gate_passed"])
            for ref in refs:
                target = raw / ref["name"]
                data = target.read_bytes()
                target.write_bytes(data[:-1] + b" ")  # Same size, different SHA-256.
                verdict = PROFILE.verify_evidence(summary, raw)
                self.assertFalse(verdict["valid"], ref["name"])
                self.assertFalse(verdict["gate_passed"], ref["name"])
                target.unlink()
                self.assertFalse(PROFILE.verify_evidence(summary, raw)["valid"], ref["name"])
                target.write_bytes(data)

    def test_summary_missing_original_cannot_pass_verification(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            summary = PROFILE.write_evidence(root / "evidence.json", self.report(), root / "raw")
            self.assertFalse(PROFILE.validate_evidence(summary))
            (root / "raw" / summary["raw_evidence"]["original"]["name"]).unlink()
            result = subprocess.run([sys.executable, "-B", str(DIRECTORY / "profile_run.py"),
                                     "verify", "--evidence", str(root / "evidence.json"),
                                     "--raw-dir", str(root / "raw")],
                                    capture_output=True, text=True, check=False)
            self.assertEqual(result.returncode, 1, result.stderr)
            verdict = json.loads(result.stdout)
            self.assertFalse(verdict["valid"])
            self.assertFalse(verdict["gate_passed"])
            self.assertEqual(verdict["raw_data_status"], "原始数据不可核")

    def test_summary_tampering_cannot_override_recorded_gate(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            summary = PROFILE.write_evidence(root / "evidence.json", self.report(), root / "raw")
            summary["groups"][0]["pcs"][0]["iterations"] += 1
            self.assertFalse(PROFILE.verify_evidence(summary, root / "raw")["valid"])

    def test_default_summarize_writes_summary_and_local_full_evidence(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "run.json").write_text(json.dumps(run_envelope()))
            output = root / "evidence.json"
            result = subprocess.run([sys.executable, "-B", str(DIRECTORY / "profile_run.py"),
                                     "summarize", "--run", str(root), "--out", str(output)],
                                    capture_output=True, text=True, check=False)
            self.assertEqual(result.returncode, 0, result.stderr)
            summary = json.loads(output.read_text())
            self.assertIn("raw_evidence", summary)
            self.assertNotIn("stages", summary)
            self.assertTrue(PROFILE.validate_evidence(summary, root / "evidence-raw"))

    def test_summary_size_limit_and_no_silent_truncation(self):
        report = self.report()
        report["unavailable_measurements"] *= 200
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            output = root / "evidence.json"
            summary = PROFILE.write_evidence(output, report, root / "raw")
            self.assertLessEqual(output.stat().st_size, 60000)
            self.assertEqual(len(summary["groups"]), 6)
            self.assertEqual(summary["gate"], report["gate"])
            report["provenance"]["oversized"] = "x" * 60000
            with self.assertRaisesRegex(ValueError, "60000"):
                PROFILE.write_evidence(root / "too-large.json", report, root / "large-raw")
            self.assertFalse((root / "too-large.json").exists())

    def test_checked_in_summary_fits_review_budget(self):
        evidence = DIRECTORY / "evidence.json"
        self.assertLessEqual(evidence.stat().st_size, 60000)
        summary = json.loads(evidence.read_text())
        self.assertIn("raw_evidence", summary)
        self.assertEqual(len(summary["groups"]), 6)
        self.assertEqual(len(summary["diagnostic_summary"]["groups"]), 6)

    def test_collector_rejects_another_shim_directory_before_dispatch(self):
        self.check_untrusted_shim(symlink=False)

    def test_collector_rejects_shim_symlink_to_tool_outside_trusted_directory(self):
        self.check_untrusted_shim(symlink=True)

    def test_collector_checks_ctest_when_cmake_uses_the_trusted_shim(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            trusted, impostor = root / "trusted-slot", root / "shim"
            trusted.mkdir()
            impostor.mkdir()
            marker = root / "unexpected-dispatch"
            for script in (trusted / "_slot.sh", impostor / "ctest"):
                script.write_text("#!/bin/sh\ntouch \"$PROFILE_DISPATCH_MARKER\"\nexit 37\n")
                script.chmod(0o755)
            (trusted / "cmake").symlink_to(trusted / "_slot.sh")
            env = {"PATH": os.pathsep.join((str(impostor), str(trusted), os.environ.get("PATH", ""))),
                   "PROFILE_DISPATCH_MARKER": str(marker)}
            out = root / "run"
            # Substitute only the trust root in this unit fixture; the CLI has
            # no environment override. No real box tools or build slot needed.
            with mock.patch.object(PROFILE, "QUEUE_SHIM_DIR", trusted), mock.patch.dict(os.environ, env):
                rc = PROFILE.collect(SimpleNamespace(build=root, out=out, mode="baseline"))
            self.assertEqual(rc, 2)
            self.assertFalse(marker.exists())
            report = PROFILE.summarize_run(out)
            self.assertFalse(report["gate"]["passed"])
            self.assertEqual(report["gate"]["classification"], "infrastructure_failure")
            self.assertIn("cmake", report["queue_shims"]["tools"])
            self.assertRegex(report["queue_shims"]["tools"]["cmake"]["sha256"], r"^[0-9a-f]{64}$")
            self.assertIn("ctest", report["queue_shims"]["failure_reason"])
            self.assertTrue(PROFILE.validate_evidence(report))

    def check_untrusted_shim(self, *, symlink):
        # The bug is accepting any parent named shim, including symlink escapes.
        # Real executable fixtures reveal accidental dispatch without a solver run.
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            shim = root / "shim"
            shim.mkdir()
            marker = root / "unexpected-dispatch"
            for name in ("cmake", "ctest"):
                script = root / name if symlink else shim / name
                script.write_text("#!/bin/sh\ntouch \"$PROFILE_DISPATCH_MARKER\"\nexit 37\n")
                script.chmod(0o755)
                if symlink:
                    (shim / name).symlink_to(script)
            env = dict(os.environ, PATH=str(shim) + os.pathsep + os.environ.get("PATH", ""),
                       PROFILE_DISPATCH_MARKER=str(marker))
            out = root / "run"
            result = subprocess.run([sys.executable, "-B", str(DIRECTORY / "profile_run.py"),
                                     "collect", "--build", str(root), "--out", str(out),
                                     "--mode", "baseline"], env=env,
                                    capture_output=True, text=True, check=False)
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertFalse(marker.exists(), "untrusted tools must never be executed")
            report = PROFILE.summarize_run(out)
            self.assertFalse(report["gate"]["passed"])
            self.assertEqual(report["gate"]["classification"], "infrastructure_failure")
            self.assertFalse(report["queue_shims"]["verified"])
            self.assertTrue(PROFILE.validate_evidence(report))

    def test_failed_shim_verification_vetoes_pass_and_forged_green(self):
        envelope = run_envelope()
        envelope["queue_shims"] = {"verified": False, "tools": {},
                                   "failure_reason": "untrusted queue shim path"}
        report = self.report(envelope)
        self.assertFalse(report["gate"]["passed"])
        self.assertEqual(report["ctest"]["outcome"], "passed")
        self.assertEqual(report["returncode"], 0)
        self.assertEqual(report["gate"]["classification"], "infrastructure_failure")
        report["gate"]["passed"] = True
        self.assertFalse(PROFILE.validate_evidence(report))

    def required(self, mapping, key):
        self.assertIsInstance(mapping, dict)
        self.assertIn(key, mapping, f"missing profiling evidence field: {key}")
        return mapping[key]

    def groups(self, text=None):
        parsed = PROFILE.parse_test_log(complete_log() if text is None else text)
        return self.required(parsed, "groups")

    def report(self, envelope=None, samples=None):
        return PROFILE.attribute(run_envelope() if envelope is None else envelope,
                                 [sample()] if samples is None else samples)

    def gate(self, envelope):
        return self.required(self.report(envelope), "gate")

    def test_complete_log_has_exactly_six_ordered_groups_and_twelve_pcs(self):
        groups = self.groups()
        self.assertEqual(len(groups), 6)
        for index, (group, (ar, ratio)) in enumerate(zip(groups, CASES)):
            self.assertEqual(group["case_index"], index)
            self.assertAlmostEqual(group["ar"], ar, delta=1e-12)
            self.assertEqual(group["e_ratio"], ratio)
            self.assertEqual([pc["pc"] for pc in group["pcs"]], ["gamg", "boomeramg"])
        self.assertEqual(len({(g["case_index"], p["pc"]) for g in groups for p in g["pcs"]}), 12)

    def test_pc_numerics_times_error_and_unavailable_boomer_hierarchy_are_preserved(self):
        gamg, boomer = self.groups()[0]["pcs"]
        self.assertEqual(gamg["reason"], 2)
        self.assertEqual(gamg["iterations"], 96)
        for key, expected in (("ksp_residual", 1e-17), ("true_residual", 5e-12),
                              ("setup_s", .25), ("solve_s", 1),
                              ("relative_solution_error", 1e-9)):
            self.assertAlmostEqual(gamg[key], expected, delta=abs(expected) * 1e-12)
        self.assertEqual(boomer["levels"], -1)
        self.assertAlmostEqual(boomer["operator_complexity"], -1, delta=1e-12)
        self.assertAlmostEqual(gamg["rss_after_solve_mib"], 300, delta=1e-12)

    def test_completed_suite_proves_six_silent_perturbation_checks(self):
        checks = [g["checks"]["perturbation"] for g in self.groups()]
        self.assertEqual([c["completion"] for c in checks], ["complete"] * 6)
        self.assertTrue(all(c["boundary_source"] for c in checks))
        # The symmetry timer ends BEFORE off-diagonal scanning and mutation.
        self.assertTrue(all(c["duration_s"] is None for c in checks))
        self.assertTrue(all(c["unavailable_reason"] for c in checks))

    def test_unconstrained_spectrum_is_separate_from_case_six(self):
        parsed = PROFILE.parse_test_log(complete_log())
        final = self.required(parsed, "unconstrained")
        self.assertEqual(final["completion"], "complete")
        self.assertTrue(final["rigid_mode_rejection_proven"])
        self.assertTrue(final["translation_witness_proven"])
        self.assertLess(final["spectrum"]["lambda_min"], 0)
        self.assertGreater(parsed["groups"][5]["spectrum"]["lambda_min"], 0)

    def test_green_requires_original_pass_zero_exit_complete_suite_within_budget(self):
        report = self.report()
        gate = self.required(report, "gate")
        self.assertIs(gate["passed"], True)
        self.assertEqual(gate["classification"], "passed")

    def test_six_summaries_and_zero_exit_without_final_counterexample_are_incomplete(self):
        gate = self.gate(run_envelope(complete_log(final=False, suite=False)))
        self.assertIs(gate["passed"], False)
        self.assertEqual(gate["classification"], "incomplete")

    def test_final_spectrum_without_suite_completion_does_not_prove_witnesses(self):
        parsed = PROFILE.parse_test_log(complete_log(suite=False))
        final = self.required(parsed, "unconstrained")
        self.assertNotEqual(final["completion"], "complete")
        self.assertFalse(final["translation_witness_proven"])
        self.assertFalse(self.gate(run_envelope(complete_log(suite=False)))["passed"])

    def test_green_rejects_nonzero_exit_skips_failed_ctest_and_over_budget(self):
        cases = (
            run_envelope(rc=8), run_envelope(outcome="***Failed", rc=8),
            run_envelope(outcome="***Skipped"), run_envelope(wall="600.01"),
        )
        for envelope in cases:
            with self.subTest(ctest=envelope["ctest_log"], rc=envelope["returncode"]):
                self.assertIs(self.required(self.gate(envelope), "passed"), False)

    def test_pass_summary_cannot_hide_missing_pc_record(self):
        lines = complete_log(reason=-3).splitlines(keepends=True)
        missing_pc = "".join(line for line in lines
                             if not (line.startswith("AMG AR=83 E_ratio=47000 ")
                                     and "pc=boomeramg " in line))
        gate = self.gate(run_envelope(missing_pc))
        self.assertIs(gate["passed"], False)
        self.assertEqual(gate["classification"], "incomplete")

    def test_other_test_pass_cannot_certify_original_sym_spd_gate(self):
        envelope = run_envelope()
        envelope["ctest_log"] = envelope["ctest_log"].replace(
            "solve_vem_thin_amg_sym_spd", "solve_product_vem_copper")
        self.assertIs(self.required(self.gate(envelope), "passed"), False)

    def test_verbose_ctest_prefixes_preserve_original_six_group_order(self):
        text = "".join("84: " + line + "\n" for line in complete_log().splitlines())
        groups = self.groups(text)
        self.assertEqual(len(groups), 6)
        self.assertEqual([group["case_index"] for group in groups], [0, 1, 2, 3, 4, 5])
        self.assertAlmostEqual(groups[0]["ar"], 3.3, delta=1e-12)

    def test_green_accepts_exact_600_second_boundary(self):
        self.assertIs(self.required(self.gate(run_envelope(wall="600.00")), "passed"), True)

    def test_negative_amg_reason_does_not_override_enclosing_ctest_pass(self):
        envelope = run_envelope(complete_log(reason=-3))
        gate = self.gate(envelope)
        self.assertIs(gate["passed"], True)
        self.assertEqual(gate["classification"], "passed")
        pc = self.groups(envelope["test_log"])[0]["pcs"][0]
        self.assertEqual(pc["reason"], -3)
        self.assertIsNone(pc["relative_solution_error"])
        self.assertTrue(pc["solution_error_unavailable_reason"])

    def test_truncated_fixture_symmetry_never_invents_later_durations_or_active_stage(self):
        text = group_text(3.3, 1).split("spectrum", 1)[0]
        parsed = PROFILE.parse_test_log(text)
        groups = self.required(parsed, "groups")
        self.assertEqual(len(groups), 1)
        for stage in ("spectrum_s", "lu_s"):
            self.assertIsNone(groups[0]["durations"][stage])
        self.assertNotEqual(groups[0]["checks"]["perturbation"]["completion"], "complete")
        report = self.report(run_envelope(text, outcome="***Timeout", rc=8, wall="600.16"))
        self.assertIsNone(self.required(report, "active_stage"))
        self.assertFalse(report["gate"]["passed"])

    def test_explicit_ctest_timeout_is_required_for_timeout_classification(self):
        result = PROFILE.parse_ctest(ctest_text("***Timeout", "600.16"))
        self.assertEqual(self.required(result, "classification"), "timeout")
        self.assertAlmostEqual(result["wall_s"], 600.16, delta=1e-9)

    def test_failed_with_explicit_load_guard_is_resource_interception(self):
        text = ctest_text("***Failed", "478.62") + "STOP resource gate: load exceeds 6\n"
        result = PROFILE.parse_ctest(text)
        self.assertEqual(self.required(result, "classification"), "resource_interception")
        self.assertEqual(result["outcome"], "failed")

    def test_unexplained_nonzero_exit_is_abnormal_exit_not_timeout(self):
        gate = self.gate(run_envelope("", outcome="***Failed", rc=139, wall="601"))
        self.assertEqual(self.required(gate, "classification"), "abnormal_exit")

    def test_wall_over_600_alone_is_not_timeout(self):
        parsed = PROFILE.parse_ctest(ctest_text("***Failed", "620"))
        self.assertEqual(self.required(parsed, "classification"), "abnormal_exit")

    def test_numerical_assertion_is_distinct_from_resource_interception(self):
        text = ctest_text("***Failed") + (
            "FAIL [rank 0] vem_thin_amg_sym_spd: "
            "STOP operator gate: constrained signed lambda_min must be positive\n"
        )
        parsed = PROFILE.parse_ctest(text)
        self.assertEqual(self.required(parsed, "classification"), "numerical_failure")

    def test_preflight_failure_and_no_quiet_window_have_distinct_classifications(self):
        for message, expected in (
            ("preflight failed: undefined symbol: ucp_example\n", "infrastructure_failure"),
            ("not-run: quiet window unavailable; load exceeds 6\n", "not_run"),
        ):
            with self.subTest(expected=expected):
                self.assertEqual(self.required(PROFILE.parse_ctest(message), "classification"), expected)

    def test_cumulative_summary_differences_are_intervals_not_fixture_times(self):
        groups = self.groups(group_text(3.3, 1, 10) + group_text(3.3, 47000, 25))
        self.assertEqual(len(groups), 2)
        for group, expected in zip(groups, (10, 15)):
            self.assertAlmostEqual(group["summary_interval_s"], expected, delta=1e-9)
            self.assertIsNone(group["fixture_duration_s"])

    def test_missing_summary_does_not_shift_next_summary_to_another_case(self):
        first = group_text(3.3, 1, 10).split("case_peak_rss_mib", 1)[0]
        groups = self.groups(first + group_text(3.3, 47000, 25))
        self.assertIsNone(groups[0]["summary_interval_s"])
        self.assertIsNone(groups[1]["summary_interval_s"])
        self.assertTrue(groups[1]["summary_interval_unavailable_reason"])

    def test_duplicate_and_reordered_cases_and_pcs_are_rejected(self):
        one = group_text(3.3, 1)
        gamg_line = next(line for line in one.splitlines() if "pc=gamg " in line)
        bad_logs = (
            one + one,
            group_text(3.3, 47000) + one,
            one.replace("AMG relative_solution_error=1e-9", gamg_line, 1),
            one.replace("pc=gamg", "pc=TEMP").replace("pc=boomeramg", "pc=gamg")
               .replace("pc=TEMP", "pc=boomeramg"),
        )
        for index, text in enumerate(bad_logs):
            with self.subTest(invalid_case=index):
                with self.assertRaises(ValueError):
                    PROFILE.parse_test_log(text)

    def test_nested_spans_sum_exclusive_time_once(self):
        events = [trace_event("enter", "parent", "product", 0),
                  trace_event("enter", "child", "pc_setup", 2, "parent"),
                  trace_event("return", "child", "pc_setup", 5, "parent"),
                  trace_event("return", "parent", "product", 8),
                  trace_event("enter", "outside", "cleanup", 8),
                  trace_event("return", "outside", "cleanup", 10)]
        report = self.report(run_envelope("", wall="10", trace=events))
        stages = self.required(report, "stages")
        by_id = {stage["span_id"]: stage for stage in stages}
        self.assertAlmostEqual(by_id["parent"]["duration_s"], 8, delta=1e-9)
        self.assertAlmostEqual(by_id["parent"]["exclusive_s"], 5, delta=1e-9)
        self.assertAlmostEqual(by_id["child"]["exclusive_s"], 3, delta=1e-9)
        self.assertAlmostEqual(by_id["outside"]["exclusive_s"], 2, delta=1e-9)
        self.assertAlmostEqual(sum(s["exclusive_s"] for s in stages), 10, delta=1e-9)
        self.assertAlmostEqual(report["exclusive_total_s"], 10, delta=1e-9)
        self.assertAlmostEqual(report["unattributed_s"], 0, delta=1e-9)

    def test_enter_without_return_preserves_active_stage_and_elapsed_lower_bound(self):
        events = [trace_event("enter", "setup", "pc_setup", 2),
                  trace_event("return", "setup", "pc_setup", 4),
                  trace_event("enter", "solve", "product_solve", 4)]
        report = self.report(run_envelope("", wall="10", trace=events))
        active = self.required(report, "active_stage")
        self.assertEqual(active["stage"], "product_solve")
        self.assertEqual(active["completion"], "entered_without_return")
        self.assertIsNone(active["duration_s"])
        self.assertAlmostEqual(active["elapsed_lower_bound_s"], 6, delta=1e-9)
        self.assertEqual(report["last_completed_stage"], "pc_setup")
        self.assertAlmostEqual(report["remaining_budget_s"], 590, delta=1e-9)
        for key in ("boundary_source", "unavailable_reason", "resource_samples", "uncertainty"):
            self.assertIn(key, active)

    def test_trace_gaps_are_unattributed_and_log_receipt_is_not_execution_time(self):
        events = [trace_event("enter", "solve", "product_solve", 2),
                  trace_event("return", "solve", "product_solve", 5)]
        envelope = run_envelope("", wall="10", trace=events)
        envelope["log_received_ns"] = 9_000_000_000
        report = self.report(envelope)
        self.assertAlmostEqual(self.required(report, "unattributed_s"), 7, delta=1e-9)
        self.assertAlmostEqual(report["exclusive_total_s"], 3, delta=1e-9)

    def test_trace_invocations_of_same_function_keep_distinct_measurement_keys(self):
        events = [trace_event("enter", "a", "KSPSolve", 0),
                  trace_event("return", "a", "KSPSolve", 1),
                  trace_event("enter", "b", "KSPSolve", 2, invocation=2),
                  trace_event("return", "b", "KSPSolve", 3, invocation=2)]
        stages = self.required(self.report(run_envelope(trace=events)), "stages")
        keys = [(s["run_id"], s["pid"], s["process_start"], s["case_index"],
                 s["pc"], s["stage"], s["invocation"]) for s in stages]
        self.assertEqual(len(keys), 2)
        self.assertEqual(len(set(keys)), 2)

    def test_cross_run_pid_and_process_start_mismatches_are_rejected(self):
        for changes in ({"run_id": "diagnostic"}, {"pid": 43}, {"process_start": 12346}):
            with self.subTest(changes=changes):
                with self.assertRaises(ValueError):
                    self.report(samples=[sample(**changes)])
                event = trace_event("enter", "x", "solve", 0, **changes)
                with self.assertRaises(ValueError):
                    self.report(run_envelope(trace=[event]))

    def test_duplicate_trace_measurement_identity_is_rejected(self):
        event = trace_event("enter", "x", "solve", 0)
        with self.assertRaises(ValueError):
            self.report(run_envelope(trace=[event, copy.deepcopy(event)]))

    def test_read_samples_preserves_flushed_records_and_actual_sampling_gaps(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "samples.jsonl"
            records = [sample(0), sample(100_000_000), sample(450_000_000)]
            path.write_text("".join(json.dumps(row) + "\n" for row in records), encoding="utf-8")
            parsed = PROFILE.read_samples(path)
        self.assertEqual(len(parsed), 3)
        self.assertEqual([row["monotonic_ns"] for row in parsed], [0, 100_000_000, 450_000_000])
        resources = self.required(self.report(samples=parsed), "resources")
        self.assertAlmostEqual(resources["max_sample_gap_s"], .35, delta=1e-9)

    def test_trailing_interrupted_jsonl_record_does_not_discard_flushed_samples(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "samples.jsonl"
            path.write_text(json.dumps(sample()) + '\n{"monotonic_ns":', encoding="utf-8")
            parsed = PROFILE.read_samples(path)
        self.assertEqual(len(parsed), 1)
        self.assertEqual(parsed[0]["pid"], 42)

    def test_resource_limits_are_inclusive_and_reject_immediate_excess(self):
        boundary = {"load1": 6, "mem_available_kib": 4194304, "vmhwm_kib": 4194304}
        for overrides, expected in (({}, True), ({"load1": 6.000001}, False),
                                    ({"mem_available_kib": 4194303}, False),
                                    ({"vmhwm_kib": 4194305}, False)):
            with self.subTest(overrides=overrides):
                resources = self.required(self.report(samples=[sample(**(boundary | overrides))]),
                                          "resources")
                self.assertIs(resources["within_limits"], expected)

    def test_resource_breach_is_retained_when_later_sample_recovers(self):
        samples = [sample(0, load1=6.01), sample(100_000_000, load1=1)]
        resources = self.required(self.report(samples=samples), "resources")
        self.assertIs(resources["within_limits"], False)

    def test_recorded_target_resource_breach_vetoes_original_ctest_pass(self):
        for overrides in ({"load1": 6.000001}, {"mem_available_kib": 4194303},
                          {"vmhwm_kib": 4194305}, {"rss_kib": 4194305}):
            with self.subTest(overrides=overrides):
                report = self.report(samples=[sample(**overrides), sample(100_000_000)])
                self.assertEqual(report["ctest"]["outcome"], "passed")
                self.assertEqual(report["returncode"], 0)
                self.assertTrue(report["gate"]["suite_complete"])
                self.assertFalse(report["gate"]["passed"])
                self.assertEqual(report["gate"]["classification"], "resource_interception")

    def test_host_observations_veto_pass_without_inventing_target_memory(self):
        for overrides, passed in (({}, True), ({"load1": 6.000001}, False),
                                  ({"mem_available_kib": 4194303}, False)):
            with self.subTest(overrides=overrides):
                envelope = run_envelope()
                envelope["host_samples"] = [
                    {"run_id": IDENTITY["run_id"], "monotonic_ns": 0, "load1": 6,
                     "mem_available_kib": 4194304, **overrides},
                    {"run_id": IDENTITY["run_id"], "monotonic_ns": 100_000_000,
                     "load1": 1, "mem_available_kib": 8388608}]
                report = self.report(envelope, samples=[])
                self.assertIs(report["gate"]["passed"], passed)
                self.assertIs(report["resources"]["within_limits"], passed)
                self.assertEqual(report["resources"]["host_sample_count"], 2)
                self.assertIsNone(report["resources"]["current_rss_mib"])
                self.assertIsNone(report["resources"]["lifetime_peak_rss_mib"])
                self.assertTrue(report["resources"]["unavailable_reason"])

    def test_healthy_target_samples_do_not_hide_host_breach(self):
        envelope = run_envelope()
        envelope["host_samples"] = [{"run_id": IDENTITY["run_id"], "monotonic_ns": 0,
                                    "load1": 6.01, "mem_available_kib": 8388608}]
        report = self.report(envelope)
        self.assertFalse(report["gate"]["passed"])
        self.assertEqual(report["resources"]["breach_timestamps_ns"], [0])

    def test_host_samples_reject_cross_run_and_nonincreasing_timestamps(self):
        host = {"run_id": IDENTITY["run_id"], "monotonic_ns": 0,
                "load1": 1, "mem_available_kib": 8388608}
        for rows in ([host | {"run_id": "other-run"}], [host, host],
                     [host | {"monotonic_ns": 1}, host]):
            with self.subTest(rows=rows), self.assertRaises(ValueError):
                self.report(run_envelope() | {"host_samples": rows})

    def test_validator_rejects_green_when_recorded_resources_failed(self):
        report = self.report()
        report["resources"]["within_limits"] = False
        self.assertFalse(PROFILE.validate_evidence(report))

    def test_missing_target_memory_is_unknown_and_vetoes_original_pass(self):
        for missing in (("rss_kib",), ("vmhwm_kib",), ("rss_kib", "vmhwm_kib")):
            for explicit_null in (False, True):
                with self.subTest(missing=missing, explicit_null=explicit_null):
                    row = sample()
                    for field in missing:
                        if explicit_null:
                            row[field] = None
                        else:
                            del row[field]
                    report = self.report(samples=[row])
                    self.assertFalse(report["gate"]["passed"])
                    self.assertEqual(report["gate"]["classification"], "incomplete")
                    self.assertIsNone(report["resources"]["within_limits"])
                    self.assertTrue(report["resources"]["unavailable_reason"])
                    self.assertEqual(report["ctest"]["outcome"], "passed")
                    self.assertEqual(report["returncode"], 0)
                    self.assertTrue(report["gate"]["suite_complete"])
                    if "rss_kib" in missing:
                        self.assertIsNone(report["resources"]["current_rss_mib"])
                        self.assertIsNone(report["resources"]["sampled_max_rss_mib"])
                    if "vmhwm_kib" in missing:
                        self.assertIsNone(report["resources"]["lifetime_peak_rss_mib"])
                    self.assertTrue(PROFILE.validate_evidence(report))
                    json.dumps(report, allow_nan=False)

    def test_later_target_and_healthy_host_do_not_hide_missing_memory(self):
        row = sample()
        del row["rss_kib"]
        envelope = run_envelope()
        envelope["host_samples"] = [{"run_id": IDENTITY["run_id"], "monotonic_ns": 0,
                                     "load1": 1, "mem_available_kib": 8388608}]
        report = self.report(envelope, samples=[row, sample(100_000_000)])
        self.assertFalse(report["gate"]["passed"])
        self.assertIsNone(report["resources"]["within_limits"])
        self.assertEqual(report["resources"]["incomplete_target_memory"],
                         [{"monotonic_ns": 0, "missing_fields": ["rss_kib"]}])

    def test_known_resource_breach_precedes_unknown_target_memory(self):
        row = sample()
        del row["vmhwm_kib"]
        for breached in (sample(100_000_000, load1=6.01),
                         row | {"monotonic_ns": 100_000_000, "rss_kib": 4194305}):
            with self.subTest(breached=breached):
                report = self.report(samples=[row, breached])
                self.assertFalse(report["gate"]["passed"])
                self.assertIs(report["resources"]["within_limits"], False)
                self.assertEqual(report["gate"]["classification"], "resource_interception")
                self.assertEqual(report["resources"]["breach_timestamps_ns"], [100_000_000])

    def test_validator_rejects_forged_green_with_unknown_target_memory(self):
        report = self.report()
        report["resources"]["within_limits"] = None
        self.assertFalse(PROFILE.validate_evidence(report))

    def test_offline_missing_target_memory_still_reads_host_breaches(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "run.json").write_text(json.dumps(run_envelope()), encoding="utf-8")
            row = sample()
            del row["rss_kib"]
            (root / "samples.jsonl").write_text(json.dumps(row) + "\n", encoding="utf-8")
            (root / "host.jsonl").write_text(
                '{"monotonic_ns":0,"load1":6.01,"mem_available_kib":8388608}\n',
                encoding="utf-8")
            output = root / "summary.json"
            result = subprocess.run([sys.executable, "-B", str(DIRECTORY / "profile_run.py"),
                                     "summarize", "--run", str(root), "--out", str(output)],
                                    capture_output=True, text=True, check=False)
            self.assertEqual(result.returncode, 0, result.stderr)
            report = json.loads(output.read_text(encoding="utf-8"))
        self.assertFalse(report["gate"]["passed"])
        self.assertEqual(report["gate"]["classification"], "resource_interception")
        self.assertEqual(report["resources"]["host_sample_count"], 1)
        self.assertTrue(report["resources"]["incomplete_target_memory"])

    def test_offline_summarize_checks_legacy_baseline_host_jsonl_after_recovery(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "run.json").write_text(json.dumps(run_envelope()), encoding="utf-8")
            # Earlier collectors wrote host records without run_id; the containing
            # run directory binds them. No target probes exist in this baseline.
            (root / "host.jsonl").write_text(
                '{"monotonic_ns":0,"load1":6.01,"mem_available_kib":8388608}\n'
                '{"monotonic_ns":100000000,"load1":1,"mem_available_kib":8388608}\n',
                encoding="utf-8")
            output = root / "summary.json"
            result = subprocess.run([sys.executable, "-B", str(DIRECTORY / "profile_run.py"),
                                     "summarize", "--run", str(root), "--out", str(output)],
                                    capture_output=True, text=True, check=False)
            self.assertEqual(result.returncode, 0, result.stderr)
            report = json.loads(output.read_text(encoding="utf-8"))
        self.assertEqual(report["ctest"]["outcome"], "passed")
        self.assertEqual(report["returncode"], 0)
        self.assertFalse(report["gate"]["passed"])
        self.assertEqual(report["gate"]["classification"], "resource_interception")
        self.assertEqual(report["resources"]["host_sample_count"], 2)

    def test_current_rss_lifetime_peak_and_sampled_lower_bound_are_distinct(self):
        samples = [sample(0, rss_kib=204800, vmhwm_kib=614400),
                   sample(100_000_000, rss_kib=102400, vmhwm_kib=614400)]
        resources = self.required(self.report(samples=samples), "resources")
        self.assertAlmostEqual(resources["current_rss_mib"], 100, delta=1e-9)
        self.assertAlmostEqual(resources["lifetime_peak_rss_mib"], 600, delta=1e-9)
        self.assertAlmostEqual(resources["sampled_max_rss_mib"], 200, delta=1e-9)
        self.assertIs(resources["sampled_max_is_lower_bound"], True)

    def test_no_samples_produce_null_with_reason_and_separate_evidence_verdict(self):
        report = self.report(samples=[])
        resources = self.required(report, "resources")
        self.assertIsNone(resources["current_rss_mib"])
        self.assertTrue(resources["unavailable_reason"])
        self.assertIs(report["evidence_complete"], False)
        self.assertIs(report["gate"]["passed"], True)
        json.dumps(report, allow_nan=False)

    def test_sanitation_removes_private_locations_and_hostname_but_keeps_hash(self):
        envelope = run_envelope()
        private = str(Path(tempfile.gettempdir()) / "synthetic-private-user" / "run.log")
        envelope["provenance"]["hostname"] = "synthetic-private-host"
        envelope["provenance"]["artifacts"][0]["path"] = private
        report = self.report(envelope)
        provenance = self.required(report, "provenance")
        encoded = json.dumps(report, allow_nan=False)
        self.assertNotIn("synthetic-private-host", encoded)
        self.assertNotIn(private, encoded)
        digest = provenance["artifacts"][0]["sha256"]
        self.assertRegex(digest, r"^[0-9a-f]{64}$")
        self.assertEqual(digest, "b3cc0475bb78a5026098858e9889acf666d31062d513d303314eca31d36e72f2")

    def test_evidence_validator_accepts_well_formed_attribution_and_rejects_nan_bad_hash(self):
        report = self.report()
        self.assertIs(PROFILE.validate_evidence(report), True)
        for changes in ({"schema_version": None}, {"exclusive_total_s": float("nan")}):
            invalid = copy.deepcopy(report)
            invalid.update(changes)
            with self.subTest(changes=changes):
                self.assertIs(PROFILE.validate_evidence(invalid), False)
        invalid = copy.deepcopy(report)
        invalid["provenance"]["artifacts"][0]["sha256"] = "not-a-sha256"
        self.assertIs(PROFILE.validate_evidence(invalid), False)

    def test_historical_resource_run_boomer_sum_and_contribution(self):
        # Only the six published solve_s scalars are replayed, not a private raw log.
        durations = (11.171699615, 18.185714591, 65.060396316,
                     75.762538802, 88.844196889, 116.467726068)
        text = "".join(group_text(ar, ratio, (i + 1) * 70, boomer_s=durations[i])
                       for i, (ar, ratio) in enumerate(CASES))
        # The real resource stop precedes the sixth summary, after both PC lines.
        text = text.rsplit("case_peak_rss_mib", 1)[0]
        text += "FAIL [rank 0] vem_thin_amg_sym_spd: STOP resource gate: load exceeds 6\n"
        groups = self.groups(text)
        solve_sum = sum(g["pcs"][1]["solve_s"] for g in groups)
        self.assertAlmostEqual(solve_sum, 375.492272281, delta=1e-9)
        self.assertAlmostEqual(100 * solve_sum / 478.62, 78.4531, delta=.00005)
        gate = self.gate(run_envelope(text, outcome="***Failed", rc=8, wall="478.62"))
        self.assertEqual(gate["classification"], "resource_interception")

    def test_historical_timeout_last_symmetry_does_not_identify_interrupted_stage(self):
        totals = (25, 60, 180, 340, 500.711522485)
        text = "".join(group_text(ar, ratio, totals[i])
                       for i, (ar, ratio) in enumerate(CASES[:5]))
        text += group_text(83, 47000).split("spectrum", 1)[0]
        report = self.report(run_envelope(text, outcome="***Timeout", rc=8, wall="600.16"))
        self.assertEqual(self.required(report, "gate")["classification"], "timeout")
        self.assertIsNone(report["active_stage"])
        self.assertAlmostEqual(report["groups"][4]["total_seconds"], 500.711522485, delta=1e-9)
        self.assertIsNone(report["groups"][5]["durations"]["lu_s"])

    def test_collector_combined_ctest_log_is_not_counted_twice(self):
        envelope = run_envelope()
        combined = envelope["test_log"] + envelope["ctest_log"]
        envelope["test_log"] = combined
        envelope["ctest_log"] = combined
        report = self.report(envelope)
        self.assertTrue(report["gate"]["passed"])
        duplicate = combined + ctest_text()
        with self.assertRaises(ValueError):
            PROFILE.parse_ctest(duplicate)

    def test_nonfinite_failure_diagnostics_remain_strict_json_with_reason(self):
        text = group_text(3.3, 1).replace("kappa_inf=1e9", "kappa_inf=inf")
        report = self.report(run_envelope(text, outcome="***Failed", rc=8))
        lu = report["groups"][0]["lu"]
        self.assertIsNone(lu["kappa_inf"])
        self.assertTrue(lu["kappa_inf_unavailable_reason"])
        json.dumps(report, allow_nan=False)

    def test_interrupted_stdout_only_has_candidate_interval_not_proven_active(self):
        text = group_text(3.3, 1).split("spectrum", 1)[0]
        report = self.report(run_envelope(text, outcome="***Timeout", rc=8, wall="600"))
        interruption = self.required(report, "interruption")
        self.assertIsNone(interruption["active_stage"])
        self.assertTrue(interruption["candidate_interval"])
        self.assertTrue(interruption["unobserved_work"])

    def test_unobservable_subphases_have_null_duration_and_completion_proof(self):
        report = self.report()
        missing = self.required(report, "unavailable_measurements")
        scan = next(s for s in missing if s["stage"] == "perturbation_scan" and s["case_index"] == 0)
        self.assertEqual(scan["completion"], "complete")
        self.assertIsNone(scan["duration_s"])
        self.assertTrue(scan["unavailable_reason"])
        self.assertTrue(scan["boundary_source"])
        lu = next(s for s in missing if s["stage"] == "lu_factorization" and s["case_index"] == 0)
        self.assertIsNone(lu["exclusive_s"])

    def test_zombie_proc_sample_is_process_gone_not_infrastructure_failure(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            target = root / "42"
            target.mkdir()
            (target / "stat").write_text("42 (worker) Z " + "0 " * 18 + "12345 0\n")
            (target / "status").write_text("State:\tZ (zombie)\nThreads:\t1\n")
            with self.assertRaises(ProcessLookupError):
                PROFILE.proc_sample(42, IDENTITY["run_id"], root)

    def test_ctest_not_run_and_exception_preserve_original_wall_and_outcome(self):
        not_run = PROFILE.parse_ctest(ctest_text("***Not Run", "0.00"))
        self.assertEqual(not_run["classification"], "not_run")
        self.assertTrue(not_run["original_test_found"])
        crashed = PROFILE.parse_ctest(ctest_text("***Exception: SegFault", "3.25"))
        self.assertEqual(crashed["classification"], "abnormal_exit")
        self.assertAlmostEqual(crashed["wall_s"], 3.25, delta=1e-9)

    def test_last_completed_log_stage_respects_second_branch_execution_order(self):
        report = self.report(run_envelope(group_text(3.3, 1), wall="60"))
        self.assertEqual(report["last_completed_stage"], "product_solve")

    def test_trace_requires_real_parent_for_nested_wall_accounting(self):
        events = [trace_event("enter", "a", "product", 0),
                  trace_event("enter", "b", "setup", 2),
                  trace_event("return", "b", "setup", 5),
                  trace_event("return", "a", "product", 8)]
        with self.assertRaises(ValueError):
            self.report(run_envelope("", wall="20", trace=events))

    def test_trace_open_stage_does_not_make_last_completed_log_timer_proven(self):
        report = self.report(run_envelope(group_text(3.3, 1).split("spectrum", 1)[0],
                                         outcome="***Timeout", rc=8, wall="600"))
        self.assertIsNone(report["active_stage"])
        self.assertEqual(report["last_completed_stage"], "symmetry_norm")

    def test_validator_rejects_forged_green_and_reordered_group(self):
        report = self.report()
        invalid = copy.deepcopy(report)
        invalid["returncode"] = 8
        self.assertFalse(PROFILE.validate_evidence(invalid))
        invalid = copy.deepcopy(report)
        invalid["groups"][0], invalid["groups"][1] = invalid["groups"][1], invalid["groups"][0]
        self.assertFalse(PROFILE.validate_evidence(invalid))

    def test_sanitization_is_idempotent(self):
        value = {"path": str(Path(tempfile.gettempdir()) / "private-run" / "run.log")}
        self.assertEqual(PROFILE.sanitize(PROFILE.sanitize(value)), PROFILE.sanitize(value))

    def test_registration_rejects_timeout_argument_label_and_thread_drift(self):
        registration = {"tests": [{"name": "solve_vem_thin_amg_sym_spd",
            "command": ["build/chipcae_test_vem_thin_amg", "sym_spd"],
            "properties": [{"name": "TIMEOUT", "value": 600},
                {"name": "LABELS", "value": ["solve", "numerical", "module", "owner:M3"]},
                {"name": "ENVIRONMENT", "value": ["OPENBLAS_NUM_THREADS=1", "OMP_NUM_THREADS=1"]}]}]}
        self.assertEqual(PROFILE.validate_registration(registration)[-1], "sym_spd")
        for name, value in (("TIMEOUT", 601), ("LABELS", ["solve"]),
                            ("ENVIRONMENT", ["OMP_NUM_THREADS=2"])):
            changed = copy.deepcopy(registration)
            next(p for p in changed["tests"][0]["properties"] if p["name"] == name)["value"] = value
            with self.subTest(name=name), self.assertRaises(ValueError):
                PROFILE.validate_registration(changed)
        changed = copy.deepcopy(registration)
        changed["tests"][0]["command"][-1] = "diag"
        with self.assertRaises(ValueError):
            PROFILE.validate_registration(changed)
        changed["tests"] *= 2
        with self.assertRaises(ValueError):
            PROFILE.validate_registration(changed)

    def test_proc_sample_preserves_identity_current_peak_and_tasks(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            target = root / "42"
            target.mkdir()
            # stat fields 3..22; comm deliberately contains spaces and parentheses.
            (target / "stat").write_text("42 (synthetic (worker)) S " + "0 " * 18 + "12345 0\n")
            (target / "status").write_text("VmRSS:\t204800 kB\nVmHWM:\t614400 kB\nThreads:\t2\n")
            (root / "loadavg").write_text("6.00 2.0 1.0 1/42 42\n")
            (root / "meminfo").write_text("MemAvailable: 4194304 kB\n")
            row = PROFILE.proc_sample(42, IDENTITY["run_id"], root)
        self.assertEqual(row["process_start"], 12345)
        self.assertEqual(row["rss_kib"], 204800)
        self.assertEqual(row["vmhwm_kib"], 614400)
        self.assertEqual(row["tasks"], 2)
        self.assertIs(PROFILE.resource_report([row])["within_limits"], True)

    def test_offline_summarize_retains_nonzero_run_outcome(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            envelope = run_envelope("STOP resource gate: load exceeds 6\n",
                                    outcome="***Failed", rc=8, wall="478.62")
            (root / "run.json").write_text(json.dumps(envelope), encoding="utf-8")
            (root / "samples.jsonl").write_text(json.dumps(sample()) + "\n", encoding="utf-8")
            output = root / "summary.json"
            result = subprocess.run([sys.executable, "-B", str(DIRECTORY / "profile_run.py"),
                                     "summarize", "--run", str(root), "--out", str(output)],
                                    capture_output=True, text=True, check=False)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue(output.is_file(), "offline summarize must write evidence after a failed run")
            report = json.loads(output.read_text(encoding="utf-8"))
        self.assertEqual(report["returncode"], 8)
        self.assertEqual(report["gate"]["classification"], "resource_interception")
        self.assertFalse(report["gate"]["passed"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
