"""Red acceptance for persistent C, full B, and independent mandatory jobs.

All comparisons use the production CLI and synthetic JUnit, never parser helpers.
The expanded primary artifact carries required-names.txt independently of its
exported R copy. Additional jobs supply both files via --required-job. Each job's
metadata.json has job_id, sha, run_id and run_attempt; the expected run comes from
the standard GITHUB_SHA/GITHUB_RUN_ID/GITHUB_RUN_ATTEMPT environment. Original
seven-only fixtures continue exercising the pre-existing CLI arguments.
"""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

from acceptance_data import BASELINE, CATEGORY_1, CATEGORY_2, CATEGORY_3, GROUPS
from test_cli import DISABLED, FVM, HERE, SCRIPT, case, section_names, write_xml


MODES = ("conditional-c", "full-b")
IDENTITY = {"sha": "a" * 40, "run_id": "45952932496", "run_attempt": "2"}


class CleanupCliAcceptance(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="ci-cleanup-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        shutil.copytree(HERE / "seven_covered", self.root, dirs_exist_ok=True)
        self.default = self.root / "default"
        self.gate = self.root / "gate"
        self.coverage = self.root / "coverage-names.txt"
        self.result = self.root / "result.json"
        self.summary = self.root / "summary.md"
        self.extra = []
        self.write_names(self.gate / "required-names.txt", {*FVM, *CATEGORY_1})
        self.write_names(self.coverage, {*FVM, *CATEGORY_1})
        write_xml(self.gate / "junit-skip-cleanup.xml",
                  [case(n) for n in sorted(CATEGORY_1 - set(FVM))])
        write_xml(self.default / "junit.xml", [case(n, "skipped") for n in sorted(BASELINE)])
        write_xml(self.default / "junit-rest.xml", [case(n, "disabled") for n in DISABLED])
        self.metadata(self.default, "build-test")
        self.metadata(self.gate, "petsc-fvm-gate")

    @staticmethod
    def write_names(path, values):
        path.write_text("".join(n + "\n" for n in sorted(values)), encoding="utf-8")

    @staticmethod
    def metadata(directory, job, **changes):
        value = dict(IDENTITY, job_id=job)
        value.update(changes)
        (directory / "metadata.json").write_text(json.dumps(value), encoding="utf-8")

    def add_job(self, job, required, *, cases=None):
        directory = self.root / job
        directory.mkdir(exist_ok=True)
        write_xml(directory / "junit.xml", cases if cases is not None else
                  [case(n) for n in sorted(required)])
        self.write_names(directory / "required-names.txt", required)
        self.metadata(directory, job)
        self.export(directory)
        self.extra.extend(("--required-job", job, str(directory),
                           str(directory / "coverage-names.txt"),
                           str(directory / "required-names.txt")))
        return directory

    def export(self, directory):
        # Use the existing public extract command to create a consistent R copy,
        # including when a required test stops passing. Never forge a stale copy
        # to obtain a coverage failure instead of the missing-execution failure.
        proc = subprocess.run(
            [sys.executable, str(SCRIPT), "extract", "--set", "passed", "--junit",
             str(directory), "--out", str(directory / "coverage-names.txt")],
            capture_output=True, text=True, timeout=20,
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

    def compare(self, mode, expected):
        self.assertTrue(SCRIPT.is_file(), "Missing public comparison CLI")
        self.result.unlink(missing_ok=True)
        self.summary.unlink(missing_ok=True)
        args = [sys.executable, str(SCRIPT), "compare",
                "--default-junit", str(self.default), "--gate-junit", str(self.gate),
                "--coverage-names", str(self.coverage), "--json-out", str(self.result),
                "--summary-out", str(self.summary), *self.extra]
        if mode is not None:
            args.extend(("--mode", mode))
        env = dict(os.environ, GITHUB_SHA=IDENTITY["sha"], GITHUB_RUN_ID=IDENTITY["run_id"],
                   GITHUB_RUN_ATTEMPT=IDENTITY["run_attempt"])
        proc = subprocess.run(args, env=env, capture_output=True, text=True, timeout=20)
        self.assertEqual(proc.returncode, expected, proc.stdout + proc.stderr)
        # argparse's exit 2 must not falsely satisfy malformed-artifact tests.
        self.assertTrue(self.result.is_file(), "compare must emit structured input diagnostics")
        self.assertTrue(self.summary.is_file(), "compare must emit human input diagnostics")
        return json.loads(self.result.read_text())

    def diagnostic(self, report, value):
        self.assertIn(value, json.dumps(report))
        self.assertIn(value, self.summary.read_text())

    def both(self, expected, diagnostic=None):
        for mode in MODES:
            with self.subTest(mode=mode):
                report = self.compare(mode, expected)
                if diagnostic:
                    self.diagnostic(report, diagnostic)

    def complete_default_coverage(self):
        pending = (BASELINE | set(DISABLED)) - CATEGORY_1
        self.add_job("synthetic-complete-gate", pending)

    def test_category_one_covered_and_all_pending_names_remain_visible(self):
        for mode, expected in ((None, 0), ("conditional-c", 0), ("full-b", 1)):
            with self.subTest(mode=mode):
                report = self.compare(mode, expected)
                self.assertEqual(section_names(report, "C"), {*FVM, *CATEGORY_1})
                self.assertEqual(section_names(report, "covered"), {*FVM, *CATEGORY_1})
                self.assertEqual(section_names(report, "uncovered"),
                                 CATEGORY_2 | CATEGORY_3 | set(DISABLED))
                self.assertEqual(section_names(report, "pending_baseline", "pending-baseline", "pending"),
                                 CATEGORY_2 | CATEGORY_3)
                for key in ("C", "covered", "uncovered"):
                    self.assertEqual(report[key], sorted(section_names(report, key)))
                for name in CATEGORY_2 | CATEGORY_3 | set(DISABLED):
                    self.diagnostic(report, name)

    def test_omitted_mode_equals_explicit_conditional_mode(self):
        implicit = self.compare(None, 0)
        explicit = self.compare("conditional-c", 0)
        self.assertEqual(implicit, explicit)

    def test_full_b_accepts_complete_S_and_U_execution(self):
        self.complete_default_coverage()
        for mode in MODES:
            with self.subTest(mode=mode):
                report = self.compare(mode, 0)
                self.assertEqual(section_names(report, "uncovered"), set())
                self.assertEqual(section_names(report, "pending_baseline", "pending-baseline", "pending"), set())
                self.assertEqual(section_names(report, "C"), {*FVM, *BASELINE, *DISABLED})

    def test_primary_required_name_cannot_disappear_when_R_and_copy_both_shrink(self):
        missing = "assembly_no_occt"
        write_xml(self.default / "junit.xml", [case(missing, "skipped")])
        (self.default / "junit-rest.xml").unlink()
        write_xml(self.gate / "junit-skip-cleanup.xml",
                  [case(n, "skipped" if n == missing else "passed")
                   for n in sorted(CATEGORY_1 - set(FVM))])
        self.write_names(self.coverage, ({*FVM, *CATEGORY_1} - {missing}))
        for mode in (None, *MODES):
            with self.subTest(mode=mode):
                report = self.compare(mode, 1)
                self.assertIn(missing, section_names(report, "C"))
                self.assertIn(missing, section_names(report, "uncovered"))
                self.diagnostic(report, missing)

    def test_dynamic_default_overlap_from_each_job_also_enters_C(self):
        self.complete_default_coverage()
        write_xml(self.default / "junit-dynamic.xml", [case("dynamic_skip", "skipped"),
                                                      case("dynamic_disabled", "disabled")])
        self.add_job("observer-gate", {"observer_pass"}, cases=[
            case("observer_pass"), case("dynamic_skip"), case("dynamic_disabled"),
        ])
        for mode in MODES:
            with self.subTest(mode=mode):
                report = self.compare(mode, 0)
                self.assertTrue({"observer_pass", "dynamic_skip", "dynamic_disabled"}
                                <= section_names(report, "C"))
                self.assertEqual(section_names(report, "uncovered"), set())

    def test_every_independent_group_is_required_even_outside_default_S_U(self):
        write_xml(self.default / "junit.xml", [case("default_only")])
        (self.default / "junit-rest.xml").unlink()
        for job, required in GROUPS.items():
            if job != "petsc-fvm-gate":
                self.add_job(job, required)
        expected = {*FVM, *CATEGORY_1, *(CATEGORY_2 - {
            "material_T24", "unit_assembly_placeholder", "integration_step_parts_e2e_placeholder"})}
        for mode in MODES:
            with self.subTest(mode=mode):
                report = self.compare(mode, 0)
                self.assertEqual(section_names(report, "C"), expected)
                self.assertEqual(section_names(report, "covered"), expected)
                for job in GROUPS.keys() - {"petsc-fvm-gate"}:
                    self.assertIn(job, report["jobs"])
                    self.assertEqual(set(report["jobs"][job]["R"]), GROUPS[job])
                    self.diagnostic(report, job)
                    records = report["jobs"][job]["records"]
                    self.assertEqual({row["name"] for row in records}, GROUPS[job])
                    for row in records:
                        self.assertIn("junit.xml", row["source"])
                        self.assertEqual(row["time"], "0.01")

    def test_required_case_all_nonpassing_missing_and_wrong_case_states(self):
        self.complete_default_coverage()
        name = "jobmgr_cli_errors"
        directory = self.add_job("jobmgr-protobuf-gate", {name})
        for state in ("skipped", "disabled", "failure", "error", "missing", "wrong_case"):
            with self.subTest(state=state):
                nodes = [case("unrelated_pass")]
                if state != "missing":
                    nodes.append(case(name.upper() if state == "wrong_case" else name,
                                      "passed" if state == "wrong_case" else state))
                write_xml(directory / "junit.xml", nodes)
                self.export(directory)
                self.both(1, name)

    def test_another_job_cannot_rescue_assigned_required_test(self):
        self.complete_default_coverage()  # This job passes jobmgr_cli_errors.
        self.add_job("jobmgr-protobuf-gate", {"jobmgr_cli_errors"},
                     cases=[case("jobmgr_cli_errors", "skipped"), case("unrelated_pass")])
        self.both(1, "jobmgr_cli_errors")

    def test_cross_job_skip_and_pass_do_not_create_inconsistency(self):
        self.complete_default_coverage()
        self.add_job("observer-gate", {"observer_pass"}, cases=[
            case("observer_pass"), case("jobmgr_cli_errors", "skipped"),
            case("import_assembly_accept", "disabled"),
        ])
        for mode in MODES:
            with self.subTest(mode=mode):
                report = self.compare(mode, 0)
                self.assertEqual(section_names(report, "inconsistent", "inconsistencies"), set())

    def test_same_job_S_R_or_U_R_is_fatal_even_if_another_job_passes(self):
        self.complete_default_coverage()
        directory = self.add_job("observer-gate", {"observer_pass"})
        for state in ("skipped", "disabled"):
            with self.subTest(state=state):
                write_xml(directory / "junit-extra.xml", [
                    case("jobmgr_cli_errors", state), case("jobmgr_cli_errors"),
                ])
                self.export(directory)
                for mode in MODES:
                    with self.subTest(mode=mode):
                        report = self.compare(mode, 1)
                        self.assertIn("jobmgr_cli_errors", report["jobs"]["observer-gate"]["inconsistent"])
                        self.diagnostic(report, "jobmgr_cli_errors")

    def test_additional_job_failure_outside_required_set_is_fatal(self):
        self.complete_default_coverage()
        directory = self.add_job("observer-gate", {"observer_pass"})
        for state in ("failure", "error"):
            with self.subTest(state=state):
                write_xml(directory / "junit-extra.xml", [case("unassigned_failure", state)])
                self.export(directory)
                self.both(1, "unassigned_failure")

    def test_each_job_coverage_copy_equals_only_its_own_effective_R(self):
        self.complete_default_coverage()
        directory = self.add_job("observer-gate", {"observer_pass"})
        for values in (set(), {"observer_pass", FVM[0]}):
            with self.subTest(values=values):
                self.write_names(directory / "coverage-names.txt", values)
                self.both(1)

    def test_duplicate_required_job_ID_is_invalid_input(self):
        self.add_job("observer-gate", {"observer_pass"})
        self.extra.extend(self.extra[:5])
        self.both(2, "observer-gate")

    def test_missing_additional_job_artifact_is_invalid_input(self):
        directory = self.add_job("observer-gate", {"observer_pass"})
        shutil.rmtree(directory)
        self.both(2, "observer-gate")

    def test_missing_job_files_are_invalid_input(self):
        directory = self.add_job("observer-gate", {"observer_pass"})
        paths = [directory / name for name in
                 ("junit.xml", "coverage-names.txt", "required-names.txt", "metadata.json")]
        paths += [self.gate / "required-names.txt", self.gate / "metadata.json",
                  self.default / "metadata.json"]
        for path in paths:
            with self.subTest(path=str(path.relative_to(self.root))):
                original = path.read_bytes()
                path.unlink()
                self.both(2, path.name)
                path.write_bytes(original)

    def test_malformed_or_empty_additional_XML_is_invalid_input(self):
        directory = self.add_job("observer-gate", {"observer_pass"})
        for xml in ("<testsuite><testcase", "<testsuite/>"):
            with self.subTest(xml=xml):
                (directory / "junit.xml").write_text(xml)
                self.both(2)

    def test_every_job_identity_field_must_match_current_run(self):
        directory = self.add_job("observer-gate", {"observer_pass"})
        for artifact, job in ((self.default, "build-test"), (self.gate, "petsc-fvm-gate"),
                              (directory, "observer-gate")):
            for field, wrong in (("job_id", "other-job"), ("sha", "b" * 40),
                                 ("run_id", "45952932495"), ("run_attempt", "1")):
                with self.subTest(job=job, field=field):
                    self.metadata(artifact, job, **{field: wrong})
                    self.both(2, field)
                    self.metadata(artifact, job)

    def test_malformed_and_incomplete_metadata_is_invalid_input(self):
        directory = self.add_job("observer-gate", {"observer_pass"})
        for content in ("{broken", "[]", "{}", json.dumps(IDENTITY)):
            with self.subTest(content=content):
                (directory / "metadata.json").write_text(content)
                self.both(2, "metadata")

    def production_layout(self):
        """Actual current assignments, independently of the historical categories."""
        primary = GROUPS['petsc-fvm-gate'] | set(FVM)
        self.write_names(self.gate / 'required-names.txt', primary)
        write_xml(self.gate / 'junit-skip-cleanup.xml',
                  [case(n) for n in sorted(primary - set(FVM))])
        self.write_names(self.coverage, primary)
        write_xml(self.default / 'junit.xml', [case('default_pass')])
        (self.default / 'junit-rest.xml').unlink()
        for job, required in GROUPS.items():
            if job != 'petsc-fvm-gate':
                self.add_job(job, required)
        for folder in (self.default, self.gate, *(self.root / j for j in GROUPS
                                                if j != 'petsc-fvm-gate')):
            (folder / 'timings.txt').write_text('Total wall: seconds=1.0\n')
            (folder / 'cache.txt').write_text('cache-hit=false\n')
        self.write_names(self.default / 'required-names.txt', set())
        self.export(self.default)
        self.extra.extend(('--registry', str(SCRIPT.with_name('ci_skip_jobs.json'))))

    def test_production_registry_requires_exact_jobs_and_assigned_names(self):
        self.production_layout()
        self.both(0)
        # Consistently tampering required/R copies cannot remove an assignment.
        job = 'jobmgr-protobuf-gate'
        name = 'jobmgr_cli_errors'
        folder = self.root / job
        self.write_names(folder / 'required-names.txt', GROUPS[job] - {name})
        write_xml(folder / 'junit.xml', [case(n) for n in sorted(GROUPS[job] - {name})])
        self.export(folder)
        self.both(2, name)

    def test_malformed_registry_has_structured_input_diagnostics(self):
        self.production_layout()
        path = self.root / 'bad-registry.json'
        self.extra[-1] = str(path)
        for value in ([], {}, {'tests': None}, {'tests': [{}]},
                      {'tests': [{'name': 'x', 'job': 'gate', 'wired': 'yes'}]}):
            with self.subTest(registry=value):
                path.write_text(json.dumps(value))
                self.both(2, 'registry')

    def test_production_registry_rejects_omitted_job(self):
        self.production_layout()
        del self.extra[:5]
        self.both(2, 'Registry expected jobs')

    def test_production_evidence_files_and_default_R_copy_are_checked(self):
        self.production_layout()
        for name in ('timings.txt', 'cache.txt', 'required-names.txt'):
            with self.subTest(name=name):
                path = self.default / name
                original = path.read_bytes()
                path.unlink()
                self.both(2, name)
                path.write_bytes(original)
        self.write_names(self.default / 'coverage-names.txt', set())
        self.both(1, 'build-test coverage-names')

    def test_default_suite_failure_outside_testcase_is_fatal(self):
        self.complete_default_coverage()
        xml = (self.default / 'junit.xml').read_text()
        (self.default / 'junit.xml').write_text(xml.replace(
            '</testsuite>', '<error message="suite failed"/></testsuite>'))
        self.both(1, 'default')

    def test_empty_XML_file_is_not_hidden_by_another_valid_file(self):
        self.complete_default_coverage()
        (self.gate / 'junit-empty.xml').write_text('<testsuite/>')
        self.both(2, 'junit-empty.xml')


if __name__ == "__main__":
    unittest.main(verbosity=2)
