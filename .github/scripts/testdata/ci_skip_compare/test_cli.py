"""Acceptance tests for the public extract/compare CLI; no product imports."""

from __future__ import annotations

import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import xml.etree.ElementTree as ET


HERE = Path(__file__).resolve().parent
SCRIPT = HERE.parents[1] / "ci_skip_compare.py"
FVM = (
    "fvm_fvm_case_e2e",
    "solve_fvm_thermal",
    "solve_fvm_thermal_cut",
    "solve_fvm_thermal_np2",
    "solve_fvm_elastic",
    "solve_fvm_bimetal",
    "solve_fvm_elastic_np2",
)
DISABLED = (
    "solve_parts_solve_ring_rotated_c",
    "solve_parts_pending_covered",
    "solve_parts_pending_missing",
    "solve_parts_pending_missing_reverse",
    "solve_parts_region_cut_receiver",
)


def case(name, state="passed", *, classname="synthetic.class"):
    node = ET.Element("testcase", name=name, classname=classname, time="0.01")
    if state == "disabled":
        node.set("status", "disabled")
        ET.SubElement(node, "system-out").text = "Disabled"
    elif state in ("skipped", "failure", "error"):
        node.set("status", "notrun" if state == "skipped" else "run")
        ET.SubElement(node, state, message=f"synthetic {state}: {name}")
    return node


def write_xml(path, cases, *, nested=False):
    root = ET.Element("testsuites" if nested else "testsuite")
    suite = ET.SubElement(root, "testsuite") if nested else root
    suite.extend(cases)
    ET.ElementTree(root).write(path, encoding="utf-8", xml_declaration=True)


def names(value):
    """Read name lists/records/maps without fixing the report's record layout."""
    if isinstance(value, str):
        return {value}
    if isinstance(value, list):
        return set().union(*(names(item) for item in value)) if value else set()
    if isinstance(value, dict):
        if "name" in value:
            return {value["name"]}
        if "names" in value:
            return names(value["names"])
        return set(value)
    raise AssertionError(f"Expected names or name records, got {value!r}")


def section_names(document, *labels):
    """Locate semantic sections; permit nesting and long or S/R/U labels."""
    found = []

    def visit(value):
        if isinstance(value, dict):
            for key, child in value.items():
                if key in labels:
                    found.append(names(child))
                else:
                    visit(child)
        elif isinstance(value, list):
            for child in value:
                visit(child)

    visit(document)
    if not found:
        raise AssertionError(f"Report lacks semantic section {labels!r}: {document!r}")
    return set().union(*found)


