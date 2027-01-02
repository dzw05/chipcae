"""Check the workflow boundary, executing its real job-result shell guard."""

from __future__ import annotations

import copy
import hashlib
import itertools
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

import yaml

from test_cli import FVM, case, write_xml


REPO = Path(__file__).resolve().parents[4]
WORKFLOW = REPO / ".github/workflows/ci.yml"
RESULT = re.compile(r"\$\{\{\s*needs\.([\w-]+)\.result\s*\}\}")
OCCT_JOB = "occt-step-gate"
OCCT_NAMES = (
    "e2e_cylinder_volume", "e2e_step_box_parts", "e2e_step_ring_chamfer_lid",
    "e2e_step_tier_c_parts", "fixture_recording", "import_assembly_accept",
    "import_assembly_accept_default", "import_assembly_exit6", "import_assembly_split_report",
    "reportfields_step_box_a1",
)
OCCT_REGEX = (
    "^(e2e_cylinder_volume|e2e_step_box_parts|e2e_step_ring_chamfer_lid|"
    "e2e_step_tier_c_parts|fixture_recording|import_assembly_accept|"
    "import_assembly_accept_default|import_assembly_exit6|import_assembly_split_report|"
    "reportfields_step_box_a1)$"
)
OCCT_TEST_STEP = "Test exact required selection"
SCRIPTS = REPO / ".github/scripts"


def canonical_digest(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True).encode()).hexdigest()


