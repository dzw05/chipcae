"""Acceptance for the main CI jobmgr Protobuf toolchain dependencies."""

from pathlib import Path
import shlex
import unittest

import yaml


ROOT = Path(__file__).resolve().parents[2]


class CiProtobufJobmgrTests(unittest.TestCase):
    def test_build_test_installs_protobuf_after_existing_toolchain_packages(self):
        workflow = yaml.safe_load(
            (ROOT / ".github" / "workflows" / "ci.yml").read_text(encoding="utf-8")
        )
        steps = [step for step in workflow["jobs"]["build-test"]["steps"]
                 if step.get("name") == "Install toolchain"]
        self.assertEqual(len(steps), 1, "Reuse the existing Install toolchain step")
        commands = steps[0]["run"].replace("\\\n", " ").splitlines()
        installs = [shlex.split(command, comments=True) for command in commands
                    if command.strip().startswith("sudo apt-get install ")]
        self.assertEqual(len(installs), 1, "Append to the existing apt-get install command")
        self.assertEqual(installs[0][:5],
                         ["sudo", "apt-get", "install", "-y", "--no-install-recommends"])
        # Literal baseline from the brief: preserve every existing package and its order.
        self.assertEqual(
            installs[0][5:],
            ["g++", "cmake", "ninja-build", "ccache", "ripgrep", "python3-yaml",
             "python3-numpy", "python3-scipy", "python3-h5py", "libhdf5-dev",
             "libprotobuf-dev", "protobuf-compiler"],
            "Build and test must append libprotobuf-dev and protobuf-compiler exactly once "
            "so jobmgr_local can link Protobuf and generate its protocol with protoc",
        )


if __name__ == "__main__":
    unittest.main()
