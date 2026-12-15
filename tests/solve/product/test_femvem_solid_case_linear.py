"""Case-supplied mechanics tolerances, iteration budgets and unchanged defaults.

Run the real product CLI: ignoring either supplied control must fail independently.
The synthetic construction is copied from test_product_cli.py (which runs on import).
"""

import argparse
import copy
import itertools
import json
import math
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

import h5py
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "integration" / "fvm_case_e2e"))
from fvm_case_util import decode_events


REFERENCE = 300.0
COMBINATIONS = tuple(itertools.product(("gamg", "boomeramg"), (1, 2)))
DIAGNOSTIC = re.compile(r"reason=(-?\d+) iterations=(\d+)[^\n]*?\bpc=(\S+)")
TRUE_RESIDUAL = re.compile(
    r"^\s*(\d+) KSP preconditioned resid norm \S+ true resid norm (\S+) "
    r"\|\|r\(i\)\|\|/\|\|b\|\| (\S+)\s*$", re.MULTILINE)


def table(columns):
    return {"temperatures": [REFERENCE],
            "columns": {key: [value] for key, value in columns.items()},
            "interpolation": "constant", "extrapolation": "clamp"}


def fixture():
    stack = {"id": "synthetic-product", "unit": "m", "symmetry": "none",
             "package_type": "FCBGA", "outline": {"box": [0, 0, 1, 1],
                 "polygon": [[0, 0], [.9, 0], [.9, 1], [0, 1]]},
             "layers": [{"name": "solid", "kind": "Explicit", "material": "synthetic",
                         "thickness": 1, "n_elem_min": 2, "grading": 1}]}
    material = {"schema": "chipcae.material_library/1", "materials": [{
        "id": "synthetic", "schema_version": "1", "unit_system": "SI",
        "model": "thermo_elastic", "density": 1, "conductivity": 1,
        "elastic": {"symmetry": "isotropic", "table": table({"E": 2.0, "nu": .2})},
        "thermal_expansion": {"symmetry": "isotropic", "cte_type": "tangent",
                              "stress_free_temperature": REFERENCE,
                              "table": table({"alpha": .01})},
        "provenance": {"source_type": "illustrative", "confidence": "illustrative"}}]}
    profile = {"schema": "chipcae.run_profile/1.0", "ranks": 1, "backend": "cpu", "gpus": 0}
    case = {"schema": "chipcae.case/1.0", "stack": {"ref": "stack.json"},
            "materials": {"ref": "materials.json"},
            "mesh": {"type": "aligned_cartesian_cut", "nx": 2, "ny": 2,
                     "levels": 1, "min_elems_per_layer": 2, "max_ratio": 10},
            "physics": [{"id": "mech", "solver": "fem_vem.solid"}],
            "loads": [{"type": "uniform_temperature", "T_ref": REFERENCE,
                       "T_target": REFERENCE + 3.0}],
            "constraints": {"rigid": "3-2-1"},
            "solver": {"linear": {"preconditioner": "gamg"}}, "output": {"format": "vtkhdf"}}
    return stack, material, profile, case


class Runs:
    def __init__(self, executable, root):
        self.executable = str(Path(executable).resolve())
        self.root = root
        self.defaults = {}

    def run(self, pc, order, name, controls=None, *, case=None, stack=None, options=""):
        base_stack, material, profile, base_case = fixture()
        base_case["solver"]["linear"] = {"preconditioner": pc, **(controls or {})}
        case = copy.deepcopy(base_case if case is None else case)
        case["x-vem-order"] = order
        work = self.root / f"{pc}-k{order}-{name}"
        work.mkdir()
        for part, data in (("case", case), ("stack", base_stack if stack is None else stack),
                           ("materials", material), ("profile", profile)):
            (work / f"{part}.json").write_text(json.dumps(data), encoding="utf-8")
        return self.invoke(work, options)

    def invoke(self, work, options=""):
        output = work / "output"
        environment = dict(os.environ, OPENBLAS_NUM_THREADS="1", OMP_NUM_THREADS="1",
                           PETSC_OPTIONS=options)
        command = [self.executable, "--case", str(work / "case.json"),
                   "--profile", str(work / "profile.json"), "--out", str(output)]
        result = subprocess.run(command, capture_output=True, text=True, timeout=45,
                                env=environment)
        (work / "stdout.txt").write_text(result.stdout, encoding="utf-8")
        (work / "stderr.txt").write_text(result.stderr, encoding="utf-8")
        (work / "process.json").write_text(json.dumps(
            {"command": command, "returncode": result.returncode}), encoding="utf-8")
        print(f"{work.name}: exit={result.returncode} diag={DIAGNOSTIC.findall(result.stderr)}",
              flush=True)
        return result, output

    def default(self, pc, order):
        key = pc, order
        if key not in self.defaults:
            self.defaults[key] = self.run(pc, order, "default")
        return self.defaults[key]