class CliAcceptance(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="ci-skip-acceptance-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        shutil.copytree(HERE / "seven_covered", self.root, dirs_exist_ok=True)
        self.default = self.root / "default"
        self.gate = self.root / "gate"
        self.acceptance = self.gate / "junit-fvm-acceptance.xml"
        self.coverage = self.root / "coverage-names.txt"
        self.result = self.root / "result.json"
        self.summary = self.root / "summary.md"

    def cli(self, *args, expected=0):
        # Missing Python entrypoints otherwise return 2, falsely satisfying all
        # the malformed-input tests. Fail an assertion before invoking Python.
        self.assertTrue(SCRIPT.is_file(), f"Missing feature: public CLI {SCRIPT.name}")
        env = dict(os.environ, GITHUB_STEP_SUMMARY=str(self.root / "env-summary.md"))
        # Seven-only fixtures exercise the metadata-free CLI independently of
        # the host CI run. Expanded-artifact tests supply their own identity.
        for key in ("GITHUB_SHA", "GITHUB_RUN_ID", "GITHUB_RUN_ATTEMPT"):
            env.pop(key, None)
        proc = subprocess.run(
            [sys.executable, str(SCRIPT), *map(str, args)],
            cwd=self.root,
            env=env,
            capture_output=True,
            text=True,
            timeout=20,
        )
        self.assertEqual(proc.returncode, expected, f"{args}\n{proc.stdout}\n{proc.stderr}")
        return proc

    def compare(self, expected=0, *extra):
        return self.cli(
            "compare", "--default-junit", self.default,
            "--gate-junit", self.gate, "--coverage-names", self.coverage,
            "--json-out", self.result, "--summary-out", self.summary,
            *extra, expected=expected,
        )

    def extract(self, kind="skips", *, paths=None, out=None, verify=False, expected=0):
        paths = paths if paths is not None else [self.default]
        out = out or self.root / ("skips.json" if kind == "skips" else "passed.txt")
        self.cli(
            "extract", *(["--verify-only"] if verify else []),
            "--junit", *paths, "--out", out, "--set", kind, expected=expected,
        )
        return out

    def report(self):
        self.assertTrue(self.result.is_file(), "compare must write machine diagnostics")
        return json.loads(self.result.read_text(encoding="utf-8"))

    def assert_diagnostic(self, name):
        self.assertIn(name, json.dumps(self.report(), ensure_ascii=False))
        self.assertIn(name, self.summary.read_text(encoding="utf-8"))

    def test_seven_cross_job_skips_are_covered_without_conflict(self):
        self.compare()
        report = self.report()
        self.assertEqual(section_names(report, "covered"), set(FVM))
        self.assertEqual(section_names(report, "uncovered"), set())
        self.assertEqual(section_names(report, "inconsistent", "inconsistencies"), set())
        self.assertEqual(section_names(report, "S", "skipped"), set(FVM))
        self.assertEqual(section_names(report, "R", "passed"), set(FVM))
        self.assertEqual(section_names(report, "U", "disabled"), set())
        serialized = json.dumps(report)
        for value in (*FVM, "junit.xml", "junit-fvm-acceptance.xml", "SKIP_RETURN_CODE=77"):
            self.assertIn(value, serialized)
        for name in FVM:
            self.assertIn(name, self.summary.read_text(encoding="utf-8"))

    def test_seven_only_fixtures_do_not_inherit_host_run_identity(self):
        with patch.dict(os.environ, GITHUB_SHA="a" * 40, GITHUB_RUN_ID="123",
                        GITHUB_RUN_ATTEMPT="1"):
            self.compare()
        self.assertEqual(section_names(self.report(), "covered"), set(FVM))

    def test_no_gate_execution_is_input_error(self):
        self.acceptance.unlink()
        self.compare(2)

    def test_missing_gate_directory_is_input_error(self):
        shutil.rmtree(self.gate)
        self.compare(2)

    def test_missing_acceptance_file_is_not_replaced_by_other_gate_junit(self):
        self.acceptance.rename(self.gate / "junit-extra.xml")
        self.compare(2)

    def test_seven_are_required_even_when_default_never_skipped_them(self):
        write_xml(self.default / "junit.xml", [case("default_only")])
        self.compare()
        self.assertEqual(section_names(self.report(), "covered"), set(FVM))

    def test_acceptance_requires_exact_count_and_case_sensitive_names(self):
        variants = {
            "missing": FVM[:-1],
            "extra": (*FVM, "solve_fvm_elastic_np20"),
            "duplicate": (*FVM, FVM[0]),
            "wrong_case": (*FVM[:-1], FVM[-1].upper()),
        }
        for variant, selected in variants.items():
            with self.subTest(variant=variant):
                write_xml(self.acceptance, [case(name) for name in selected])
                self.compare(1)
                self.assert_diagnostic(FVM[-1] if variant in ("missing", "wrong_case") else selected[-1])

    def test_each_acceptance_name_rejects_each_nonpassing_state(self):
        for name in FVM:
            for state in ("skipped", "disabled", "failure", "error"):
                with self.subTest(name=name, state=state):
                    write_xml(self.acceptance, [case(n, state if n == name else "passed") for n in FVM])
                    self.compare(1)
                    self.assert_diagnostic(name)

    def test_acceptance_rejects_failure_elements_outside_testcase(self):
        for tag in ("skipped", "failure", "error"):
            with self.subTest(tag=tag):
                root = ET.Element("testsuites")
                root.append(ET.Element(tag, message="synthetic suite-level problem"))
                suite = ET.SubElement(root, "testsuite")
                suite.extend(case(n) for n in FVM)
                ET.ElementTree(root).write(self.acceptance)
                self.compare(1)

    def test_pass_in_another_gate_file_cannot_rescue_acceptance_skip(self):
        write_xml(self.acceptance, [case(n, "skipped" if n == FVM[0] else "passed") for n in FVM])
        write_xml(self.gate / "junit-extra.xml", [case(FVM[0])])
        self.compare(1)
        self.assert_diagnostic(FVM[0])

    def test_same_job_skip_or_disabled_plus_pass_is_inconsistent(self):
        for directory in (self.default, self.gate):
            for state in ("skipped", "disabled"):
                with self.subTest(job=directory.name, state=state):
                    write_xml(directory / "junit-conflict.xml", [case(FVM[0], state), case(FVM[0])])
                    self.compare(1)
                    self.assertIn(FVM[0], section_names(self.report(), "inconsistent", "inconsistencies"))
                    (directory / "junit-conflict.xml").unlink()

    def test_same_state_duplicates_across_files_are_merged(self):
        write_xml(self.default / "junit-rest.xml", [case(FVM[0], "skipped", classname="other")])
        write_xml(self.default / "junit-disabled.xml", [case(DISABLED[0], "disabled"), case(DISABLED[0], "disabled")])
        write_xml(self.gate / "junit-extra.xml", [case(FVM[0], classname="other")])
        self.compare()
        self.assertEqual(section_names(self.report(), "inconsistent", "inconsistencies"), set())

    def test_disabled_fixed_name_without_execution_fails(self):
        write_xml(self.default / "junit.xml", [case(n, "disabled") for n in FVM])
        write_xml(self.acceptance, [case(n, "disabled" if n == FVM[0] else "passed") for n in FVM])
        self.compare(1)
        self.assert_diagnostic(FVM[0])

    def test_uncovered_disabled_and_other_skips_do_not_become_passed(self):
        extras = (*DISABLED, "material_cu_mix_cuda", "jobmgr_synthetic")
        write_xml(self.default / "junit-rest.xml", [
            *(case(n, "disabled") for n in DISABLED),
            case("material_cu_mix_cuda", "skipped"), case("jobmgr_synthetic", "skipped"),
        ])
        self.compare()
        report = self.report()
        self.assertEqual(section_names(report, "uncovered"), set(extras))
        self.assertEqual(section_names(report, "U", "disabled"), set(DISABLED))
        self.assertTrue(set(extras).isdisjoint(section_names(report, "R", "passed")))
        for name in extras:
            self.assert_diagnostic(name)

    def test_dynamic_coverage_includes_extra_gate_passes(self):
        write_xml(self.default / "junit-rest.xml", [case("extra_skip", "skipped"), case("extra_disabled", "disabled")])
        write_xml(self.gate / "junit-extra.xml", [case("extra_skip"), case("extra_disabled"), case("gate_only")])
        self.coverage.write_text("\n".join((*FVM, "extra_skip", "extra_disabled", "gate_only")) + "\n")
        self.compare()
        self.assertEqual(section_names(self.report(), "covered"), {*FVM, "extra_skip", "extra_disabled"})
        self.assertEqual(section_names(self.report(), "uncovered"), set())

    def test_skipped_element_takes_precedence_over_disabled_attribute(self):
        node = case("skip_precedence", "skipped")
        node.set("status", "disabled")
        write_xml(self.default / "junit-rest.xml", [node])
        self.compare()
        report = self.report()
        self.assertIn("skip_precedence", section_names(report, "S", "skipped"))
        self.assertNotIn("skip_precedence", section_names(report, "U", "disabled"))
        self.assertEqual(section_names(report, "uncovered"), {"skip_precedence"})

    def test_default_failure_or_error_also_fails_compare(self):
        for state in ("failure", "error"):
            with self.subTest(state=state):
                write_xml(self.default / "junit-rest.xml", [case("default_failure", state)])
                self.compare(1)
                self.assertIn("default_failure", section_names(self.report(), "failures", "failed"))
                self.assert_diagnostic("default_failure")

    def test_gate_failure_outside_seven_also_fails_compare(self):
        write_xml(self.gate / "junit-extra.xml", [case("gate_failure", "failure")])
        self.compare(1)
        self.assertIn("gate_failure", section_names(self.report(), "failures", "failed"))

    def test_coverage_copy_must_equal_all_gate_passes(self):
        for selected in (FVM[:-1], (*FVM, "never_executed")):
            with self.subTest(selected=selected):
                self.coverage.write_text("\n".join(selected) + "\n")
                self.compare(1)
                self.assert_diagnostic(FVM[-1] if len(selected) == 6 else "never_executed")

    def test_supplied_default_skip_copy_is_checked_against_xml(self):
        copy = self.extract()
        self.compare(0, "--skips-default", copy)
        copy.write_text("[]\n")
        self.compare(2, "--skips-default", copy)

    def test_supplied_default_copy_missing_or_malformed_is_input_error(self):
        copy = self.root / "missing-skips.json"
        self.compare(2, "--skips-default", copy)
        copy.write_text("{broken-json")
        self.compare(2, "--skips-default", copy)

    def test_compare_malformed_xml_and_empty_collections_are_input_errors(self):
        for directory in (self.default, self.gate):
            path = directory / "junit-bad.xml"
            path.write_text("<testsuite><testcase")
            with self.subTest(job=directory.name, kind="malformed"):
                self.compare(2)
            path.unlink()
        (self.default / "junit.xml").write_text("<testsuite/>\n")
        self.compare(2)

    def test_compare_requires_coverage_file(self):
        self.coverage.unlink()
        self.compare(2)

    def test_compare_requires_job_directories(self):
        for option, path in (("--default-junit", self.default / "junit.xml"),
                             ("--gate-junit", self.acceptance)):
            with self.subTest(option=option):
                self.compare(2, option, path)

    def test_extract_default_set_is_skips_and_sorted(self):
        out = self.root / "default-skips.json"
        self.cli("extract", "--junit", self.default, "--out", out)
        data = json.loads(out.read_text())
        self.assertEqual(names(data), set(FVM))
        # The public collection must be in stable name order, whether emitted as
        # strings, records, a names wrapper, or a name-keyed map.
        entries = data.get("names", data) if isinstance(data, dict) else data
        order = list(entries) if isinstance(entries, dict) else [x if isinstance(x, str) else x["name"] for x in entries]
        self.assertEqual(order, sorted(FVM))

    def test_extract_passed_is_sorted_unique_name_not_classname(self):
        write_xml(self.gate / "junit-extra.xml", [case(FVM[0], classname="different.class")])
        out = self.extract("passed", paths=[self.gate])
        self.assertEqual(out.read_text().splitlines(), sorted(FVM))

    def test_extract_multiple_explicit_files_and_all_directory_junits(self):
        write_xml(self.default / "junit-rest.xml", [case("another_disabled", "disabled")], nested=True)
        (self.default / "ignored.xml").write_text("broken non-junit XML")
        for paths in ([self.default], [self.default / "junit.xml", self.default / "junit-rest.xml"]):
            with self.subTest(paths=paths):
                out = self.extract(paths=paths)
                self.assertEqual(names(json.loads(out.read_text())), {*FVM, "another_disabled"})

    def test_extract_status_rules_use_attributes_and_elements_not_console_text(self):
        passed = case("console_says_disabled")
        ET.SubElement(passed, "system-out").text = "Disabled"
        uppercase = case("uppercase_status")
        uppercase.set("status", "Disabled")
        notrun = case("notrun_without_skipped")
        notrun.set("status", "notrun")
        both = case("skip_has_precedence", "skipped")
        both.set("status", "disabled")
        write_xml(self.default / "junit.xml", [
            passed, uppercase, notrun, both, case("real_disabled", "disabled"),
            case("failed", "failure"), case("errored", "error"),
        ])
        skips = self.extract()
        self.assertEqual(names(json.loads(skips.read_text())), {"skip_has_precedence", "real_disabled"})
        out = self.extract("passed")
        self.assertEqual(out.read_text().splitlines(), ["console_says_disabled", "notrun_without_skipped", "uppercase_status"])

    def test_extract_inconsistent_or_failed_name_is_not_effectively_passed(self):
        for state in ("skipped", "disabled", "failure", "error"):
            with self.subTest(state=state):
                write_xml(self.default / "junit.xml", [case("conflict", state), case("conflict"), case("clean")])
                out = self.extract("passed")
                self.assertEqual(out.read_text().splitlines(), ["clean"])

    def test_extract_verify_only_roundtrip_then_tamper_without_rewriting(self):
        for kind in ("skips", "passed"):
            with self.subTest(kind=kind):
                source = self.default if kind == "skips" else self.gate
                out = self.extract(kind, paths=[source])
                before = out.read_bytes()
                self.extract(kind, paths=[source], out=out, verify=True)
                self.assertEqual(out.read_bytes(), before)
                tampered = b'[]\n' if kind == "skips" else b'never_executed\n'
                out.write_bytes(tampered)
                self.extract(kind, paths=[source], out=out, verify=True, expected=2)
                self.assertEqual(out.read_bytes(), tampered, "verify-only must never repair its input")

    def test_extract_verify_only_missing_or_malformed_copy_is_input_error(self):
        for kind in ("skips", "passed"):
            with self.subTest(kind=kind):
                out = self.root / "missing-copy"
                out.unlink(missing_ok=True)
                self.extract(kind, out=out, verify=True, expected=2)
                self.assertFalse(out.exists())
                out.write_text("{broken-json" if kind == "skips" else "unknown-name\n")
                before = out.read_bytes()
                self.extract(kind, out=out, verify=True, expected=2)
                self.assertEqual(out.read_bytes(), before)

    def test_extract_missing_file_among_valid_inputs_is_not_ignored(self):
        self.extract(paths=[self.default / "junit.xml", self.root / "missing.xml"], expected=2)

    def test_extract_missing_empty_or_malformed_input_is_input_error(self):
        empty = self.root / "empty"
        empty.mkdir()
        malformed = self.root / "malformed.xml"
        malformed.write_text("<testsuite>")
        no_cases = self.root / "no-cases.xml"
        no_cases.write_text("<testsuite/>\n")
        for path in (self.root / "missing.xml", empty, malformed, no_cases):
            with self.subTest(path=path.name):
                self.extract(paths=[path], expected=2)

    def test_extract_io_failure_is_input_error(self):
        self.extract(out=self.root, expected=2)

    def test_summary_defaults_to_github_step_summary(self):
        self.cli("compare", "--default-junit", self.default, "--gate-junit", self.gate,
                 "--coverage-names", self.coverage, "--json-out", self.result)
        summary = (self.root / "env-summary.md").read_text()
        for name in FVM:
            self.assertIn(name, summary)

    def test_summary_fences_markdown_and_html_messages(self):
        message = '<details>synthetic & diagnostic</details>\n```\n\n# injected heading\n~~~'
        for state in ("skipped", "failure", "error"):
            with self.subTest(state=state):
                node = case(FVM[0], state)
                node.find(state).set("message", message)
                write_xml(self.default / "junit.xml", [node])
                self.summary.unlink(missing_ok=True)
                self.compare(0 if state == "skipped" else 1)
                rendered = self.summary.read_text(encoding="utf-8")
                fenced = re.search(r"(?ms)^(`{4,})text\n(.*?)\n\1$", rendered)
                self.assertIsNotNone(fenced, "JUnit messages must stay inside a code block")
                self.assertEqual(fenced.group(2), message)
                self.assertIn(json.dumps(message), self.result.read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
