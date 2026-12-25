"""Run every frozen synthetic vector; missing results fail assertions, never skip."""
import argparse
import importlib
import json
from pathlib import Path
import resource
import sys
import time
import unittest

LEAF = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(LEAF / "src"))
MODULES = dict(validate_case="contracts", load_locks="contracts",
               canonicalize="canonical", permute="canonical", roundtrip="canonical",
               solve_reference="reference", compare_pair="score", score_suite="score")


def assert_subset(test, expected, actual, location="result"):
    if isinstance(expected, dict):
        test.assertIsInstance(actual, dict, f"{location}: missing feature result; got {actual!r}")
        for key, value in expected.items():
            test.assertIn(key, actual, f"{location}: missing evidence {key}")
            assert_subset(test, value, actual[key], location + "." + key)
    else:
        # Literal/discrete expectations and exactly representable analytic values only.
        test.assertEqual(expected, actual, location)


class Acceptance(unittest.TestCase):
    pass


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    vectors = json.loads((LEAF / "fixtures" / "acceptance.json").read_text())
    manifest = json.loads((LEAF / "fixtures" / "manifest.json").read_text())
    names = [v["name"] for v in vectors]
    if not names or len(set(names)) != len(names) or names != manifest:
        raise AssertionError("empty, duplicate or incomplete frozen acceptance list")
    for index, vector in enumerate(vectors):
        def run(self, v=vector):
            function = getattr(importlib.import_module(MODULES[v["api"]]), v["api"])
            actual = function(v["request"])
            assert_subset(self, v["expected"], actual)
        setattr(Acceptance, f"test_{index:03d}_{vector['name']}", run)
    from test_trust import TrustTests
    from test_rework import Rework
    suite = unittest.TestSuite([unittest.defaultTestLoader.loadTestsFromTestCase(Acceptance),
                                unittest.defaultTestLoader.loadTestsFromTestCase(Rework),
                                unittest.defaultTestLoader.loadTestsFromTestCase(TrustTests)])
    expected_count = suite.countTestCases()
    start = time.monotonic()
    result = unittest.TextTestRunner(verbosity=2).run(
        suite)
    report = dict(schema="screen-vv-acceptance/1", eligible=False,
                  expected=expected_count, executed=result.testsRun,
                  failures=[name.id() for name, _ in result.failures],
                  errors=[name.id() for name, _ in result.errors],
                  skipped=result.skipped, wall_seconds=time.monotonic()-start,
                  peak_rss_kib=resource.getrusage(resource.RUSAGE_SELF).ru_maxrss,
                  exchange_bytes=(LEAF / "fixtures" / "acceptance.json").stat().st_size,
                  input_vectors=len(vectors), product_resource_gate_claimed=False)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(report, indent=2) + "\n")
    return 0 if result.wasSuccessful() and not result.skipped and result.testsRun == expected_count else 1


if __name__ == "__main__":
    sys.exit(main())
