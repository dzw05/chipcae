# SPDX-License-Identifier: Apache-2.0
"""Independent fixtures and assertions. No solver or product imports."""
import copy
import importlib.util
import json
import os
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("benchmark_under_test", ROOT / "src/benchmark.py")
SUT = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(SUT)


def fixture(name):
    return json.loads((ROOT / "fixtures" / name).read_text(encoding="utf-8"))


class Acceptance(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(dir=os.environ["SCREEN_VV_OUTPUT"])
        self.addCleanup(self.tmp.cleanup)
        self.output = Path(self.tmp.name)

    def call(self, operation, payload):
        result = SUT.request(operation, copy.deepcopy(payload), self.output)
        self.assertIsInstance(result, dict,
                              f"Missing benchmark behavior: {operation} returned no result")
        return result

    def require_rejection(self, operation, payload):
        result = self.call(operation, payload)
        self.assertEqual(result["status"], "REJECTED")
        self.assertEqual(result["allocated_bytes"], 0,
                         "Malformed data must be rejected before allocation")

    def physical_pass(self, result):
        self.assertEqual(result["numerical_status"], "PASS")
        checks = result["checks"]
        self.assertGreater(len(checks), 0)
        self.assertLessEqual(checks["original_relative"], 3e-10)
        self.assertLess(abs(checks["max_cell_abs_W"]), 1e-8)
        self.assertLess(abs(checks["global_abs_W"]), 1e-9)
        self.assertEqual(set(checks["lateral_W"]), {"xmin", "xmax", "ymin", "ymax"})
        for value in checks["lateral_W"].values():
            self.assertLess(abs(value), 1e-9)

    def cost(self, result):
        costs = result["cost"]
        for key in ("wall_s", "input_bytes", "exchange_bytes", "lifetime_peak_rss_bytes",
                    "failure_s", "recovery_s"):
            self.assertGreaterEqual(costs[key], 0, key)
        for key in ("mapping", "interface", "operator", "pc_setup", "solve", "recovery", "output"):
            self.assertGreaterEqual(costs["stages_s"][key], 0, key)
        self.assertEqual(costs["rss_scope"], "complete_process_lifetime")
