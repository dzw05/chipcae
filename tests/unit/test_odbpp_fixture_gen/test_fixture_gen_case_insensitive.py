"""The fixture generator must accept job.zip and JOB.ZIP sharing one inode."""

import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
import zipfile


SOURCE = Path(sys.argv[1]).resolve()
GENERATOR = SOURCE / "tests/integration/ecad/data/odbpp/gen_archives.py"
FIXTURE = SOURCE / "tests/integration/ecad/data/odbpp/kicad4l"


class FixtureGeneratorCaseInsensitiveTest(unittest.TestCase):
    def test_same_file_and_ordinary_outputs(self):
        with TemporaryDirectory() as temporary:
            hard_link = Path(temporary) / "hard-link"
            ordinary = Path(temporary) / "ordinary"
            hard_link.mkdir()
            ordinary.mkdir()
            (hard_link / "job.zip").touch()
            # Case-insensitive filesystems already provide the same-file alias.
            if not (hard_link / "JOB.ZIP").exists():
                try:
                    os.link(hard_link / "job.zip", hard_link / "JOB.ZIP")
                except OSError as error:
                    self.fail(f"hard-link group: os.link setup failed: {error}")
            (ordinary / "job.zip").touch()
            ordinary_case_alias = (ordinary / "JOB.ZIP").exists()

            results = {}
            for group, output in (("hard-link", hard_link), ("ordinary", ordinary)):
                results[group] = subprocess.run(
                    ["python3", str(GENERATOR), str(output), str(FIXTURE)],
                    capture_output=True, text=True,
                )

            for group, output in (("hard-link", hard_link), ("ordinary", ordinary)):
                with self.subTest(group=group):
                    result = results[group]
                    self.assertEqual(
                        result.returncode, 0,
                        f"{group} group: generator exit status {result.returncode}\n"
                        f"stdout:\n{result.stdout}\nstderr:\n{result.stderr}",
                    )
                    uppercase = output / "JOB.ZIP"
                    lowercase = output / "job.zip"
                    self.assertTrue(uppercase.is_file())
                    if group == "hard-link":
                        self.assertTrue(os.path.samefile(lowercase, uppercase))
                        with zipfile.ZipFile(uppercase) as upper_archive:
                            self.assertIsNone(upper_archive.testzip())
                            with zipfile.ZipFile(lowercase) as lower_archive:
                                self.assertEqual(
                                    upper_archive.namelist(), lower_archive.namelist()
                                )
                    else:
                        self.assertEqual(
                            os.path.samefile(lowercase, uppercase), ordinary_case_alias
                        )
                    self.assertEqual(uppercase.read_bytes(), lowercase.read_bytes())

            if all(result.returncode == 0 for result in results.values()):
                self.assertEqual(
                    sorted(p.relative_to(hard_link).as_posix()
                           for p in hard_link.rglob("*") if p.is_file()),
                    sorted(p.relative_to(ordinary).as_posix()
                           for p in ordinary.rglob("*") if p.is_file()),
                )


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
