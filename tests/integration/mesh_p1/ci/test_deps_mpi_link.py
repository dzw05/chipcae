"""Standalone dependency acceptance tests; requires a real installed prefix.

Run individual tests with unittest, for example:
  python3 -m unittest discover -s tests/integration/mesh_p1/ci \
      -p test_deps_mpi_link.py -k capability -v

Run the existing installer separately for full-build and manifest acceptance.
This test does not run the smoke executable or change prefix metadata.
"""

import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile
import unittest


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[3]
SCRIPT = HERE / "build_deps_cpu.sh"


class DepsMpiLinkAcceptance(unittest.TestCase):
    def prefix(self):
        prefix = Path(os.environ.get("K1_DEPS_PREFIX", REPO / "build-k1-deps/prefix"))
        prefix = prefix.resolve()
        self.assertTrue(prefix.is_relative_to(REPO) and prefix != REPO,
                        "Acceptance prefix must be inside this worktree")
        return prefix

    def run_command(self, command):
        print("+ " + shlex.join(map(str, command)), flush=True)
        result = subprocess.run(command, cwd=REPO, text=True, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, check=False)
        print(result.stdout, end="", flush=True)
        self.assertEqual(result.returncode, 0,
                         f"{shlex.join(map(str, command))} exited {result.returncode}\n"
                         + result.stdout)
        return result.stdout

    def test_capability_release_build_twice(self):
        """Missing MPI usage requirements must not break either fresh consumer."""
        prefix = self.prefix()
        self.assertTrue(prefix.is_dir(), "Install a complete dependency prefix first")
        configs = [path.resolve() for path in prefix.rglob("*")
                   if path.name in ("MFEMConfig.cmake", "mfem-config.cmake")]
        self.assertEqual(len(configs), 1, "Expected exactly one installed MFEM config")
        config = configs[0]
        capability = SCRIPT.read_text().split("validate_capability() (", 1)[1]
        capability = capability.split("\nverify_prefix()", 1)[0]
        cmake_source = re.search(r"<<'CMAKE'[^\n]*\n(.*?)\nCMAKE", capability, re.S)
        cpp_source = re.search(r"<<'CPP'[^\n]*\n(.*?)\nCPP", capability, re.S)
        self.assertIsNotNone(cmake_source, "Cannot extract the real CMake consumer")
        self.assertIsNotNone(cpp_source, "Cannot extract the real C++ consumer")
        for attempt in (1, 2):
            with self.subTest(attempt=attempt), tempfile.TemporaryDirectory(
                    prefix="k1-mpi-acceptance-") as directory:
                smoke = Path(directory)
                (smoke / "CMakeLists.txt").write_text(cmake_source[1] + "\n")
                (smoke / "main.cpp").write_text(cpp_source[1] + "\n")
                configured = self.run_command([
                    "cmake", "-S", str(smoke), "-B", str(smoke / "build"), "-G", "Ninja",
                    "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_PREFIX_PATH={prefix}",
                    f"-DMFEM_DIR={config.parent}", f"-DK1_EXPECTED_CONFIG={config}",
                ])
                self.run_command(["cmake", "--build", str(smoke / "build"), "--parallel", "2"])
                self.assertRegex(configured, r"Found MPI(?:_CXX)?:",
                                 "Consumer must explicitly discover MPI")
                self.assertTrue((smoke / "build/k1_petsc_smoke").is_file())

if __name__ == "__main__":
    unittest.main()