class OcctWorkflowAcceptance(unittest.TestCase):
    def setUp(self):
        self.workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
        self.jobs = self.workflow["jobs"]

    def occt(self):
        self.assertIn(OCCT_JOB, self.jobs.keys(), "Missing feature: restored occt-step-gate")
        return self.jobs[OCCT_JOB]

    def test_only_occt_is_added_to_main_jobs(self):
        self.assertEqual(set(self.jobs), {
            "lint", "build-test", "petsc-fvm-gate", "build-clang-werror",
            "mesh", "desktop", "ci-ok", OCCT_JOB,
        })

    def test_restored_job_equals_422_except_test_step_library_path(self):
        job = copy.deepcopy(self.occt())
        steps = [step for step in job["steps"] if step.get("name") == OCCT_TEST_STEP]
        self.assertEqual(len(steps), 1)
        self.assertEqual(steps[0].pop("env", None), {
            "LD_LIBRARY_PATH": "${{ env.DEPS_PREFIX }}/lib",
        })
        # Canonical parsed job from 673febb6, before adding the one permitted env.
        # Embed its digest so shallow hosted checkouts need no historical git objects.
        self.assertEqual(canonical_digest(job),
                         "d2a99eeed8f05d460061e0692a43fd2f56d1bc1d695024f56cb8f4d52386cfc0")

    def test_library_path_is_exact_and_scoped_to_occt_test_step(self):
        self.occt()
        self.assertNotIn("LD_LIBRARY_PATH", self.workflow.get("env", {}))
        found = []
        for name, job in self.jobs.items():
            self.assertNotIn("LD_LIBRARY_PATH", job.get("env", {}), name)
            for step in job.get("steps", []):
                env = step.get("env", {})
                if "LD_LIBRARY_PATH" in env:
                    found.append((name, step.get("name"), env["LD_LIBRARY_PATH"]))
        self.assertEqual(found, [(OCCT_JOB, OCCT_TEST_STEP, "${{ env.DEPS_PREFIX }}/lib")])

    def test_selection_and_execution_use_the_original_exact_ten_names(self):
        steps = {step.get("name"): step for step in self.occt()["steps"]}
        script = steps[OCCT_TEST_STEP]["run"]
        selections = re.findall(r"(?m)^selection='([^']+)'$", script)
        execution = re.findall(r"-R\s+'([^']+)'", script)
        self.assertEqual(selections, [OCCT_REGEX])
        self.assertEqual(execution, [OCCT_REGEX])
        self.assertIn('--show-only=json-v1 --tests-regex="$selection"', script)
        for argument in ("--no-tests=error", "--output-on-failure", "--output-junit", "-j 1"):
            self.assertIn(argument, script)
        for name in OCCT_NAMES:
            self.assertIsNotNone(re.search(execution[0], name))
            for near_miss in (name.upper(), "prefix_" + name, name + "_extra"):
                self.assertIsNone(re.search(execution[0], near_miss), near_miss)

    def test_configure_enables_occt_and_asserts_geometry_capability(self):
        steps = {step.get("name"): step for step in self.occt()["steps"]}
        configure = steps["Configure and build required executables"]["run"]
        for option in ("-DCHIPCAE_ENABLE_OCCT=ON", "-DCHIPCAE_ASSEMBLY_GEOMETRY_AVAILABLE=ON"):
            self.assertIn(option, configure)
        self.assertIn('assembly-capabilities.json', configure)
        self.assertIn('["geometry"] == "ON"', configure)

    def test_occt_evidence_upload_and_success_download_share_same_run_name(self):
        uploads = [step for step in self.occt()["steps"]
                   if step.get("uses", "").startswith("actions/upload-artifact@")]
        expected = "occt-step-gate-results-${{ github.run_id }}-${{ github.run_attempt }}"
        self.assertEqual(len(uploads), 1)
        self.assertEqual(uploads[0]["with"]["name"], expected)
        self.assertEqual(uploads[0]["if"], "always()")
        self.assertEqual(uploads[0]["with"]["if-no-files-found"], "error")
        downloads = [step for step in self.jobs["ci-ok"]["steps"]
                     if step.get("uses", "").startswith("actions/download-artifact@")
                     and step.get("with", {}).get("name") == expected]
        self.assertEqual(len(downloads), 1, "ci-ok must download same-run OCCT evidence")
        self.assertEqual(downloads[0]["if"], "needs.occt-step-gate.result == 'success'")

    def test_ci_ok_preserves_default_petsc_artifacts_and_comparison(self):
        steps = [step for step in self.jobs["ci-ok"]["steps"]
                 if step.get("name") != "Check results"
                 and not step.get("with", {}).get("name", "").startswith("occt-step-gate-results-")]
        # Existing checkout/download/compare steps from the #430 main baseline.
        self.assertEqual(canonical_digest(steps),
                         "3fb112b868a4c886d1868a4fdf67b929a2e402b1d4edc4cb6d2b6151e6c95b90")

    def test_occt_registry_preserves_exactly_the_ten_original_wired_rows(self):
        path = SCRIPTS / "ci_skip_jobs.json"
        self.assertTrue(path.is_file(), "Missing feature: OCCT required-name registry")
        rows = json.loads(path.read_text(encoding="utf-8"))["tests"]
        self.assertEqual(len(rows), 10)
        self.assertEqual({row["name"] for row in rows}, set(OCCT_NAMES))
        self.assertTrue(all(row["wired"] is True and row["job"] == OCCT_JOB for row in rows))
        # Original OCCT rows/fields from 673febb6, excluding the unrelated gates.
        self.assertEqual(canonical_digest(sorted(rows, key=lambda row: row["name"])),
                         "557da5a6654e488cc40fe3f11771c04b4802d12566d55d438343bcbe84dfc1b7")

    def test_occt_shell_helpers_have_valid_bash_syntax(self):
        for name in ("build_ci_cleanup_deps.sh", "ci_gate_common.sh"):
            with self.subTest(script=name):
                path = SCRIPTS / name
                self.assertTrue(path.is_file(), f"Missing feature: {name}")
                proc = subprocess.run(["bash", "-n", str(path)], capture_output=True,
                                      text=True, timeout=10)
                self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_occt_dependencies_reuse_cpu_builder_and_locked_shared_occt(self):
        path = SCRIPTS / "build_ci_cleanup_deps.sh"
        self.assertTrue(path.is_file(), "Missing feature: OCCT dependency wrapper")
        script = path.read_text(encoding="utf-8")
        for required in (
            "tests/integration/mesh_p1/ci/deps.lock", "SYSTEM_OCCT_VERSION",
            'bash .github/scripts/build_pr_petsc_deps.sh "$prefix"',
            '-DBUILD_LIBRARY_TYPE=Shared', '-DCMAKE_INSTALL_PREFIX="$prefix"',
            'test -f "$prefix/lib/libTKernel.so"',
        ):
            self.assertIn(required, script)
        for unrelated in ("realcase-synthetic-gate", "jobmgr-protobuf-gate", "vtk-cut-results-gate",
                          "vvccx-ccx-gate", "ecad-odbpp-negative-gate"):
            self.assertNotIn(unrelated, script)

    def test_cached_occt_requires_a_linux_or_macos_shared_kernel(self):
        # A Linux-only check rejects a valid macOS install. Accepting just the
        # package config (or a static archive) would miss a broken shared install.
        for library in ("libTKernel.so", "libTKernel.dylib", "libTKernel.a", None):
            with self.subTest(library=library), tempfile.TemporaryDirectory(prefix="ci-occt-") as tmp:
                repo = Path(tmp)
                scripts = repo / ".github/scripts"
                scripts.mkdir(parents=True)
                shutil.copyfile(SCRIPTS / "build_ci_cleanup_deps.sh",
                                scripts / "build_ci_cleanup_deps.sh")
                # CPU dependencies are external and expensive; the cached OCCT
                # validation below still executes the real helper unmodified.
                (scripts / "build_pr_petsc_deps.sh").write_text("exit 0\n")
                lock = repo / "tests/integration/mesh_p1/ci/deps.lock"
                lock.parent.mkdir(parents=True)
                lock.write_text("SYSTEM_OCCT_VERSION=7.6.3+dfsg1-7\n")
                prefix = repo / "prefix"
                config = prefix / "lib/cmake/opencascade/OpenCASCADEConfig.cmake"
                config.parent.mkdir(parents=True)
                config.touch()
                if library is not None:
                    (prefix / "lib" / library).touch()
                env = dict(os.environ)
                env.pop("BASH_ENV", None)
                proc = subprocess.run(
                    ["bash", str(scripts / "build_ci_cleanup_deps.sh"), OCCT_JOB, str(prefix)],
                    cwd=repo, env=env, capture_output=True, text=True, timeout=10,
                )
                self.assertEqual(proc.returncode == 0,
                                 library in ("libTKernel.so", "libTKernel.dylib"),
                                 proc.stdout + proc.stderr)

    def test_phase_records_timing_and_propagates_the_original_exit_status(self):
        path = SCRIPTS / "ci_gate_common.sh"
        self.assertTrue(path.is_file(), "Missing feature: phase timing/status helper")
        for status in (0, 23, 127):
            with self.subTest(status=status), tempfile.TemporaryDirectory(prefix="ci-phase-") as tmp:
                env = dict(os.environ, EVIDENCE=tmp)
                env.pop("BASH_ENV", None)
                proc = subprocess.run(
                    ["bash", "--noprofile", "--norc", "-euo", "pipefail", "-c",
                     'source "$1"; phase Tests bash -c "exit $2"', "phase-test", str(path), str(status)],
                    env=env, capture_output=True, text=True, timeout=10,
                )
                self.assertEqual(proc.returncode, status, proc.stdout + proc.stderr)
                timing = Path(tmp) / "timings.txt"
                self.assertTrue(timing.is_file(), "Failed phases must also record timing")
                self.assertRegex(timing.read_text(), rf"Tests: seconds=\d+, exit={status}\n")


