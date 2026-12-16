"""Exercise dependency manifest publication with a shared HYPRE install."""

from __future__ import annotations

import hashlib
from pathlib import Path
import subprocess
import tempfile
import unittest


REPO = Path(__file__).resolve().parents[4]
WRITER = REPO / "tests/integration/mesh_p1/ci/write_manifest.sh"


class ManifestAcceptance(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="ci-shared-hypre-")
        self.addCleanup(self.temp.cleanup)
        self.prefix = Path(self.temp.name)
        for name in (
            "lib/libmetis.so", "lib/libHYPRE.so", "lib/libhdf5.so.310.5.1",
            "lib/libmfem.a", "lib/libpetsc.so", "lib/cmake/HYPRE/HYPREConfig.cmake",
            "lib/cmake/mfem/MFEMConfig.cmake", "cmake/hdf5-config.cmake",
            "share/cmake/jsoncons/jsonconsConfig.cmake",
            "include/petsc.h", "include/petscsys.h", "include/petscconf.h",
        ):
            path = self.prefix / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(f"synthetic manifest fixture: {name}\n")
        self.manifest = self.prefix / ".k1-manifest"

    def write_manifest(self):
        return subprocess.run(
            ["bash", str(WRITER), str(self.prefix)],
            capture_output=True, text=True, timeout=20,
        )

    def test_shared_hypre_install_is_hashed_without_static_archive(self):
        proc = self.write_manifest()
        self.assertEqual(proc.returncode, 0, proc.stderr)
        checksums = {
            name: digest for kind, digest, name in
            (line.split() for line in self.manifest.read_text().splitlines()
             if line.startswith("SHA256 "))
        }
        digest = hashlib.sha256((self.prefix / "lib/libHYPRE.so").read_bytes()).hexdigest()
        self.assertEqual(checksums["lib/libHYPRE.so"], digest)
        self.assertNotIn("lib/libHYPRE.a", checksums)

    def test_static_only_hypre_cannot_replace_previous_manifest(self):
        (self.prefix / "lib/libHYPRE.so").unlink()
        (self.prefix / "lib/libHYPRE.a").write_text("synthetic static-only archive\n")
        previous = "previous complete manifest\n"
        self.manifest.write_text(previous)
        proc = self.write_manifest()
        self.assertNotEqual(proc.returncode, 0, proc.stdout)
        self.assertIn("lib/libHYPRE.so", proc.stderr)
        self.assertEqual(self.manifest.read_text(), previous)
        self.assertEqual(list(self.prefix.glob(".k1-manifest.*")), [])


if __name__ == "__main__":
    unittest.main(verbosity=2)
