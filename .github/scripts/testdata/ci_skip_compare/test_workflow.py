"""Check the workflow boundary, executing its real job-result shell guard."""

from __future__ import annotations

import itertools
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

import yaml

from test_cli import FVM
from acceptance_data import GROUPS


REPO = Path(__file__).resolve().parents[4]
WORKFLOW = REPO / ".github/workflows/ci.yml"
RESULT = re.compile(r"\$\{\{\s*needs\.([\w-]+)\.result\s*\}\}")


class WorkflowAcceptance(unittest.TestCase):
    def setUp(self):
        self.jobs = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))["jobs"]

    def result_guard(self):
        # Exercise the production shell, not a second implementation of its
        # success/skipped policy. Artifact/compare steps are outside this guard.
        guards = [
            step for step in self.jobs["ci-ok"]["steps"]
            if "run" in step
            and any(RESULT.search(str(value)) for value in step.get("env", {}).values())
        ]
        self.assertEqual(len(guards), 1, "ci-ok needs one explicit job-result guard")
        return guards[0]

    def check_pair(self, build, gate):
        step = self.result_guard()
        results = {
            "lint": "success", "build-test": build, "petsc-fvm-gate": gate,
            "build-clang-werror": "success", "mesh": "success", "desktop": "success",
        }
        results.update({job: build for job in GROUPS if job != "petsc-fvm-gate"})
        env = dict(os.environ)
        for key, value in step.get("env", {}).items():
            env[key] = RESULT.sub(lambda match: results[match[1]], str(value))
            self.assertNotIn("${{", env[key], "Unsupported guard expression needs a fixture update")
        script = RESULT.sub(lambda match: results[match[1]], step["run"])
        self.assertNotIn("${{", script)
        with tempfile.TemporaryDirectory(prefix="ci-ok-pair-") as directory:
            env["GITHUB_OUTPUT"] = str(Path(directory) / "outputs")
            env["GITHUB_STEP_SUMMARY"] = str(Path(directory) / "summary.md")
            proc = subprocess.run(
                ["bash", "--noprofile", "--norc", "-e", "-o", "pipefail", "-c", script],
                cwd=directory, env=env, capture_output=True, text=True, timeout=10,
            )
        expected_pass = (build, gate) in (("success", "success"), ("skipped", "skipped"))
        self.assertEqual(
            proc.returncode == 0, expected_pass,
            f"ci-ok guard: build-test={build}, petsc-fvm-gate={gate}; "
            f"exit={proc.returncode}\n{proc.stdout}\n{proc.stderr}",
        )

    def test_gate_is_a_required_peer_of_existing_jobs(self):
        self.assertTrue(
            {"lint", "build-test", "petsc-fvm-gate", "build-clang-werror", "mesh", "desktop"}
            .issubset(set(self.jobs["ci-ok"]["needs"]))
        )

    def test_dependency_wrapper_has_valid_bash_syntax(self):
        script = REPO / ".github/scripts/build_pr_petsc_deps.sh"
        self.assertTrue(script.is_file(), "Missing feature: PR PETSc dependency wrapper")
        proc = subprocess.run(["bash", "-n", str(script)], capture_output=True, text=True, timeout=10)
        self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_cpu_mfem_configure_passes_explicit_petsc_layout(self):
        builder = REPO / "tests/integration/mesh_p1/ci/build_deps_cpu.sh"
        command = re.search(r"(?m)^build mfem .*?(?:\n[ \t]+.*)*$", builder.read_text())
        self.assertIsNotNone(command, "Missing MFEM configure invocation")
        for arch in (None, "", "arch-ci-cpu"):
            with self.subTest(arch=arch):
                with tempfile.TemporaryDirectory(prefix="ci-mfem-layout-") as directory:
                    prefix = str(Path(directory) / "installed prefix")
                    output = Path(directory) / "args"
                    env = dict(os.environ, prefix=prefix, work=directory,
                               MFEM_VERSION="4.10", CAPTURE=str(output))
                    env.pop("PETSC_ARCH", None)
                    if arch is not None:
                        env["PETSC_ARCH"] = arch
                    # Capture the real builder's shell-expanded CMake boundary,
                    # without downloading or compiling dependencies in this fixture.
                    script = 'build() { printf "%s\\0" "$@" > "$CAPTURE"; }\n' + command[0]
                    proc = subprocess.run(
                        ["bash", "--noprofile", "--norc", "-e", "-u", "-c", script],
                        cwd=directory, env=env, capture_output=True, text=True, timeout=10,
                    )
                    self.assertEqual(proc.returncode, 0, proc.stderr)
                    args = output.read_bytes().decode().split("\0")[:-1]
                    self.assertIn(f"-DPETSC_DIR={prefix}", args)
                    self.assertIn(f"-DPETSC_ARCH:STRING={arch or ''}", args)

    def test_main_comparison_uses_pr_base_or_previous_push_commit(self):
        steps = self.jobs["petsc-fvm-gate"]["steps"]
        selectors = [step for step in steps if {"PR_BASE_SHA", "PUSH_BEFORE_SHA"}
                     .issubset(step.get("env", {}))]
        self.assertEqual(len(selectors), 1, "Missing independent comparison base selection")
        step = selectors[0]
        self.assertEqual(step["env"]["PR_BASE_SHA"], "${{ github.event.pull_request.base.sha }}")
        self.assertEqual(step["env"]["PUSH_BEFORE_SHA"], "${{ github.event.before }}")
        cases = (
            ("a" * 40, "b" * 40, "a" * 40),
            ("", "b" * 40, "b" * 40),
            ("", "", None),
            ("", "0" * 40, None),
            ("0" * 40, "b" * 40, None),
        )
        for pr_base, push_before, expected in cases:
            with self.subTest(pr_base=pr_base, push_before=push_before):
                with tempfile.TemporaryDirectory(prefix="ci-comparison-base-") as directory:
                    output = Path(directory) / "env"
                    env = dict(os.environ, PR_BASE_SHA=pr_base, PUSH_BEFORE_SHA=push_before,
                               GITHUB_ENV=str(output))
                    proc = subprocess.run(
                        ["bash", "--noprofile", "--norc", "-e", "-o", "pipefail", "-c", step["run"]],
                        cwd=directory, env=env, capture_output=True, text=True, timeout=10,
                    )
                    self.assertEqual(proc.returncode == 0, expected is not None, proc.stderr)
                    if expected is not None:
                        self.assertEqual(output.read_text(), f"COMPARISON_BASE={expected}\n")
                    else:
                        self.assertFalse(output.exists(), "Invalid base must not reach the build")

    def test_main_reference_applies_only_ruled_redundant_move_fix(self):
        steps = self.jobs["petsc-fvm-gate"]["steps"]
        build = next(step["run"] for step in steps
                     if "git archive" in step.get("run", ""))
        patches = re.findall(r"python3 - <<'PY'\n(.*?)\nPY", build, re.DOTALL)
        self.assertEqual(len(patches), 2, "Main reference needs both ruled build fixes")
        prefix = "// independent main reference\n    out.assembly_seconds = elapsed;\n"
        suffix = "}\n// retain all other main code\n"
        cases = (
            ("return std::move(out);", "return out;"),
            ("return out;", "return out;"),
            ("return std::move(out);\n    return out;", "return out;\n    return out;"),
            ("return other;", None),
        )
        for statement, expected_statement in cases:
            with self.subTest(statement=statement):
                with tempfile.TemporaryDirectory(prefix="ci-reference-warning-") as directory:
                    source = Path(directory) / (
                        "build-pr-petsc/reference-source/solvers/fem/src/vem_prism_hybrid.cpp")
                    source.parent.mkdir(parents=True)
                    original = prefix + "    " + statement + "\n" + suffix
                    source.write_text(original)
                    proc = subprocess.run(
                        ["python3", "-c", patches[0]], cwd=directory,
                        capture_output=True, text=True, timeout=10,
                    )
                    self.assertEqual(proc.returncode == 0, expected_statement is not None, proc.stderr)
                    expected = (prefix + "    " + expected_statement + "\n" + suffix
                                if expected_statement is not None else original)
                    self.assertEqual(source.read_text(), expected)

    def test_main_reference_applies_only_ruled_lapack_dependency(self):
        steps = self.jobs["petsc-fvm-gate"]["steps"]
        build = next(step["run"] for step in steps
                     if "git archive" in step.get("run", ""))
        patches = re.findall(r"python3 - <<'PY'\n(.*?)\nPY", build, re.DOTALL)
        self.assertEqual(len(patches), 2, "Main reference needs the ruled LAPACK dependency")
        anchor = "    target_sources(chipcae_fem PRIVATE src/colgmg_highar.cpp)\n"
        linked = (anchor + "    find_package(LAPACK REQUIRED)\n"
                  "    target_link_libraries(chipcae_fem PRIVATE LAPACK::LAPACK)\n")
        prefix = "if(CHIPCAE_ENABLE_MFEM AND MFEM_USE_PETSC)\n"
        suffix = "    find_package(OpenMP COMPONENTS CXX)\nendif()\n"
        cases = (
            (anchor, linked),
            (linked, linked),
            ("", None),
            (anchor + anchor, None),
        )
        for original_block, expected_block in cases:
            with self.subTest(original_block=original_block):
                with tempfile.TemporaryDirectory(prefix="ci-reference-lapack-") as directory:
                    source = Path(directory) / (
                        "build-pr-petsc/reference-source/solvers/fem/CMakeLists.txt")
                    source.parent.mkdir(parents=True)
                    original = prefix + original_block + suffix
                    source.write_text(original)
                    policy = Path(directory) / (
                        "build-pr-petsc/reference-source/cmake/dependencies.allowlist")
                    policy.parent.mkdir(parents=True)
                    allowed = "PETSc\nMFEM\n"
                    policy.write_text(allowed)
                    proc = subprocess.run(
                        ["python3", "-c", patches[1]], cwd=directory,
                        capture_output=True, text=True, timeout=10,
                    )
                    self.assertEqual(proc.returncode == 0, expected_block is not None, proc.stderr)
                    expected = (prefix + expected_block + suffix
                                if expected_block is not None else original)
                    self.assertEqual(source.read_text(), expected)
                    self.assertEqual(policy.read_text(),
                                     allowed + "LAPACK\n" if expected_block is not None else allowed)

    def test_gate_has_identical_trigger_policy_and_hosted_cpu_budget(self):
        self.assertTrue("petsc-fvm-gate" in self.jobs, "Missing PR PETSc job")
        gate = self.jobs["petsc-fvm-gate"]
        normalize = lambda text: " ".join(text.split())
        self.assertEqual(normalize(gate["if"]), normalize(self.jobs["build-test"]["if"]))
        self.assertIn(gate["needs"], ("lint", ["lint"]))
        self.assertEqual(gate["runs-on"], "ubuntu-latest")
        self.assertEqual(gate["timeout-minutes"], 90)
        self.assertFalse(gate.get("continue-on-error", False))
        for step in gate["steps"]:
            self.assertFalse(step.get("continue-on-error", False))

    def test_gate_ctest_selection_matches_exactly_seven_names(self):
        self.assertTrue("petsc-fvm-gate" in self.jobs, "Missing seven-test CTest invocation")
        selections = [step.get("run", "") for step in self.jobs["petsc-fvm-gate"]["steps"]
                      if "--output-junit" in step.get("run", "")
                      and "junit-fvm-acceptance.xml" in step.get("run", "")]
        self.assertEqual(len(selections), 1, "Keep the dedicated seven-test acceptance step")
        commands = selections[0]
        # Inspect arguments at the workflow/CTest boundary; do not run the
        # numerical product tests in this infrastructure-only acceptance suite.
        matches = re.findall(r"-R\s+(['\"])(.*?)\1", commands, re.DOTALL)
        self.assertEqual(len(matches), 1, "Expected one explicit acceptance selection")
        pattern = matches[0][1]
        self.assertTrue(pattern.startswith("^") and pattern.endswith("$"))
        compiled = re.compile(pattern)
        for name in FVM:
            self.assertIsNotNone(compiled.search(name), name)
            for near_miss in (name.upper(), "prefix_" + name, name + "0", name + "_extra"):
                self.assertIsNone(compiled.search(near_miss), near_miss)
        self.assertIn("--no-tests=error", commands)
        self.assertIn("--output-junit", commands)
        self.assertIn("junit-fvm-acceptance.xml", commands)
        self.assertNotIn("--no-tests=ignore", commands)


def add_pair_test(build, gate):
    def test(self):
        self.check_pair(build, gate)

    test.__name__ = f"test_pair_{build}_{gate}"
    setattr(WorkflowAcceptance, test.__name__, test)


for _build, _gate in itertools.product(("success", "skipped", "failure", "cancelled"), repeat=2):
    add_pair_test(_build, _gate)


if __name__ == "__main__":
    unittest.main(verbosity=2)
