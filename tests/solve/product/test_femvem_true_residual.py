"""Check case controls against the same VEM_LINEAR ratio consumed by C1."""

import json
import math
from pathlib import Path
import sys
import tempfile
import unittest

from test_femvem_solid_case_linear import DIAGNOSTIC, Runs, decode_events, fixture


class TrueResidual(unittest.TestCase):
    def test_case_controls(self):
        with tempfile.TemporaryDirectory() as tmp:
            runs = Runs(self.executable, Path(tmp))
            for pc in ("gamg", "boomeramg", "pmg_colagg"):
                with self.subTest(pc=pc):
                    # Keep full columns for the two-level PC. Thin cells separate
                    # the preconditioned and free-DOF residuals for CG/GAMG.
                    stack, _, _, case = fixture()
                    del stack["outline"]["polygon"]
                    stack["layers"][0]["thickness"] = 0.1
                    rtol = 1e-13 if pc == "pmg_colagg" else 1e-12
                    if pc == "gamg":
                        stack["layers"].append(dict(stack["layers"][0], name="upper"))
                        stack["layers"][0]["thickness"] = 0.002
                        case["mesh"]["max_ratio"] = 100
                    case["solver"]["linear"] = {"preconditioner": pc, "rtol": rtol}
                    process, output = runs.run(pc, 2, "strict", case=case, stack=stack)
                    self.assertEqual(process.returncode, 0, process.stdout + process.stderr)
                    events = decode_events((output / "events.bin").read_bytes())
                    [linear] = [json.loads(e["text"].removeprefix("VEM_LINEAR "))
                                for e in events if e["kind"] == 20 and
                                e["text"].startswith("VEM_LINEAR ")]
                    self.assertEqual(linear["pc_used"], pc)
                    self.assertGreater(linear["reason"], 0)
                    rhs, residual = linear["rhs_norm"], linear["residual_norm"]
                    self.assertTrue(math.isfinite(rhs) and rhs > 0)
                    self.assertTrue(math.isfinite(residual) and residual >= 0)
                    print(f"{pc}: residual_norm/rhs_norm={residual / rhs}, rtol={rtol}")
                    self.assertLessEqual(residual / rhs, rtol)

                    case["solver"]["linear"]["max_iter"] = 1
                    limited, output = runs.run(pc, 2, "limited", case=case, stack=stack)
                    self.assertNotEqual(limited.returncode, 0)
                    self.assertEqual(DIAGNOSTIC.findall(limited.stderr), [("-3", "1", pc)])
                    self.assertFalse(list(output.rglob("*.vtkhdf")))


if __name__ == "__main__":
    TrueResidual.executable = sys.argv.pop(1)
    unittest.main()
