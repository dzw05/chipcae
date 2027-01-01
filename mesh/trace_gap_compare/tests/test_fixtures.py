"""Check the actual serialized inputs, independently of the mapping and solver."""

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

GENERATOR = Path(__file__).resolve().parents[1] / "fixtures" / "generate.py"
GAPS = {"inside": 420, "face": 360, "tile": 480, "narrow": 420}
CONTACTS = ("shared", "shared_reversed")
FIXTURES = ("intact", *GAPS, *CONTACTS)
REVISIONS = ("before", "after")


def generate(path):
    subprocess.run([sys.executable, GENERATOR, path], check=True)
    return sorted(p.relative_to(path) for p in path.rglob("*") if p.is_file())


def area2(ring):
    return sum(x * v - y * u for (x, y), (u, v) in zip(ring, ring[1:] + ring[:1]))


class FixtureTests(unittest.TestCase):
    def test_repeatable_inputs_and_controls(self):
        with tempfile.TemporaryDirectory(dir=".") as root:
            a, b = Path(root) / "a", Path(root) / "b"
            files = generate(a)
            self.assertEqual(files, generate(b))
            expected = {f"{f}_{r}.json": (f, r) for f in FIXTURES for r in REVISIONS}
            self.assertEqual(files, sorted(map(Path, expected)))
            settings = {}
            for path in files:
                with self.subTest(path=path):
                    self.assertEqual((a / path).read_bytes(), (b / path).read_bytes())
                    case = json.loads((a / path).read_bytes())
                    self.assertEqual((case["fixture"], case["revision"]), expected[path.name])
                    self.check_geometry(case)
                    fixed = {k: v for k, v in case.items() if k not in ("layers", "revision")}
                    self.assertEqual(fixed, settings.setdefault(case["fixture"], fixed))

    def check_geometry(self, case):
        name = case["fixture"]
        after = case["revision"] == "after"
        layers = case["layers"]
        self.assertEqual(sum(layer["thickness_dbu"] for layer in layers), 120)
        rings = [p for layer in layers for p in layer["polygons_dbu"]]
        for ring in rings:
            for x, y in ring:
                self.assertIs(type(x), int)
                self.assertIs(type(y), int)
                self.assertTrue(0 <= x <= 840 and 0 <= y <= 360)

        if name in CONTACTS:
            self.assertEqual([layer["thickness_dbu"] for layer in layers], [60, 60])
            self.assertEqual([len(layer["polygons_dbu"]) for layer in layers], [1, 1])
            lower, upper = rings
            if name == "shared_reversed":
                lower, upper = lower[::-1], upper[::-1]
            self.assertEqual(lower, [[0, 0], [840, 0], [840, 360]])
            self.assertEqual(upper[-2:], [[840, 360], [0, 360]])
            self.assertEqual(upper[:-2], [[0, 0], [56, 0], [840, 336]] if after else [[0, 0]])
            # Upper and lower cover the rectangle. Excess area is their overlap.
            self.assertEqual(area2(lower) + area2(upper) - 2 * 840 * 360,
                             2 * (19488 if after else 0))
            self.assertEqual(case["normal"], "z")
            self.assertTrue(case["sections_dbu"][0] < 60 < case["sections_dbu"][1])
            return

        self.assertEqual(case["normal"], "x")
        self.assertEqual(len(layers), 1)
        pitch = case["coarse_pitch_dbu"][0]
        if name == "intact":
            self.assertEqual(len(rings), 1)
            self.assertEqual(area2(rings[0]), 2 * 840 * (240 if after else 120))
            self.assertEqual({x for x, _ in rings[0]}, {0, 840})
            self.assertTrue(all(y % case["coarse_pitch_dbu"][1] == 0 for _, y in rings[0]))
            return

        left, right = rings
        lo, hi = max(x for x, _ in left), min(x for x, _ in right)
        self.assertEqual(lo + hi, 2 * GAPS[name])
        self.assertTrue(case["sections_dbu"][0] < lo < hi < case["sections_dbu"][1])
        if name == "narrow":
            self.assertEqual(hi - lo, 8 if after else 4)
            self.assertLess(hi - lo, case["extraction_pitch_dbu"][0])
        else:
            self.assertEqual(hi - lo, 48 if after else 24)
        if name in ("face", "tile"):
            self.assertEqual(GAPS[name] % pitch, 0)
            offset = GAPS[name] - case["tile_origin_x_dbu"]
            self.assertEqual(offset % case["tile_width_dbu"] == 0, name == "tile")
        else:
            self.assertEqual(lo // pitch, hi // pitch)
