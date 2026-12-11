"""Acceptance of the workflow shell gate, using real CTest and synthetic cases.

These fixtures test CI failure propagation, not the product solver. Product
acceptance still requires the two real tests in the hosted PETSc build.
"""

from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

import yaml


ROOT = Path(__file__).resolve().parents[2]
STEP = "Test product thermo-mechanical chain (mandatory)"
SELECTION = "^(solve_product_cli|iotmc_thermo_mech_chain)$"
SUCCESS = "Thermo-mech chain: 2 passed, Skipped=0, NotRun=0"
FVM = {
    "fvm_fvm_case_e2e", "solve_fvm_thermal", "solve_fvm_thermal_cut",
    "solve_fvm_thermal_np2", "solve_fvm_elastic", "solve_fvm_bimetal",
    "solve_fvm_elastic_np2",
}


class ThermoMechGateAcceptance(unittest.TestCase):
    def setUp(self):
        self.jobs = yaml.safe_load((ROOT / ".github/workflows/ci.yml").read_text())["jobs"]
        self.steps = self.jobs["petsc-fvm-gate"]["steps"]

    def gate(self):
        matches = [step for step in self.steps if step.get("name") == STEP]
        self.assertEqual(
            len(matches), 1,
            "Missing feature: PETSc job must contain exactly one mandatory "
            "product thermo-mechanical chain step",
        )
        return matches[0]

    def run_command(self, command, **kwargs):
        # Do not time out a build-slot wait; the surrounding CTest owns timeout.
        return subprocess.run(command, capture_output=True, text=True, **kwargs)

    def fixture(self, directory):
        source = directory / "fixture"
        source.mkdir()
        (source / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.28)\n'
            'project(chain_gate_fixture LANGUAGES NONE)\n'
            'enable_testing()\n'
            f'set(python [==[{sys.executable}]==])\n'
            'add_test(NAME solve_product_cli COMMAND "${python}" -c "raise SystemExit(0)")\n'
            'add_test(NAME iotmc_thermo_mech_chain COMMAND "${python}" -c "raise SystemExit(0)")\n'
            # If the workflow broadens its selection, this case makes it red.
            'add_test(NAME solve_product_cli_unrelated COMMAND "${python}" -c "raise SystemExit(1)")\n'
        )
        build = directory / "build-pr-petsc/app"
        configured = self.run_command([
            "cmake", "-S", str(source), "-B", str(build),
            "-DCMAKE_BUILD_TYPE=Release",
        ])
        self.assertEqual(configured.returncode, 0, configured.stdout + configured.stderr)
        built = self.run_command(["cmake", "--build", str(build), "--parallel", "2"])
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        return build

    def execute(self, script, directory):
        return self.run_command(
            ["bash", "--noprofile", "--norc", "-e", "-o", "pipefail", "-c", script],
            cwd=directory,
        )

    def passed(self, script, directory):
        result = self.execute(script, directory)
        output = result.stdout + result.stderr
        self.assertEqual(result.returncode, 0, output)
        self.assertIn(SUCCESS + "\n", result.stdout)
        for name in ("solve_product_cli", "iotmc_thermo_mech_chain"):
            self.assertRegex(output, rf"Test\s+#\d+: {name}\s+\.+\s+Passed")
        log = directory / "build-pr-petsc/logs/thermo-mech-chain.log"
        self.assertTrue(log.is_file(), "The existing artifact upload needs the chain log")
        self.assertIn("iotmc_thermo_mech_chain", log.read_text())
        self.assertFalse(list(directory.rglob("*.xml")), "The new gate must not emit JUnit")

    def test_gate_runs_after_fvm_assertion_with_default_failure_conditions(self):
        step = self.gate()
        names = [item.get("name") for item in self.steps]
        index = names.index(STEP)
        self.assertEqual(names[index - 1], "Assert FVM acceptance JUnit and export coverage")
        self.assertEqual(names[index + 1], "Publish timing summary")
        self.assertNotIn("if", step, "An earlier failure must skip the new step by default")
        self.assertNotIn("continue-on-error", step)
        self.assertNotIn("timeout-minutes", step)

    def test_extracted_shell_and_python_compile(self):
        script = self.gate()["run"]
        result = self.run_command(["bash", "-n"], input=script)
        self.assertEqual(result.returncode, 0, result.stderr)
        compile(self.parser(script), "workflow thermo-mech parser", "exec")

    def test_exact_two_passed_results_succeed_and_keep_junit_separate(self):
        script = self.gate()["run"]
        with tempfile.TemporaryDirectory(prefix="chain-gate-") as temporary:
            directory = Path(temporary)
            self.fixture(directory)
            self.passed(script, directory)

    def test_one_registered_test_fails_with_missing_chain_then_restores(self):
        script = self.gate()["run"]
        self.assertEqual(script.count(SELECTION), 1, "Expected one anchored two-name selection")
        with tempfile.TemporaryDirectory(prefix="chain-gate-missing-") as temporary:
            directory = Path(temporary)
            self.fixture(directory)
            mutated = script.replace(SELECTION, "^(solve_product_cli|iotmc_thermo_mech_chain_absent)$")
            result = self.execute(mutated, directory)
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("missing=['iotmc_thermo_mech_chain']", result.stdout + result.stderr)
            self.assertNotIn(SUCCESS, result.stdout)
            self.passed(script, directory)

    def test_zero_matching_tests_fail_then_restore(self):
        script = self.gate()["run"]
        self.assertEqual(script.count(SELECTION), 1)
        with tempfile.TemporaryDirectory(prefix="chain-gate-empty-") as temporary:
            directory = Path(temporary)
            self.fixture(directory)
            result = self.execute(script.replace(SELECTION, "^iotmc_thermo_mech_chain_absent$"), directory)
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("No tests were found", result.stdout + result.stderr)
            self.assertNotIn("thermo-mech chain requires both tests", result.stdout + result.stderr,
                             "Zero matches must fail in CTest before the log parser")
            self.assertNotIn(SUCCESS, result.stdout)
            self.passed(script, directory)

    def test_failed_ctest_is_not_hidden_by_successful_tee_then_restores(self):
        script = self.gate()["run"]
        with tempfile.TemporaryDirectory(prefix="chain-gate-failure-") as temporary:
            directory = Path(temporary)
            original = self.fixture(directory)
            copied = directory / "mut-app"
            shutil.copytree(original, copied)
            ctest_file = copied / "CTestTestfile.cmake"
            text = ctest_file.read_text()
            # Change only the copied test command; keep the original build intact.
            text, count = re.subn(
                r'(?m)^add_test\((?:\[=\[)?iotmc_thermo_mech_chain(?:\]=\])? .*$',
                'add_test(iotmc_thermo_mech_chain "cmake" "-E" "false")', text,
            )
            self.assertEqual(count, 1)
            ctest_file.write_text(text)
            self.assertIn("--test-dir build-pr-petsc/app", script)
            result = self.execute(script.replace("--test-dir build-pr-petsc/app", "--test-dir mut-app"), directory)
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("***Failed", result.stdout)
            self.assertNotIn(SUCCESS, result.stdout)
            self.assertIn("***Failed", (directory / "build-pr-petsc/logs/thermo-mech-chain.log").read_text())
            self.passed(script, directory)

    def parser(self, script):
        match = re.search(r'''python3 - "\$log" <<'PY'\n(.*?)\nPY(?:\n|$)''', script, re.S)
        self.assertIsNotNone(match, "Missing inline log assertion from mandatory step")
        return match[1]

    def test_parser_rejects_skipped_not_run_disabled_and_failed_results(self):
        parser = self.parser(self.gate()["run"])
        with tempfile.TemporaryDirectory(prefix="chain-parser-") as temporary:
            log = Path(temporary) / "ctest.log"
            for status in ("Passed", "***Skipped", "***Not Run", "Disabled", "***Failed"):
                with self.subTest(status=status):
                    log.write_text(
                        "1/2 Test #17: solve_product_cli ........ Passed 0.01 sec\n"
                        f"2/2 Test #42: iotmc_thermo_mech_chain ........ {status} 0.01 sec\n"
                    )
                    result = self.run_command(["python3", "-", str(log)], input=parser)
                    self.assertEqual(result.returncode == 0, status == "Passed", result.stdout + result.stderr)
                    if status == "Passed":
                        self.assertEqual(result.stdout, SUCCESS + "\n")
                    else:
                        self.assertIn("not_passed=['iotmc_thermo_mech_chain']", result.stderr)
                        self.assertNotIn(SUCCESS, result.stdout)

    def test_parser_rejects_missing_extra_and_wrong_case_names(self):
        parser = self.parser(self.gate()["run"])
        cases = (
            ("", "missing=['iotmc_thermo_mech_chain', 'solve_product_cli']"),
            ("1/1 Test #17: solve_product_cli .... Passed 0.01 sec\n", "missing=['iotmc_thermo_mech_chain']"),
            ("1/2 Test #17: solve_product_cli .... Passed 0.01 sec\n"
             "2/2 Test #42: IOTMC_thermo_mech_chain .... Passed 0.01 sec\n", "extra=['IOTMC_thermo_mech_chain']"),
            ("1/3 Test #17: solve_product_cli .... Passed 0.01 sec\n"
             "2/3 Test #42: iotmc_thermo_mech_chain .... Passed 0.01 sec\n"
             "3/3 Test #43: unrelated .... Passed 0.01 sec\n", "extra=['unrelated']"),
        )
        with tempfile.TemporaryDirectory(prefix="chain-parser-names-") as temporary:
            log = Path(temporary) / "ctest.log"
            for text, diagnostic in cases:
                with self.subTest(diagnostic=diagnostic):
                    log.write_text(text)
                    result = self.run_command(["python3", "-", str(log)], input=parser)
                    self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertIn(diagnostic, result.stderr)
                    self.assertNotIn(SUCCESS, result.stdout)

    def test_original_fvm_selection_and_ci_ok_dependencies_stay_intact(self):
        fvm = next(step for step in self.steps if step.get("name") == "Test FVM acceptance (mandatory)")
        match = re.search(r"-R '\^\(([^']+)\)\$'", fvm["run"])
        self.assertIsNotNone(match)
        self.assertEqual(set(match[1].split("|")), FVM)
        self.assertEqual(len(match[1].split("|")), 7)
        self.assertIn('junit-fvm-acceptance.xml', fvm["run"])
        self.assertEqual(set(self.jobs["ci-ok"]["needs"]), {
            "lint", "build-test", "petsc-fvm-gate", "build-clang-werror", "mesh", "desktop",
        })
        upload = next(step for step in self.steps if step.get("name") == "Upload PETSc FVM results")
        self.assertIn("build-pr-petsc/logs/", upload["with"]["path"].splitlines())


if __name__ == "__main__":
    # Auto-collection supplies the source root as argv[1].
    unittest.main(argv=[sys.argv[0]], verbosity=2)