def snapshot(output):
    """Compare field content, excluding file metadata, paths, timings and RSS."""
    manifest = json.loads((output / "manifest.json").read_text(encoding="utf-8"))
    assert len(manifest["steps"]) == 1, manifest
    fields = {}
    with h5py.File(output / manifest["steps"][0]["file"]) as h5:
        def visit(name, node):
            if isinstance(node, h5py.Dataset) and name.rsplit("/", 1)[-1] in ("U", "T"):
                data = np.asarray(node)
                assert np.isfinite(data).all(), name
                fields[name] = (data.shape, data.dtype.str, data.tobytes())
        h5.visititems(visit)
    for field in ("U", "T"):
        assert any(name.endswith("/" + field) and math.prod(shape) > 0
                   for name, (shape, _, _) in fields.items()), (
            "missing field", field, fields.keys())
    summary = tuple(sorted((entry["name"], float(entry["value"]).hex())
                           for entry in manifest["summary"]))
    assert summary and all(math.isfinite(float.fromhex(value)) for _, value in summary), summary
    return fields, summary


class CaseLinearControls(unittest.TestCase):
    def diagnostic(self, run, pc):
        process, _ = run
        records = DIAGNOSTIC.findall(process.stderr)
        self.assertEqual(len(records), 1, process.stdout + process.stderr)
        reason, iterations, actual_pc = records[0]
        self.assertEqual(actual_pc, pc)
        return int(reason), int(iterations)

    def linear_event(self, output, pc, order):
        events = decode_events((output / "events.bin").read_bytes())
        records = [json.loads(event["text"].removeprefix("VEM_LINEAR "))
                   for event in events if event["kind"] == 20 and
                   event["text"].startswith("VEM_LINEAR ")]
        self.assertEqual(len(records), 1, records)
        record = records[0]
        self.assertEqual(record["order"], order)
        self.assertEqual(record["pc_requested"], pc)
        return record

    def success(self, run, pc, order):
        process, output = run
        self.assertEqual(process.returncode, 0, process.stdout + process.stderr)
        self.assertEqual(process.stderr.count("vem/solver: diag "), 1, process.stderr)
        reason, iterations = self.diagnostic(run, pc)
        self.assertGreater(reason, 0)
        record = self.linear_event(output, pc, order)
        self.assertEqual(record["pc_used"], pc)
        self.assertEqual(record["reason"], reason)
        residual, rhs = record["residual_norm"], record["rhs_norm"]
        self.assertTrue(math.isfinite(residual) and residual >= 0, record)
        self.assertTrue(math.isfinite(rhs) and rhs > 0, record)
        relative = residual / rhs
        self.assertTrue(math.isfinite(relative), record)
        print(f"{output.parent.name}: true_relative_residual={relative.hex()}", flush=True)
        return reason, iterations, relative

    def baseline(self, pc, order):
        run = self.runs.default(pc, order)
        metrics = self.success(run, pc, order)
        self.assertGreater(metrics[1], 2, "fixture needs an intermediate iteration budget")
        return run, metrics

    def no_success(self, output):
        self.assertFalse(list(output.rglob("*.vtkhdf")), "failed solve published a step")
        manifest = output / "manifest.json"
        if manifest.exists():
            self.assertEqual(json.loads(manifest.read_text(encoding="utf-8"))["steps"], [])

    def test_default_nonzero_solve(self):
        for pc, order in COMBINATIONS:
            with self.subTest(pc=pc, order=order):
                run, _ = self.baseline(pc, order)
                snapshot(run[1])

    def test_max_iter_one_is_honored(self):
        for pc, order in COMBINATIONS:
            with self.subTest(pc=pc, order=order):
                self.baseline(pc, order)
                run = self.runs.run(pc, order, "max-1", {"max_iter": 1})
                reason, iterations = self.diagnostic(run, pc)
                self.assertEqual(iterations, 1, "solver ignored solver.linear.max_iter=1")
                self.assertEqual(reason, -3, "expected DIVERGED_MAX_IT")
                self.assertNotEqual(run[0].returncode, 0)
                self.no_success(run[1])

    def test_intermediate_budget_is_honored(self):
        for pc, order in COMBINATIONS:
            with self.subTest(pc=pc, order=order):
                _, (_, default_iterations, _) = self.baseline(pc, order)
                budget = max(2, default_iterations // 2)
                self.assertTrue(1 < budget < default_iterations)
                run = self.runs.run(pc, order, "max-intermediate", {"max_iter": budget})
                reason, iterations = self.diagnostic(run, pc)
                self.assertLessEqual(iterations, budget, "solver ignored intermediate max_iter")
                self.assertLess(reason, 0)
                self.assertNotEqual(run[0].returncode, 0)
                self.no_success(run[1])

    def test_loose_rtol_reduces_iterations(self):
        for pc, order in COMBINATIONS:
            with self.subTest(pc=pc, order=order):
                _, (_, default_iterations, _) = self.baseline(pc, order)
                # M3's brief correction keeps the loose stop inside the unchanged R5 gate.
                run = self.runs.run(pc, order, "rtol-loose", {"rtol": 1e-9})
                _, iterations, _ = self.success(run, pc, order)
                self.assertLess(iterations, default_iterations,
                                "solver ignored solver.linear.rtol=1e-9")

    def test_strict_rtol_improves_true_residual(self):
        for pc, order in COMBINATIONS:
            with self.subTest(pc=pc, order=order):
                _, (_, default_iterations, default_relative) = self.baseline(pc, order)
                run = self.runs.run(pc, order, "rtol-strict", {"rtol": 1e-14},
                                    options="-vem_ksp_monitor_true_residual")
                if run[0].returncode:
                    if "vem/solver: true residual failed multiplicative R5 gate" in run[0].stderr:
                        # R5 returns before the solver diagnostic or VEM_LINEAR event.
                        # Use the final PETSc monitor sample as the available evidence.
                        records = TRUE_RESIDUAL.findall(run[0].stdout)
                        self.assertTrue(records, run[0].stdout + run[0].stderr)
                        iteration, residual, relative = records[-1]
                        iterations = int(iteration)
                        residual, relative = float(residual), float(relative)
                        self.assertTrue(math.isfinite(residual) and residual >= 0, records[-1])
                        self.assertTrue(math.isfinite(relative) and relative >= 0, records[-1])
                        self.assertLessEqual(iterations, 1000)
                        self.assertLessEqual(relative, default_relative)
                        print(f"strict tolerance rejected by R5: iterations={iterations} "
                              f"monitored_relative_residual={relative.hex()}", flush=True)
                    else:
                        reason, iterations = self.diagnostic(run, pc)
                        self.assertEqual(reason, -3, run[0].stderr)
                        self.assertEqual(iterations, 1000)
                        print(f"strict tolerance reached existing limit: reason={reason}", flush=True)
                    self.assertGreaterEqual(iterations, default_iterations)
                    self.no_success(run[1])
                else:
                    _, iterations, relative = self.success(run, pc, order)
                    self.assertGreaterEqual(iterations, default_iterations)
                    self.assertLessEqual(relative, default_relative)

    def test_explicit_defaults_and_independent_omission_are_bitwise_equal(self):
        for pc, order in COMBINATIONS:
            default, (reason, iterations, _) = self.baseline(pc, order)
            for name, controls in (("both-defaults", {"rtol": 1e-11, "max_iter": 1000}),
                                   ("rtol-default", {"rtol": 1e-11}),
                                   ("max-default", {"max_iter": 1000})):
                with self.subTest(pc=pc, order=order, controls=controls):
                    run = self.runs.run(pc, order, name, controls)
                    actual_reason, actual_iterations, _ = self.success(run, pc, order)
                    self.assertEqual((actual_reason, actual_iterations), (reason, iterations))
                    self.assertEqual(snapshot(run[1]), snapshot(default[1]))

    def test_existing_input_and_option_rejections(self):
        invalid = (("rtol-zero", {"rtol": 0}, "invalid value: rtol"),
                   ("rtol-negative", {"rtol": -1}, "invalid value: rtol"),
                   ("max-zero", {"max_iter": 0}, "invalid value: max_iter"),
                   ("max-negative", {"max_iter": -1}, "invalid value: max_iter"),
                   ("max-fraction", {"max_iter": 1.5}, "integer required: max_iter"),
                   ("max-string", {"max_iter": "1"}, "integer required: max_iter"))
        for name, controls, message in invalid:
            with self.subTest(name=name):
                process, output = self.runs.run("gamg", 1, name, controls)
                self.assertNotEqual(process.returncode, 0)
                self.assertIn(message, process.stdout + process.stderr)
                self.no_success(output)
        for name in ("missing-pc", "missing-linear"):
            with self.subTest(name=name):
                case = fixture()[3]
                if name == "missing-pc":
                    del case["solver"]["linear"]["preconditioner"]
                else:
                    del case["solver"]["linear"]
                process, output = self.runs.run("gamg", 1, name, case=case)
                self.assertNotEqual(process.returncode, 0)
                self.assertIn("missing preconditioner for fem_vem.solid",
                              process.stdout + process.stderr)
                self.no_success(output)
        for index, options in enumerate(("-vem_ksp_rtol 1e-3", "-vem_ksp_max_it 1",
                                          "-vem_pc_type jacobi")):
            with self.subTest(options=options):
                process, output = self.runs.run("gamg", 1, f"forbidden-{index}", options=options)
                self.assertNotEqual(process.returncode, 0)
                self.assertIn("diagnostic options may not change KSP/PC",
                              process.stdout + process.stderr)
                self.no_success(output)

    def test_zero_rhs_with_explicit_controls(self):
        for pc, order in COMBINATIONS:
            with self.subTest(pc=pc, order=order):
                case = fixture()[3]
                # At zero absolute temperature the k=1 quadrature average is
                # entry-wise zero, avoiding roundoff in sum(w*T)/sum(w)-T_ref.
                case["loads"][0].update(T_ref=0.0, T_target=0.0)
                case["solver"]["linear"] = {"preconditioner": pc, "rtol": 1e-14, "max_iter": 1}
                run = self.runs.run(pc, order, "zero-rhs", case=case)
                process, output = run
                self.assertEqual(process.returncode, 0, process.stdout + process.stderr)
                self.assertFalse(DIAGNOSTIC.findall(process.stderr), process.stderr)
                self.assertNotIn("vem/solver: diag ", process.stderr)
                record = self.linear_event(output, pc, order)
                self.assertEqual(record["pc_used"], "none")
                self.assertEqual(float(record["rhs_norm"]).hex(), 0.0.hex())
                self.assertEqual(float(record["residual_norm"]).hex(), 0.0.hex())
                fields, _ = snapshot(output)
                for name, (shape, dtype, content) in fields.items():
                    values = np.frombuffer(content, dtype=dtype).reshape(shape)
                    self.assertEqual(np.count_nonzero(values), 0, name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable")
    parser.add_argument("--artifacts", type=Path, help="keep generated inputs and run evidence")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="femvem-case-linear-") as tmp:
        root = args.artifacts or Path(tmp)
        root.mkdir(parents=True, exist_ok=True)
        CaseLinearControls.runs = Runs(args.executable, root)
        suite = unittest.defaultTestLoader.loadTestsFromTestCase(CaseLinearControls)
        result = unittest.TextTestRunner(verbosity=2).run(suite)
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())
