"""Exercise consumed-report filtering through the real IPC importer.

Snapshots live in the C++ acceptance test so both entry points share the exact
public-fixture expectations, including all eleven serialized fields. The original
snapshots retain the explicit consumed deletions; A expectations follow the public
XML whitelist audit (101 kicad4l / 51 kicad10 promotions, Circle and Oval instances).
"""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(os.environ.get("CHIPCAE_SOURCE_DIR", Path(__file__).resolve().parents[3]))
DATA = ROOT / "tests/integration/ecad/data"
MAPPING = ROOT / "tests/integration/import_cli/material_map.json"
SNAPSHOTS = Path(__file__).with_name("test_report_consumed.cpp")
FIXTURES = {
    "kicad4l": DATA / "odbpp/kicad4l.ipc2581.xml",
    "kicad10": DATA / "kicad_like/board_kicad10/board.xml",
}
# Captured at adcbe340aa73b06daccc271809e8d3cf26c33eef, identical output names.
# U-20261230-D3-SB candidate: kicad10 marks F.Cu side=TOP / B.Cu side=BOTTOM, so the numeric stack is
# now bottom-up (B.Cu at z=0); every layer record and polyset layer is byte-identical, only reversed.
# Previous values: stack fe3eb9d9..., polyset f3c6ebf3..., import_layers fdef57a3....
KICAD10_HASHES = {
    "stack.json": "47a952343006546a0b6a3a996b8f4099afbfd6540770a4fae4ad711b4004e4fa",
    "board.polyset": "9601b520e0e3ee587d2e0f54feca3bebef8ebd0280db6d41bc72ad9137e752ff",
    "import_layers.json": "7eabc87ed448c2c9899ee1b24253a9ad619ad37a08726624180c909c5efff564",
}


def baseline(name, accept):
    source = SNAPSHOTS.read_text(encoding="utf-8")
    mode = "accepted" if accept else "rejected"
    block = source.split(f"// BEGIN {name} {mode}", 1)[1].split(
        f"// END {name} {mode}", 1)[0]
    report = json.loads(re.search(r'R"REPORT\((.*?)\)REPORT"', block, re.S).group(1))
    deletion_block = re.search(
        rf"const std::vector<Deletion> {name}_deletions = \{{(.*?)\n\}};",
        source, re.S).group(1)
    deleted = set(re.findall(r'\{\d+, "([^"]+)"\}', deletion_block))
    before = {d["defect_id"]: d for d in report["defects"]}
    assert deleted <= before.keys(), "frozen deletion IDs must exist in baseline"
    for defect_id in deleted:
        report["tier_counts"][before[defect_id]["tier"]] -= 1
    report["defects"] = [d for d in report["defects"] if d["defect_id"] not in deleted]
    return report, deleted


def invoke(executable, directory, name, accept):
    directory.mkdir()
    command = [str(executable), str(FIXTURES[name]), "-o", str(directory / "stack.json"),
               "--polyset", str(directory / "board.polyset"),
               "--report", str(directory / "defects.json"), "--material-map", str(MAPPING)]
    if accept:
        command.append("--accept-b-tier")
    process = subprocess.run(command, capture_output=True, text=True, timeout=45)
    report = json.loads((directory / "import_report.json").read_text(encoding="utf-8"))
    public = json.loads((directory / "defects.json").read_text(encoding="utf-8"))
    return process, report, public


class ConsumedReportCLI(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix="report-consumed-cli-")
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.directory = Path(cls.temporary.name)
        cls.runs = {}
        for name in FIXTURES:
            for accept in (False, True):
                directory = cls.directory / f"{name}-{accept}"
                cls.runs[name, accept] = invoke(EXECUTABLE, directory, name, accept)

    def test_missing_or_nonexecutable_importer_fails_without_skip(self):
        environment = dict(os.environ)
        environment.pop("CHIPCAE_IMPORT_EXE", None)
        candidates = [None, self.directory / "missing-importer", self.directory]
        nonexecutable = self.directory / "not-executable"
        nonexecutable.write_text("not an importer", encoding="utf-8")
        nonexecutable.chmod(0o600)
        if not os.access(nonexecutable, os.X_OK):
            candidates.append(nonexecutable)
        for candidate in candidates:
            with self.subTest(executable=candidate):
                if candidate is not None:
                    environment["CHIPCAE_IMPORT_EXE"] = str(candidate)
                process = subprocess.run(
                    [sys.executable, str(Path(__file__).resolve())], env=environment,
                    capture_output=True, text=True, timeout=10)
                self.assertEqual(process.returncode, 1, process.stderr)
                self.assertIn("CHIPCAE_IMPORT_EXE must name an executable importer", process.stderr)

    def test_kicad4l_plated_slot_only_needs_b_confirmation(self):
        for accept in (False, True):
            with self.subTest(accept=accept):
                process, report, public = self.runs["kicad4l", accept]
                self.assertEqual(process.returncode, 0 if accept else 6, process.stderr)
                self.assertEqual(process.stderr, "" if accept else
                                 "IMPORT_CONFIRMATION_REQUIRED: tier B defects require confirmation\n")
                self.assertEqual(public["defects"], [])
                removed = {"board/SlotCavity/1376", "board/Xform/1378", "board/Oval/1379"}
                self.assertFalse(removed & {d["defect_id"] for d in report["defects"]})
                self.assertEqual(report["tier_counts"]["C"], 0)
                directory = self.directory / f"kicad4l-{accept}"
                for name in ("stack.json", "board.polyset", "import_layers.json"):
                    self.assertEqual((directory / name).exists(), accept)

    def test_exact_surviving_defects_and_every_tier_count(self):
        for name in FIXTURES:
            for accept in (False, True):
                with self.subTest(fixture=name, accept=accept):
                    _, report, public = self.runs[name, accept]
                    expected, _ = baseline(name, accept)
                    self.assertEqual(public["defects"], [])
                    for field in ("defects", "tier_counts"):
                        with self.subTest(field=field):
                            self.assertEqual(report[field], expected[field])
                    self.assertTrue(all(len(d) == 11 and "size_unit" in d
                                        for d in report["defects"]))

    def test_explicit_consumed_ids_are_absent(self):
        for name in FIXTURES:
            for accept in (False, True):
                _, report, _ = self.runs[name, accept]
                _, deleted = baseline(name, accept)
                actual = {d["defect_id"] for d in report["defects"]}
                with self.subTest(fixture=name, accept=accept):
                    self.assertEqual(actual & deleted, set(), "consumed element IDs remain")

    def test_existing_successful_fixture_retains_geometry_bytes(self):
        # Preserve the original kicad10 geometry hashes independently of kicad4l.
        process, _, public = self.runs["kicad10", True]
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertEqual(public["defects"], [])
        directory = self.directory / "kicad10-True"
        for name, digest in KICAD10_HASHES.items():
            with self.subTest(artifact=name):
                self.assertEqual(hashlib.sha256((directory / name).read_bytes()).hexdigest(), digest)
        rejected, _, _ = self.runs["kicad10", False]
        self.assertEqual(rejected.returncode, 6, rejected.stderr)


if __name__ == "__main__":
    configured = os.environ.get("CHIPCAE_IMPORT_EXE")
    if not configured or not Path(configured).is_file() or not os.access(configured, os.X_OK):
        print("CHIPCAE_IMPORT_EXE must name an executable importer", file=sys.stderr)
        sys.exit(1)
    EXECUTABLE = Path(configured)
    unittest.main(argv=[sys.argv[0]])