class OcctEvidenceAcceptance(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="ci-occt-evidence-")
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name) / "evidence"
        self.env = dict(os.environ, GITHUB_JOB=OCCT_JOB, GITHUB_SHA="a" * 40,
                        GITHUB_RUN_ID="12345", GITHUB_RUN_ATTEMPT="2")

    def evidence(self, action, *extra, accepted=True):
        script = SCRIPTS / "ci_gate_evidence.py"
        # Prevent a missing entrypoint (exit 2) from falsely passing negative cases.
        self.assertTrue(script.is_file(), "Missing feature: exact-selection/JUnit evidence CLI")
        proc = subprocess.run(
            [sys.executable, str(script), action, OCCT_JOB, str(self.folder), *map(str, extra)],
            env=self.env, capture_output=True, text=True, timeout=20,
        )
        self.assertNotIn("Traceback (most recent call last)", proc.stderr, proc.stderr)
        self.assertEqual(proc.returncode == 0, accepted, proc.stdout + proc.stderr)
        return proc

    def test_prepare_records_same_run_metadata_sorted_required_names_and_start(self):
        self.evidence("prepare")
        self.assertEqual(json.loads((self.folder / "metadata.json").read_text()), {
            "job_id": OCCT_JOB, "sha": "a" * 40, "run_id": "12345", "run_attempt": "2",
        })
        self.assertEqual((self.folder / "required-names.txt").read_text(),
                         "".join(name + "\n" for name in sorted(OCCT_NAMES)))
        self.assertGreater(int((self.folder / "started.txt").read_text()), 0)

    def test_prepare_rejects_a_different_github_job(self):
        self.env["GITHUB_JOB"] = "build-test"
        proc = self.evidence("prepare", accepted=False)
        self.assertIn("GITHUB_JOB", proc.stdout + proc.stderr)

    def test_selection_accepts_all_ten_names_in_any_order(self):
        self.evidence("prepare")
        selection = self.folder / "selection.json"
        selection.write_text(json.dumps({"tests": [{"name": n} for n in reversed(OCCT_NAMES)]}))
        self.evidence("selection", "--selection", selection)

    def test_selection_rejects_empty_missing_extra_duplicate_and_wrong_case_names(self):
        self.evidence("prepare")
        selection = self.folder / "selection.json"
        variants = {
            "empty": (), "missing": OCCT_NAMES[:-1], "extra": (*OCCT_NAMES, "unexpected"),
            "duplicate": (*OCCT_NAMES, OCCT_NAMES[0]),
            "duplicate_replaces_required": (*OCCT_NAMES[:-1], OCCT_NAMES[0]),
            "wrong_case": (OCCT_NAMES[0].upper(), *OCCT_NAMES[1:]),
        }
        for label, names in variants.items():
            with self.subTest(selection=label):
                selection.write_text(json.dumps({"tests": [{"name": n} for n in names]}))
                proc = self.evidence("selection", "--selection", selection, accepted=False)
                self.assertIn("Selection mismatch", proc.stdout + proc.stderr)

    def test_finish_accepts_exactly_ten_passed_and_exports_coverage_and_wall_time(self):
        self.evidence("prepare")
        write_xml(self.folder / "junit.xml", [case(name) for name in OCCT_NAMES])
        self.evidence("finish")
        self.assertEqual((self.folder / "coverage-names.txt").read_text(),
                         "".join(name + "\n" for name in sorted(OCCT_NAMES)))
        self.assertRegex((self.folder / "timings.txt").read_text(), r"Total wall: seconds=\d+\.\d+\n")

    def test_finish_rejects_missing_extra_duplicate_and_nonpassing_junit_cases(self):
        variants = ("missing", "extra", "duplicate", "skipped", "failure", "error", "disabled",
                    "conflicting_status")
        for label in variants:
            with self.subTest(junit=label):
                self.evidence("prepare")
                cases = [case(name) for name in OCCT_NAMES]
                if label == "missing":
                    cases.pop()
                elif label == "extra":
                    cases.append(case("unexpected"))
                elif label == "duplicate":
                    cases.append(case(OCCT_NAMES[0]))
                elif label == "conflicting_status":
                    cases.append(case(OCCT_NAMES[0], "skipped"))
                else:
                    cases[0] = case(OCCT_NAMES[0], label)
                write_xml(self.folder / "junit.xml", cases)
                proc = self.evidence("finish", accepted=False)
                self.assertIn("nonpassing case", proc.stdout + proc.stderr)

    def test_finish_rejects_a_required_name_copy_that_differs_from_registry(self):
        self.evidence("prepare")
        write_xml(self.folder / "junit.xml", [case(name) for name in OCCT_NAMES])
        (self.folder / "required-names.txt").write_text("\n".join(OCCT_NAMES[:-1]) + "\n")
        proc = self.evidence("finish", accepted=False)
        self.assertIn("Required-name copy differs", proc.stdout + proc.stderr)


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

    def check_pair(self, build, gate, occt):
        step = self.result_guard()
        results = {
            "lint": "success", "build-test": build, "petsc-fvm-gate": gate,
            "occt-step-gate": occt,
            "build-clang-werror": "success", "mesh": "success", "desktop": "success",
        }
        env = dict(os.environ)
        env.pop("BASH_ENV", None)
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
        expected_pass = (build, gate, occt) in (
            ("success", "success", "success"), ("skipped", "skipped", "skipped"),
        )
        self.assertEqual(
            proc.returncode == 0, expected_pass,
            f"ci-ok guard: build-test={build}, petsc-fvm-gate={gate}, occt-step-gate={occt}; "
            f"exit={proc.returncode}\n{proc.stdout}\n{proc.stderr}",
        )

    def test_gate_is_a_required_peer_of_existing_jobs(self):
        self.assertEqual(
            set(self.jobs["ci-ok"]["needs"]),
            {"lint", "build-test", "petsc-fvm-gate", "build-clang-werror",
             "mesh", "desktop", "occt-step-gate"},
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
        commands = "\n".join(step.get("run", "") for step in self.jobs["petsc-fvm-gate"]["steps"])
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


def add_pair_test(build, gate, occt):
    def test(self):
        self.check_pair(build, gate, occt)

    test.__name__ = f"test_pair_{build}_{gate}_{occt}"
    setattr(WorkflowAcceptance, test.__name__, test)


for _build, _gate, _occt in itertools.product(
        ("success", "skipped", "failure", "cancelled"), repeat=3):
    add_pair_test(_build, _gate, _occt)


if __name__ == "__main__":
    unittest.main(verbosity=2)
