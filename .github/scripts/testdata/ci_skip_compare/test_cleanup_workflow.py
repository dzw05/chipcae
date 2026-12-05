"""Workflow boundary acceptance, including execution of the real ci-ok guard."""

import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile
import unittest

import yaml

from acceptance_data import CATEGORY_1, GROUPS
from test_cli import FVM
from test_workflow import REPO, RESULT, WORKFLOW


MANDATORY = ("build-test", *GROUPS)


class CleanupWorkflowAcceptance(unittest.TestCase):
    def setUp(self):
        self.jobs = yaml.safe_load(WORKFLOW.read_text())["jobs"]

    def job(self, name):
        self.assertIn(name, self.jobs, f"Missing independent mandatory job: {name}")
        return self.jobs[name]

    def commands(self, job):
        return "\n".join(step.get("run", "") for step in self.job(job)["steps"])

    def test_every_gate_shares_build_test_trigger_and_is_mandatory_hosted(self):
        for name in GROUPS:
            with self.subTest(job=name):
                job = self.job(name)
                self.assertEqual(" ".join(job["if"].split()),
                                 " ".join(self.jobs["build-test"]["if"].split()))
                self.assertIn(job["needs"], ("lint", ["lint"]))
                self.assertEqual(job["runs-on"], "ubuntu-latest")
                self.assertGreater(job["timeout-minutes"], 0)
                self.assertLess(job["timeout-minutes"], 360)
                if name == "petsc-fvm-gate":
                    self.assertEqual(job["timeout-minutes"], 90)
                self.assertFalse(job.get("continue-on-error", False))
                self.assertIn(name, self.jobs["ci-ok"]["needs"])
                for step in job["steps"]:
                    self.assertFalse(step.get("continue-on-error", False))

    def test_each_gate_selects_exact_group_with_strict_junit_outputs(self):
        for job, expected in GROUPS.items():
            with self.subTest(job=job):
                steps = [step.get("run", "").replace("\\\n", " ")
                         for step in self.job(job)["steps"]
                         if re.search(r"\bctest\b.*(?:-R|--tests-regex)",
                                      step.get("run", "").replace("\\\n", " "))]
                self.assertTrue(steps, f"Missing anchored CTest selection: {job}")
                selections = []
                for command in steps:
                    matches = re.findall(r"(?:-R|--tests-regex)\s+(['\"])(.*?)\1", command)
                    self.assertTrue(matches, "Use an explicit exact CTest name selection")
                    self.assertIn("--no-tests=error", command)
                    self.assertIn("--output-junit", command)
                    self.assertNotIn("--no-tests=ignore", command)
                    self.assertNotIn("|| true", command)
                    for _, pattern in matches:
                        self.assertTrue(pattern.startswith("^") and pattern.endswith("$"), pattern)
                        # Literal alternatives make extra names observable as well
                        # as omissions. Do not infer expectations from the registry.
                        inner = pattern[1:-1]
                        if inner.startswith("(") and inner.endswith(")"):
                            inner = inner[1:-1]
                        actual = set(inner.split("|"))
                        self.assertTrue(all(re.fullmatch(r"[A-Za-z0-9_]+", n) for n in actual))
                        selections.append(actual)
                        for name in actual:
                            for near in (name.upper(), "prefix_" + name, name + "_extra", name + "0"):
                                self.assertIsNone(re.search(pattern, near), near)
                if job == "petsc-fvm-gate":
                    self.assertEqual(len(selections), 2, "Keep seven plus a separate 20-case selection after OCCT reassignment")
                    self.assertCountEqual(selections, [set(FVM), GROUPS[job] - set(FVM)])
                    self.assertEqual(len(set().union(*selections)), 27)
                    self.assertIn("junit-skip-cleanup.xml", "\n".join(steps))
                else:
                    self.assertEqual(set().union(*selections), expected)

    def test_evidence_upload_paths_are_literal_and_trimmed(self):
        for job in MANDATORY:
            for step in self.job(job)['steps']:
                if step.get('uses', '').startswith('actions/upload-artifact@'):
                    for path in step['with']['path'].splitlines():
                        self.assertEqual(path, path.strip(), f'{job}: {path!r}')

    def test_numerical_jobs_supply_independent_pieceunion_reference(self):
        for job in ('petsc-fvm-gate', 'occt-step-gate', 'realcase-synthetic-gate'):
            command = self.commands(job)
            self.assertIn('git archive "$COMPARISON_BASE"', command)
            self.assertIn('--target chipcae-solve --parallel 2', command)
            self.assertIn('-DCHIPCAE_REGION_UNION_MAIN_EXECUTABLE=', command)
            self.assertIn('-DCHIPCAE_REGION_UNION_COMPARISON_BASE=', command)

    def run_guard(self, results):
        guards = [step for step in self.jobs["ci-ok"]["steps"] if "run" in step
                  and any(RESULT.search(str(v)) for v in step.get("env", {}).values())]
        self.assertEqual(len(guards), 1, "ci-ok must retain an executable result guard")
        step = guards[0]
        env = dict(os.environ)
        for key, value in step.get("env", {}).items():
            env[key] = RESULT.sub(lambda m: results[m[1]], str(value))
            self.assertNotIn("${{", env[key])
        script = RESULT.sub(lambda m: results[m[1]], step["run"])
        self.assertNotIn("${{", script)
        with tempfile.TemporaryDirectory(prefix="ci-cleanup-guard-") as directory:
            env.update(GITHUB_OUTPUT=str(Path(directory) / "outputs"),
                       GITHUB_STEP_SUMMARY=str(Path(directory) / "summary"))
            return subprocess.run(
                ["bash", "--noprofile", "--norc", "-e", "-o", "pipefail", "-c", script],
                cwd=directory, env=env, capture_output=True, text=True, timeout=10,
            )

    def successful_results(self):
        return dict.fromkeys((*MANDATORY, "lint", "build-clang-werror", "mesh", "desktop"), "success")

    def test_guard_accepts_all_success_and_intentional_all_skipped(self):
        for state in ("success", "skipped"):
            with self.subTest(state=state):
                results = self.successful_results()
                results.update(dict.fromkeys(MANDATORY, state))
                proc = self.run_guard(results)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

    def test_guard_rejects_each_individual_failure_cancellation_or_unexpected_skip(self):
        for job in MANDATORY:
            for state in ("failure", "cancelled", "skipped"):
                with self.subTest(job=job, state=state):
                    results = self.successful_results()
                    results[job] = state
                    proc = self.run_guard(results)
                    self.assertNotEqual(proc.returncode, 0,
                                        f"ci-ok accepted {job}={state}: {proc.stdout}{proc.stderr}")

    def test_guard_rejects_each_lone_success_among_intentional_skips(self):
        for job in MANDATORY:
            with self.subTest(job=job):
                results = self.successful_results()
                results.update(dict.fromkeys(MANDATORY, "skipped"))
                results[job] = "success"
                proc = self.run_guard(results)
                self.assertNotEqual(proc.returncode, 0, f"ci-ok accepted only {job} succeeding")

    def test_artifacts_are_distinct_same_run_attempt_and_contain_evidence(self):
        artifact_names = set()
        downloads = [step for step in self.jobs["ci-ok"]["steps"]
                     if step.get("uses", "").startswith("actions/download-artifact@")]
        download_paths = set()
        for name in MANDATORY:
            with self.subTest(job=name):
                uploads = [s for s in self.job(name)["steps"]
                           if s.get("uses", "").startswith("actions/upload-artifact@")]
                self.assertEqual(len(uploads), 1, name)
                upload = uploads[0]
                artifact = upload["with"]["name"]
                self.assertNotIn(artifact, artifact_names)
                artifact_names.add(artifact)
                self.assertIn("${{ github.run_id }}", artifact)
                self.assertIn("${{ github.run_attempt }}", artifact)
                paths = upload["with"]["path"]
                self.assertIn("junit", paths)
                self.assertIn("metadata.json", paths)
                if name != "build-test":
                    for evidence in ("coverage-names.txt", "required-names.txt", "timing"):
                        self.assertIn(evidence, paths)
                matches = [s for s in downloads if s["with"].get("name") == artifact]
                self.assertEqual(len(matches), 1, f"Missing exact same-run artifact download: {name}")
                path = matches[0]["with"]["path"]
                self.assertNotIn(path, download_paths)
                download_paths.add(path)
                self.assertNotIn("run-id", matches[0]["with"], "Do not fetch a different run")

    def test_production_compare_is_conditional_and_receives_every_required_job(self):
        lines = [step["run"] for step in self.jobs["ci-ok"]["steps"]
                 if "ci_skip_compare.py compare" in step.get("run", "")]
        self.assertEqual(len(lines), 1)
        args = shlex.split(lines[0].replace("\\\n", " "), comments=True)
        self.assertIn("--mode", args, "Keep full B inactive in production")
        self.assertEqual(args[args.index("--mode") + 1], "conditional-c")
        assigned = [args[i + 1] for i, arg in enumerate(args) if arg == "--required-job"]
        self.assertCountEqual(assigned, GROUPS.keys() - {"petsc-fvm-gate"})
        diagnostics = [s for s in self.jobs["ci-ok"]["steps"]
                       if s.get("uses", "").startswith("actions/upload-artifact@")]
        self.assertTrue(diagnostics, "Publish comparison diagnostics on failure")
        self.assertTrue(any("always()" in s.get("if", "") or "failure()" in s.get("if", "")
                            for s in diagnostics))

    def test_gate_build_parallelism_is_at_most_two_and_caches_exist(self):
        for job in GROUPS:
            with self.subTest(job=job):
                commands = self.commands(job)
                for workers in re.findall(r"(?:--parallel[= ]+|-j\s*)(\d+)", commands):
                    self.assertLessEqual(int(workers), 2, job)
                self.assertFalse(re.search(r"(?:--parallel|-j)\s*(?:\n|$|&&|\|\|)", commands))
                caches = [s for s in self.job(job)["steps"]
                          if s.get("uses", "").startswith("actions/cache@")]
                self.assertTrue(caches, f"Cache dependency/build outputs: {job}")

    def test_comparison_shell_preserves_failure_status_after_printing_diagnostics(self):
        steps = [s for s in self.jobs["ci-ok"]["steps"]
                 if "ci_skip_compare.py compare" in s.get("run", "")]
        self.assertEqual(len(steps), 1)
        # Replace only the comparison process at the shell boundary. Its CLI
        # semantics have their own real-process tests; here cat/summary/upload
        # handling must not turn a failed comparator into a successful step.
        for status in (0, 1, 2):
            with self.subTest(status=status):
                with tempfile.TemporaryDirectory(prefix="ci-cleanup-status-") as directory:
                    root = Path(directory)
                    entrypoint = root / ".github/scripts/ci_skip_compare.py"
                    entrypoint.parent.mkdir(parents=True)
                    entrypoint.write_text(
                        "import json, pathlib, sys\n"
                        "out = pathlib.Path(sys.argv[sys.argv.index('--json-out') + 1])\n"
                        "out.parent.mkdir(parents=True, exist_ok=True)\n"
                        "out.write_text(json.dumps({'result': 'synthetic diagnostic'}))\n"
                        f"raise SystemExit({status})\n"
                    )
                    script = steps[0]["run"]
                    self.assertNotIn("${{", script, "Pass workflow identities through env")
                    env = dict(os.environ, GITHUB_STEP_SUMMARY=str(root / "summary"),
                               GITHUB_SHA="a" * 40, GITHUB_RUN_ID="123", GITHUB_RUN_ATTEMPT="2")
                    proc = subprocess.run(
                        ["bash", "--noprofile", "--norc", "-e", "-o", "pipefail", "-c", script],
                        cwd=root, env=env, capture_output=True, text=True, timeout=10,
                    )
                    self.assertEqual(proc.returncode, status, proc.stdout + proc.stderr)
                    self.assertIn("synthetic diagnostic", proc.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
