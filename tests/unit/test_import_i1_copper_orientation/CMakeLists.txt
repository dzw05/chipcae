if(CHIPCAE_ENABLE_JSONCONS AND TARGET chipcae_stack)
    chipcae_auto_tests(LIBS chipcae_stack jsoncons LABELS tierA TIMEOUT 120 PREFIX import_)
    set(_i1_test chipcae_autotest_tests_unit_test_import_i1_copper_orientation_import_copper_orientation)
    target_sources(${_i1_test} PRIVATE ${PROJECT_SOURCE_DIR}/kernel/src/stack_writer.cpp)
    target_compile_definitions(${_i1_test} PRIVATE CHIPCAE_ENABLE_JSONCONS=1)
    target_include_directories(${_i1_test} PRIVATE
        ${PROJECT_SOURCE_DIR}/kernel/src
        ${PROJECT_SOURCE_DIR}/apps/chipcae-solve/src
        ${PROJECT_SOURCE_DIR}/apps/chipcae-solve/include
        ${PROJECT_SOURCE_DIR}/mesh/include
        ${PROJECT_SOURCE_DIR}/mesh/background/include
        ${PROJECT_SOURCE_DIR}/mesh/cut/include)
endif()

if(CHIPCAE_ENABLE_ECAD AND TARGET chipcae-solve AND CHIPCAE_ENABLE_MFEM AND CHIPCAE_ENABLE_MPI AND CHIPCAE_ENABLE_HDF5)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(CHIPCAE_I1_BRANCHPOINT_SOLVE_EXE "$ENV{CHIPCAE_I1_BRANCHPOINT_SOLVE_EXE}"
        CACHE FILEPATH "Independently built branch-point chipcae-solve for I1 comparisons")
    if("${CHIPCAE_I1_BRANCHPOINT_SOLVE_EXE}" STREQUAL "" AND NOT "$ENV{CHIPCAE_I1_BRANCHPOINT_SOLVE_EXE}" STREQUAL "")
        set(CHIPCAE_I1_BRANCHPOINT_SOLVE_EXE "$ENV{CHIPCAE_I1_BRANCHPOINT_SOLVE_EXE}"
            CACHE FILEPATH "Independently built branch-point chipcae-solve for I1 comparisons" FORCE)
    endif()
    if("${CHIPCAE_I1_BRANCHPOINT_SOLVE_EXE}" STREQUAL "")
        message(WARNING "CHIPCAE-TEST-NOT-REGISTERED: import_i1_copper_orientation -- CHIPCAE_I1_BRANCHPOINT_SOLVE_EXE is not set; the I1 branch-point comparison did NOT run and must not be counted as passed. Set it to an independently built branch-point chipcae-solve.")
    else()
        if(NOT EXISTS "${CHIPCAE_I1_BRANCHPOINT_SOLVE_EXE}")
            message(WARNING "CHIPCAE_I1_BRANCHPOINT_SOLVE_EXE path does not exist: ${CHIPCAE_I1_BRANCHPOINT_SOLVE_EXE}; import_i1_copper_orientation remains registered and will fail when run.")
        endif()
        add_test(NAME import_i1_copper_orientation
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/solve_copper_orientation.py)
        set_tests_properties(import_i1_copper_orientation PROPERTIES LABELS tierA TIMEOUT 1200)
        set_property(TEST import_i1_copper_orientation APPEND PROPERTY ENVIRONMENT
            "CHIPCAE_SOLVE_EXE=$<TARGET_FILE:chipcae-solve>"
            "CHIPCAE_I1_BRANCHPOINT_SOLVE_EXE=${CHIPCAE_I1_BRANCHPOINT_SOLVE_EXE}"
            "CHIPCAE_MPIEXEC=${MPIEXEC_EXECUTABLE}"
            "CHIPCAE_MPIEXEC_NUMPROC_FLAG=${MPIEXEC_NUMPROC_FLAG}")
    endif()

    # Keep the acceptance runner in the build tree: this card permits only this CMake file.
    set(_i1_configure_check "${CMAKE_CURRENT_BINARY_DIR}/check_branchpoint_configure.py")
    file(WRITE "${_i1_configure_check}" [=[
"""Exercise the real project configure/CTest boundary without changing the driver."""

import argparse
import io
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tarfile
import tempfile
import time
import unittest


parser = argparse.ArgumentParser()
parser.add_argument("--source", type=Path, required=True)
parser.add_argument("--build", type=Path, required=True)
parser.add_argument("--branchpoint", required=True)
args = parser.parse_args()
# These configure-only cases need an existing file, never a numerical reference run.
# Keep them runnable when the outer build intentionally has no branchpoint configured.
if not Path(args.branchpoint).is_file():
    args.branchpoint = sys.executable
T = "import_i1_copper_orientation"
U = "import_copper_orientation"
SELF = "import_i1_branchpoint_configure_acceptance"
VARIABLE = "CHIPCAE_I1_BRANCHPOINT_SOLVE_EXE"
MARKER = "CHIPCAE-TEST-NOT-REGISTERED: " + T
WARNING = (MARKER + " -- " + VARIABLE + " is not set; the I1 branch-point comparison "
           "did NOT run and must not be counted as passed. Set it to an independently "
           "built branch-point chipcae-solve.")
REFERENCE = "78755eef452e3e470573b60df684e94e22ba6578"
ROOT = Path(tempfile.mkdtemp(prefix="i1-configure-", dir=args.build))
ENV = os.environ.copy()
ENV.pop(VARIABLE, None)
print(f"Acceptance artifacts: {ROOT}", flush=True)


def cache(build):
    return dict(re.findall(r"^([^/#\n][^:\n]*):[^=\n]+=(.*)$",
                           (build / "CMakeCache.txt").read_text(), re.M))


def run(command, environment=None):
    command = [str(value) for value in command]
    start = time.monotonic()
    result = subprocess.run(command, env=ENV if environment is None else environment,
                            text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    elapsed = time.monotonic() - start
    number = len(list(ROOT.glob("command-*.json")))
    stem = ROOT / f"command-{number:03}"
    stem.with_suffix(".log").write_text(result.stdout)
    stem.with_suffix(".json").write_text(json.dumps({
        "command": command, "branchpoint_environment":
        (ENV if environment is None else environment).get(VARIABLE),
        "returncode": result.returncode, "seconds": elapsed,
    }, indent=2) + "\n")
    print(f"rc={result.returncode} wall={elapsed:.3f}s {shlex.join(command)}", flush=True)
    return result


parent = cache(args.build)
forward = {
    "CMAKE_C_COMPILER", "CMAKE_CXX_COMPILER", "CMAKE_C_COMPILER_LAUNCHER",
    "CMAKE_CXX_COMPILER_LAUNCHER", "CMAKE_TOOLCHAIN_FILE", "CMAKE_PREFIX_PATH",
    "CMAKE_EXE_LINKER_FLAGS",
    "HDF5_DIR", "MFEM_DIR", "jsoncons_DIR", "MPI_C_COMPILER", "MPI_CXX_COMPILER",
    "MPIEXEC_EXECUTABLE", "MPIEXEC_NUMPROC_FLAG", "MPIEXEC_PREFLAGS", "MPIEXEC_POSTFLAGS",
}
definitions = {key: value for key, value in parent.items()
               if key in forward or key.startswith("CHIPCAE_ENABLE_")}
definitions.update(CMAKE_BUILD_TYPE="Release", CMAKE_MAKE_PROGRAM="ninja",
                   CHIPCAE_BUILD_TESTS="ON", CHIPCAE_BUILD_GUI="OFF")
for dependency in ("ECAD", "MFEM", "MPI", "HDF5", "JSONCONS"):
    definitions["CHIPCAE_ENABLE_" + dependency] = "ON"
# Reuse downloaded dependency sources, never their cache or generated tests.
for name in ("miniz", "clipper2", "expat", "yaml-cpp"):
    key = "FETCHCONTENT_SOURCE_DIR_" + name.upper()
    source = parent.get(key) or str(Path(parent["FETCHCONTENT_BASE_DIR"]) / (name + "-src"))
    definitions[key] = source


def configure(name, *, reference=False, value=None, environment=None, disabled=None):
    build = ROOT / name
    options = dict(definitions)
    if value is not None:
        options[VARIABLE + ":FILEPATH"] = value
    if disabled:
        options["CHIPCAE_ENABLE_" + disabled] = "OFF"
    env = dict(ENV)
    if environment is not None:
        env[VARIABLE] = environment
    source = ROOT / "reference" if reference else args.source
    result = run(["cmake", "-S", source, "-B", build, "-G", "Ninja",
                  *(f"-D{key}={value}" for key, value in options.items())], env)
    return build, result


def inventory(build):
    result = run(["ctest", "--test-dir", build, "--show-only=json-v1"])
    if result.returncode:
        raise AssertionError(result.stdout)
    tests = json.loads(result.stdout)["tests"]
    names = [test["name"] for test in tests]
    if len(names) != len(set(names)):
        raise AssertionError(f"duplicate registrations: {names}")
    return {test["name"]: test for test in tests if test["name"] != SELF}


def properties(test):
    return {entry["name"]: entry["value"] for entry in test["properties"]}


def normalized(value, build, branchpoint):
    if isinstance(value, dict):
        return {key: normalized(item, build, branchpoint) for key, item in value.items()}
    if isinstance(value, list):
        return [normalized(item, build, branchpoint) for item in value]
    if isinstance(value, str):
        value = value.replace(VARIABLE + "=" + branchpoint, VARIABLE + "=<branchpoint>")
        value = value.replace(str(build), "<build>")
        value = value.replace(str(ROOT / "reference"), "<source>")
        value = value.replace(str(args.source), "<source>")
        # The MPI session hash is derived from the defining source directory.
        value = re.sub(r"(<build>/\.ompi/)[0-9a-f]{16}", r"\1<scope>", value)
    return value


class ConfigureAcceptance(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        archive = subprocess.run(["git", "-C", str(args.source), "archive", REFERENCE],
                                 check=True, stdout=subprocess.PIPE)
        with tarfile.open(fileobj=io.BytesIO(archive.stdout)) as snapshot:
            snapshot.extractall(ROOT / "reference", filter="data")
        cls.reference, result = configure("main-valid", reference=True, value=args.branchpoint)
        if result.returncode:
            raise AssertionError("baseline configure failed:\n" + result.stdout)
        cls.main = inventory(cls.reference)

    def assert_configured(self, result, missing=False):
        self.assertEqual(result.returncode, 0, result.stdout[-8000:])
        self.assertEqual(result.stdout.count(MARKER), int(missing), result.stdout[-8000:])
        if missing:
            self.assertIn(WARNING, " ".join(result.stdout.split()))

    def assert_registered(self, build, branchpoint):
        tests = inventory(build)
        self.assertEqual(set(tests), set(self.main))
        props = properties(tests[T])
        self.assertEqual(props["TIMEOUT"], 1200)
        self.assertEqual(set(props["LABELS"]), {"tierA", "module", "owner:M1"})
        self.assertEqual(cache(build)[VARIABLE], branchpoint)
        env = props["ENVIRONMENT"]
        for entry in (
            f"CHIPCAE_SOLVE_EXE={build}/apps/chipcae-solve/chipcae-solve",
            VARIABLE + "=" + branchpoint,
            "CHIPCAE_MPIEXEC=" + parent["MPIEXEC_EXECUTABLE"],
            "CHIPCAE_MPIEXEC_NUMPROC_FLAG=" + parent["MPIEXEC_NUMPROC_FLAG"],
        ):
            self.assertEqual(env.count(entry), 1, env)
        self.assertEqual(normalized(props, build, branchpoint),
                         normalized(properties(self.main[T]), self.reference, args.branchpoint))

    def test_missing_value_only_omits_branchpoint_comparison(self):
        build, result = configure("missing")
        self.assert_configured(result, missing=True)
        self.assertEqual(set(inventory(build)), set(self.main) - {T})
        for name, count in ((T, 0), (U, 1)):
            listing = run(["ctest", "--test-dir", build, "-N", "-R", f"^{name}$"])
            self.assertEqual(listing.returncode, 0, listing.stdout)
            self.assertIn(f"Total Tests: {count}", listing.stdout)

    def test_environment_registers_original_comparison(self):
        build, result = configure("environment", environment=args.branchpoint)
        self.assert_configured(result)
        self.assert_registered(build, args.branchpoint)

    def test_explicit_filepath_registers_original_comparison(self):
        build, result = configure("definition", value=args.branchpoint)
        self.assert_configured(result)
        self.assert_registered(build, args.branchpoint)

    def test_environment_recovers_existing_empty_cache(self):
        build, result = configure("recovery")
        with self.subTest(stage="initial empty configure"):
            self.assert_configured(result, missing=True)
            self.assertNotIn(T, inventory(build))
        self.assertEqual(cache(build)[VARIABLE], "")
        build, result = configure("recovery", environment=args.branchpoint)
        self.assert_configured(result)
        self.assert_registered(build, args.branchpoint)

    def test_nonempty_definition_and_cache_win_over_environment(self):
        build, result = configure("precedence", value=args.branchpoint,
                                  environment=sys.executable)
        self.assert_configured(result)
        self.assert_registered(build, args.branchpoint)
        build, result = configure("precedence", environment=sys.executable)
        self.assert_configured(result)
        self.assert_registered(build, args.branchpoint)

    def test_false_like_nonempty_values_remain_registered(self):
        for value in ("OFF", "0", "NO", "FALSE", "NOTFOUND"):
            with self.subTest(value=value):
                build, result = configure("false-" + value, value=value,
                                          environment=args.branchpoint)
                self.assert_configured(result)
                self.assertIn("CMake Warning", result.stdout)
                self.assert_registered(build, value)

    def test_nonexistent_path_registers_then_fails_without_skip(self):
        missing = str(ROOT / "nonexistent-branchpoint")
        build, result = configure("nonexistent", value=missing)
        self.assert_configured(result)
        self.assertIn("CMake Warning", result.stdout)
        self.assertIn(missing, "".join(result.stdout.split()))
        self.assert_registered(build, missing)
        built = run(["cmake", "--build", build, "--target", "chipcae-solve", "-j2"])
        self.assertEqual(built.returncode, 0, built.stdout[-8000:])
        failed = run(["ctest", "--test-dir", build, "-R", f"^{T}$", "--output-on-failure"])
        self.assertNotEqual(failed.returncode, 0, failed.stdout)
        self.assertIn("***Failed", failed.stdout)
        self.assertIn("FileNotFoundError", failed.stdout)
        self.assertNotIn("***Skipped", failed.stdout)

    def test_current_solver_is_rejected_by_existing_driver(self):
        build, result = configure("same-file", value=args.branchpoint)
        self.assert_configured(result)
        built = run(["cmake", "--build", build, "--target", "chipcae-solve", "-j2"])
        self.assertEqual(built.returncode, 0, built.stdout[-8000:])
        current = str(build / "apps/chipcae-solve/chipcae-solve")
        build, result = configure("same-file", value=current)
        self.assert_configured(result)
        self.assert_registered(build, current)
        failed = run(["ctest", "--test-dir", build, "-R", f"^{T}$", "--output-on-failure"])
        self.assertNotEqual(failed.returncode, 0, failed.stdout)
        self.assertIn("must be independently built", failed.stdout)
        self.assertIn("***Failed", failed.stdout)
        self.assertNotIn("***Skipped", failed.stdout)

    def test_disabled_dependencies_match_main(self):
        for dependency in ("ECAD", "MFEM", "MPI", "HDF5"):
            with self.subTest(dependency=dependency):
                reference, baseline = configure("main-no-" + dependency, reference=True,
                                                 value=args.branchpoint, disabled=dependency)
                self.assert_configured(baseline)
                build, result = configure("no-" + dependency, disabled=dependency)
                self.assert_configured(result)
                tests = inventory(build)
                self.assertEqual(set(tests), set(inventory(reference)))
                self.assertNotIn(T, tests)
                self.assertIn(U, tests)

    def test_driver_self_test_is_unchanged(self):
        result = run([sys.executable, args.source / "tests/unit/test_import_i1_copper_orientation"
                      / "solve_copper_orientation.py", "--self-test"])
        self.assertEqual(result.returncode, 0, result.stdout)


unittest.main(argv=[sys.argv[0]], verbosity=2)
]=])
    add_test(NAME import_i1_branchpoint_configure_acceptance
        COMMAND ${Python3_EXECUTABLE} "${_i1_configure_check}"
            --source "${PROJECT_SOURCE_DIR}" --build "${PROJECT_BINARY_DIR}"
            --branchpoint "${CHIPCAE_I1_BRANCHPOINT_SOLVE_EXE}")
    set_tests_properties(import_i1_branchpoint_configure_acceptance PROPERTIES
        LABELS "tierA;acceptance" TIMEOUT 1200)

endif()
