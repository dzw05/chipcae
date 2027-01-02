"""Single-board IPC-2581 orientation marker and warning contract (synthetic boards only).

Independent of the frozen import_cli goldens and the I3 import-report/1.0 samples: those stay
byte-for-byte as recorded. This test reads tests/integration/ecad/data/board_2layer.xml and only
writes edited copies to a temporary directory:
  unmarked  all layers side="INTERNAL" (the fixture as committed): source order kept; the
            machine-readable ORIENTATION_UNVERIFIED marker is the only import_layers.json warning,
            while stdout, stderr and defects.json keep their legacy bytes (empty stderr, message "")
            so the frozen import_cli goldens of these boards still hold.
  no_side   side attributes removed: same, with side MISSING.
  oriented  F.Cu TOP, B.Cu BOTTOM: stack written bottom-up (B.Cu first), no marker anywhere.
  reversed  F.Cu BOTTOM, B.Cu TOP: source order kept, no marker.
  both_top  F.Cu TOP, B.Cu TOP: rejected; stderr is the single protocol line, no Warning line and
            no marker, and nothing is published.
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(os.environ.get("CHIPCAE_SOURCE_DIR", Path(__file__).resolve().parents[3]))
SOURCE = ROOT / "tests/integration/ecad/data/board_2layer.xml"
MATERIAL_MAP = ROOT / "tests/integration/import_cli/material_map.json"
TAIL = "; source order kept, not valid for formal (RB1) acceptance"
MARKER = {
    "unmarked": "ORIENTATION_UNVERIFIED: code=NO_SIDE_MARKS board=<unnamed> "
                "layers=F.Cu:INTERNAL,Core:INTERNAL,B.Cu:INTERNAL" + TAIL,
    "no_side": "ORIENTATION_UNVERIFIED: code=NO_SIDE_MARKS board=<unnamed> "
               "layers=F.Cu:MISSING,Core:MISSING,B.Cu:MISSING" + TAIL,
}


def variant(text, name):
    f = '<Layer name="F.Cu" layerFunction="SIGNAL" side="INTERNAL"'
    b = '<Layer name="B.Cu" layerFunction="SIGNAL" side="INTERNAL"'
    if name == "unmarked":
        return text
    if name == "no_side":
        return text.replace(' side="INTERNAL"', "")
    sides = {"oriented": ("TOP", "BOTTOM"), "reversed": ("BOTTOM", "TOP"), "both_top": ("TOP", "TOP")}[name]
    return (text.replace(f, f.replace("INTERNAL", sides[0]))
                .replace(b, b.replace("INTERNAL", sides[1])))


class OrientationMarkerCLI(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        exe = os.environ.get("CHIPCAE_IMPORT_EXE")
        if not exe or not os.access(exe, os.X_OK):
            raise RuntimeError("CHIPCAE_IMPORT_EXE must name an executable importer")
        cls.tmp = tempfile.TemporaryDirectory(prefix="orientation-marker-")
        text = SOURCE.read_text(encoding="utf-8")
        assert text.count(' side="INTERNAL"') == 3, "board_2layer.xml layer sides changed"
        cls.runs = {}
        for name in ("unmarked", "no_side", "oriented", "reversed", "both_top"):
            work = Path(cls.tmp.name) / name
            work.mkdir()
            (work / "board.xml").write_text(variant(text, name), encoding="utf-8")
            process = subprocess.run([exe, "board.xml", "-o", "stack.json",
                                      "--material-map", str(MATERIAL_MAP)], cwd=work,
                                     capture_output=True, timeout=60)
            cls.runs[name] = (process, work)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def doc(self, work, name):
        return json.loads((work / name).read_bytes())

    def order(self, work):
        return [layer["name"] for layer in self.doc(work, "stack.json")["layers"]]

    def test_unoriented_boards_carry_exact_marker_in_layer_report_only(self):
        for name, marker in MARKER.items():
            process, work = self.runs[name]
            with self.subTest(case=name):
                self.assertEqual(process.returncode, 0, process.stderr)
                self.assertEqual(process.stdout, b"")
                self.assertEqual(process.stderr, b"")
                self.assertEqual((work / "defects.json").read_bytes(),
                                 b'{"schema_version":"import-report/1.0","code":"OK","message":"",'
                                 b'"defects":[]}\n')
                self.assertEqual(self.doc(work, "import_layers.json")["warnings"], [marker])
                for file in work.iterdir():
                    if file.name != "import_layers.json":
                        self.assertNotIn(b"ORIENTATION_UNVERIFIED", file.read_bytes(), file.name)
                self.assertEqual(self.order(work), ["F.Cu", "Core", "B.Cu"])
                self.assertNotIn(str(work), marker)

    def test_oriented_boards_have_no_marker(self):
        for name, order in (("oriented", ["B.Cu", "Core", "F.Cu"]), ("reversed", ["F.Cu", "Core", "B.Cu"])):
            process, work = self.runs[name]
            with self.subTest(case=name):
                self.assertEqual(process.returncode, 0, process.stderr)
                self.assertEqual(process.stderr, b"")
                self.assertEqual(self.doc(work, "defects.json")["message"], "")
                self.assertEqual(self.doc(work, "import_layers.json")["warnings"], [])
                self.assertEqual(self.order(work), order)
                for file in work.iterdir():
                    self.assertNotIn(b"ORIENTATION_UNVERIFIED", file.read_bytes(), file.name)

    def test_rejected_board_keeps_single_line_error_and_publishes_nothing(self):
        process, work = self.runs["both_top"]
        self.assertEqual(process.returncode, 7, process.stderr)
        self.assertEqual(process.stderr.count(b"\n"), 1, process.stderr)
        self.assertTrue(process.stderr.startswith(b"IMPORT_REJECTED: board orientation: both end "
                                                  b"layers are marked TOP"), process.stderr)
        self.assertNotIn(b"Warning", process.stderr)
        self.assertNotIn(b"ORIENTATION_UNVERIFIED", process.stderr)
        self.assertFalse((work / "stack.json").exists())
        report = self.doc(work, "defects.json")
        self.assertEqual(report["code"], "IMPORT_REJECTED")
        self.assertEqual(report["message"].encode() + b"\n", process.stderr)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]], verbosity=2)
