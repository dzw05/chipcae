# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 Zhiwei Duan
"""Synthetic sidecars and observable CLI gates, independent of all solvers."""
from __future__ import annotations

import copy
import itertools
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[2]
CHECKER = ROOT / "tools/vv/check_error_report.py"


def make_sidecar(p=3.0, coarse=4, coefficient=1.0, limit=1.25):
    """Analytic f(h)=limit+C*h**p at h=1/4,1/2,1; NOT tool output."""
    a, b, c = (limit + coefficient * h**p for h in (0.25, 0.5, 1.0))
    return {
        "schema": "chipcae.thickness-convergence/1.0",
        "kind": "postprocessed_extrapolation", "direction": "thickness",
        "rtol": 1e-12,
        "method": "three-level Richardson extrapolation, constant refinement ratio (Roache 1998 ch.5; Celik et al. 2008)",
        "levels": [{"index": index, "kz_min": coarse * 2**index,
                    "layer_kz": [coarse * 2**index, coarse * 2**index],
                    "floor_accepted": False, "true_rel_residual": 0.0}
                   for index in range(3)],
        "production_level": 1,
        "quantities": [{"name": "warpage_pv", "unit": "m",
                        "kz": {"f1": 4 * coarse, "f2": 2 * coarse, "f3": coarse},
                        "f1": a, "f2": b, "f3": c, "r": 2.0,
                        "R": 2.0**-p, "p": p, "asymptotic": True,
                        "f_ext": limit,
                        "gci_fine": 1.25 * abs((a - b) / a) / (2**p - 1)
                        if a else None,
                        "gci_production": 1.25 * abs((b - c) / b) / (2**p - 1)
                        if b else None, "reason": None}],
    }


def assign(obj, path, value):
    for part in path[:-1]:
        obj = obj[part]
    obj[path[-1]] = value


def reject_json_constant(value):
    raise ValueError("non-JSON constant: " + value)


class ErrorReportTests(unittest.TestCase):
    def run(self, result=None):
        started = time.perf_counter()
        try:
            return super().run(result)
        finally:
            print(f"{self.id()} wall_s={time.perf_counter() - started:.6f}", file=sys.stderr)

    def cli(self, args, expected, reason=None):
        self.assertTrue(CHECKER.is_file(),
                        "missing acceptance tool: tools/vv/check_error_report.py")
        proc = subprocess.run([sys.executable, str(CHECKER), *map(str, args)], cwd=ROOT,
                              capture_output=True, text=True, timeout=10)
        self.assertEqual(proc.returncode, expected, proc.stdout + proc.stderr)
        try:
            result = json.loads(proc.stdout, parse_constant=reject_json_constant)
        except (ValueError, TypeError) as error:
            self.fail(f"stdout must be exactly one legal JSON object: {error}; {proc.stdout!r}")
        self.assertIsInstance(result, dict)
        self.assertEqual(result.get("verdict"), "PASS" if expected == 0 else "FAIL")
        self.assertIn("reason", result)
        if expected:
            self.assertIsNotNone(result["reason"])
        if reason is not None:
            self.assertEqual(result["reason"], reason)
        self.finite_output(result)
        return result

    def finite_output(self, value):
        if isinstance(value, float):
            self.assertTrue(math.isfinite(value), value)
        elif isinstance(value, dict):
            for item in value.values():
                self.finite_output(item)
        elif isinstance(value, list):
            for item in value:
                self.finite_output(item)

    def sidecar(self, obj, expected=1, *, summary=None, extra=(), reason=None):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory, "thickness_convergence.json")
            # 1e999 is a syntactically valid JSON number that overflows double;
            # this isolates semantic rejection from invalid JSON syntax.
            wire = json.dumps(obj).replace("-Infinity", "-1e999").replace("Infinity", "1e999")
            path.write_text(wire, encoding="utf-8")
            if summary is None:
                summary = obj["quantities"][0]["f2"]
            return self.cli(["--sidecar", path, "--summary-warpage", repr(summary), *extra],
                            expected, reason)

    def test_residual_multiplicative(self):
        def invoke(x=0.125, y=1.0, tolerance=0.125, iterations=4, reason="CONVERGED",
                   expected=0):
            return self.cli(["--residual", f"--true-residual-norm={x}", f"--rhs-norm={y}",
                             f"--rtol={tolerance}", f"--iterations={iterations}",
                             f"--reason={reason}"], expected)

        # Boundary, immediate neighbour, zero RHS, and integer/string reasons.
        for reason in (1, "CONVERGED"):
            with self.subTest(reason=reason):
                invoke(reason=reason)
                invoke(x=math.nextafter(0.125, math.inf), reason=reason, expected=1)
                invoke(x=0.0, y=0.0, reason=reason)
                invoke(x=math.nextafter(0.0, math.inf), y=0.0, reason=reason, expected=1)
        # Product underflows to zero; a positive residual must fail.
        invoke(x=math.ulp(0.0), y=0.5, tolerance=math.ulp(0.0), expected=1)
        # y*rtol is a subnormal boundary and must still be accepted exactly.
        invoke(x=1e-310 * 0.125, y=1e-310, tolerance=0.125)
        for x, y, tolerance, iterations in [
            (-1., 1., 0.1, 4), (0., -1., 0.1, 4), (0., 1., 0., 4),
            (0., 1., -0.1, 4), (0., 1., 0.1, -1),
        ]:
            with self.subTest(x=x, y=y, tolerance=tolerance, iterations=iterations):
                invoke(x, y, tolerance, iterations, expected=1)
        for field, value in itertools.product(("x", "y", "tolerance"),
                                               ("nan", "inf", "-inf")):
            with self.subTest(field=field, value=value):
                invoke(**{field: value, "expected": 1})
        required = ["--residual", "--true-residual-norm", "0", "--rhs-norm", "1",
                    "--rtol", "0.1", "--iterations", "4", "--reason", "CONVERGED"]
        # CLI omissions are required-argument errors (2), never semantic PASS.
        for flag in ("--true-residual-norm", "--rhs-norm", "--rtol", "--iterations", "--reason"):
            with self.subTest(missing=flag):
                args = list(required)
                index = args.index(flag)
                del args[index:index + 2]
                self.cli(args, 2)
        self.cli(["--residual", "--true-residual-norm", "oops", "--rhs-norm", "1",
                  "--rtol", "0.1", "--iterations", "4", "--reason", "1"], 2)
        self.cli(["--residual", "--true-residual-norm", "0", "--rhs-norm", "1",
                  "--rtol", "0.1", "--iterations", "0.5", "--reason", "1"], 2)

    def test_sidecar_matrix(self):
        self.assertTrue(CHECKER.is_file(),
                        "missing acceptance tool: tools/vv/check_error_report.py")
        for p, coarse in itertools.product((2.0, 3.0, 3.9), (4, 6)):
            with self.subTest(valid_p=p, coarse=coarse):
                self.sidecar(make_sidecar(p=p, coarse=coarse), 0)
        self.sidecar(make_sidecar(coefficient=-1.0, limit=0.0), 0)
        self.sidecar(make_sidecar(), 0, extra=("--grading", "1"))
        zero_fine = make_sidecar(p=2.0, limit=-0.0625)
        zero_fine["quantities"][0]["reason"] = "zero_fine_value"
        self.sidecar(zero_fine, 0)
        # Non-identical per-layer counts are legal when every layer doubles.
        varied = make_sidecar()
        for level in varied["levels"]:
            level["layer_kz"][1] = 6 * 2**level["index"]
        self.sidecar(varied, 0)
        # Additional quantities are allowed; warpage_pv must be selected by name.
        optional = make_sidecar()
        other = copy.deepcopy(optional["quantities"][0])
        other["name"] = "U_mag_max"
        optional["quantities"].insert(0, other)
        self.sidecar(optional, 0)

        q = ("quantities", 0)
        mutations = [
            ("wrong schema", ("schema",), "chipcae.thickness-convergence/0.9"),
            ("wrong kind", ("kind",), "raw_solution"),
            ("wrong direction", ("direction",), "in_plane"),
            ("non-string method", ("method",), 3),
            ("wrong unit", q + ("unit",), "MPa"),
            ("missing quantity name", q + ("name",), "U_mag_max"),
            ("case-sensitive name", q + ("name",), "Warpage_PV"),
            ("null p", q + ("p",), None),
            ("nonfinite p", q + ("p",), math.inf),
            ("nan string p", q + ("p",), "NaN"),
            ("negative p", q + ("p",), -3.0),
            ("declared p low", q + ("p",), 1.999),
            ("declared p high", q + ("p",), 4.1),
            ("non-asymptotic", q + ("asymptotic",), False),
            ("non-bool asymptotic", q + ("asymptotic",), 1),
            ("wrong p", q + ("p",), 3.001),
            ("wrong R", q + ("R",), 0.126),
            ("negative R", q + ("R",), -0.125),
            ("zero R", q + ("R",), 0.0),
            ("one R", q + ("R",), 1.0),
            ("nonfinite R", q + ("R",), math.inf),
            ("nonconstant ratio", q + ("r",), 1.5),
            ("wrong quantity kz", q + ("kz", "f1"), 8),
            ("wrong production", ("production_level",), 0),
            ("fractional production", ("production_level",), 1.5),
            ("wrong index", ("levels", 1, "index"), 0),
            ("wrong kz minimum", ("levels", 1, "kz_min"), 7),
            ("broken layer ratio", ("levels", 1, "layer_kz", 1), 9),
            ("fractional cell count", ("levels", 0, "layer_kz", 0), 4.5),
            ("empty layer list", ("levels", 0, "layer_kz"), []),
            ("different layer count", ("levels", 1, "layer_kz"), [8]),
            ("empty quantities", ("quantities",), []),
            ("missing levels", ("levels",), []),
            ("only two levels", ("levels",), make_sidecar()["levels"][:2]),
            ("four levels", ("levels",), make_sidecar()["levels"] + [make_sidecar()["levels"][2]]),
            ("null quantities", ("quantities",), None),
            ("null levels", ("levels",), None),
            ("non-object quantity", ("quantities",), [None]),
            ("non-object level", ("levels", 0), None),
            ("null rtol", ("rtol",), None),
            ("null input", q + ("f2",), None),
            ("negative rtol", ("rtol",), -1e-12),
            ("nonfinite rtol", ("rtol",), math.inf),
            ("negative residual", ("levels", 2, "true_rel_residual"), -1e-12),
            ("nonfinite residual", ("levels", 0, "true_rel_residual"), math.inf),
            ("nonfinite input", q + ("f3",), math.inf),
            ("string input", q + ("f1",), "1.265625"),
            ("invalid floor flag", ("levels", 1, "floor_accepted"), 1),
        ]
        for field in ("f_ext", "gci_fine", "gci_production"):
            for value in (None, math.inf, "unknown", True):
                mutations.append((f"invalid {field} {value}", q + (field,), value))
        for path in [q + (key,) for key in ("f1", "f2", "f3", "r", "R", "p")]:
            mutations.append(("boolean quantity number", path, True))
        for path in (("rtol",), ("production_level",), ("levels", 0, "index"),
                     ("levels", 0, "kz_min"), ("levels", 0, "layer_kz", 0),
                     ("levels", 0, "true_rel_residual"), q + ("kz", "f1")):
            mutations.append(("boolean numeric field", path, True))
        for label, path, value in mutations:
            with self.subTest(mutation=label, path=path):
                obj = make_sidecar()
                assign(obj, path, value)
                self.sidecar(obj, summary=1.375)
        duplicate = make_sidecar()
        duplicate["quantities"].append(copy.deepcopy(duplicate["quantities"][0]))
        self.sidecar(duplicate)
        self.sidecar(make_sidecar(coarse=2))
        reversed_levels = make_sidecar()
        reversed_levels["levels"].reverse()
        self.sidecar(reversed_levels)

        # Required fields are checked for presence separately from nullability.
        required_paths = [(key,) for key in ("schema", "kind", "direction", "rtol", "method",
                                             "levels", "production_level", "quantities")]
        required_paths += [q + (key,) for key in
                           ("name", "unit", "kz", "f1", "f2", "f3", "r", "R", "p",
                            "f_ext", "gci_fine", "gci_production", "asymptotic", "reason")]
        required_paths += [q + ("kz", key) for key in ("f1", "f2", "f3")]
        required_paths += [("levels", level, key) for level in range(3) for key in
                           ("index", "kz_min", "layer_kz", "floor_accepted", "true_rel_residual")]
        for path in required_paths:
            with self.subTest(missing_field=path):
                obj = make_sidecar()
                parent = obj
                for key in path[:-1]:
                    parent = parent[key]
                del parent[path[-1]]
                self.sidecar(obj, summary=1.375)
        for obj in ([], None, 1, "sidecar"):
            with self.subTest(root=obj):
                self.sidecar(obj, summary=1.375)

        # Both declaration and recomputation must satisfy hard gates even
        # inside the 1e-12 agreement tolerance. No clamping at a boundary.
        for actual, declared in ((1.9999999999995, 2.0), (4.0000000000005, 4.0)):
            with self.subTest(recomputed_p=actual):
                obj = make_sidecar(p=actual, limit=0.0)
                obj["quantities"][0]["p"] = declared
                self.sidecar(obj)
        cross_r = make_sidecar()
        cross_r["quantities"][0].update(f1=1.0, f2=2.0, f3=3.0,
                                        R=math.nextafter(1.0, 0.0), p=2.0)
        self.sidecar(cross_r)
        # A valid recomputed value must not rescue an invalid declaration.
        for actual, declared in ((2.0, 1.9999999999995), (4.0, 4.0000000000005)):
            obj = make_sidecar(p=actual, limit=0.0)
            obj["quantities"][0]["p"] = declared
            self.sidecar(obj)
        obj = make_sidecar()
        middle = obj["quantities"][0]["f2"]
        self.sidecar(obj, summary=math.nextafter(middle, math.inf))

        # tau is max(top-level rtol, all three residuals), no CLI override.
        # For p=2, limit=0: f1=1/16, d21=3/16, tau=0.3 => exact equality.
        for level in range(3):
            with self.subTest(tau_source=level):
                obj = make_sidecar(p=2.0, limit=0.0)
                obj["levels"][level]["true_rel_residual"] = 0.3
                self.sidecar(obj, reason="indistinguishable")
        indistinguishable = make_sidecar(p=2.0, limit=0.0)
        indistinguishable["rtol"] = 0.3
        self.sidecar(indistinguishable, reason="indistinguishable")
        self.sidecar(indistinguishable, extra=("--rtol", "1e-30"), expected=2)
        self.sidecar(indistinguishable, extra=("--grading", "2"), reason="nonuniform_grading")
        self.sidecar(make_sidecar(), extra=("--grading", "2"), reason="nonuniform_grading")
        self.sidecar(make_sidecar(), extra=("--grading", "nan"))
        self.sidecar(make_sidecar(), extra=("--summary-warpage", "nan"))
        # Negative f1 is legal (absolute GCI normalization). f1/f2 zero
        # nullability is tested in the raw calculator; missing fields still fail.

        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory, "thickness_convergence.json")
            self.cli(["--sidecar", path, "--summary-warpage", "1"], 2, "SIDECAR_MISSING")
            for payload in ("", " ", "{", "{} {}"):
                with self.subTest(input_file=payload):
                    path.write_text(payload, encoding="utf-8")
                    self.cli(["--sidecar", path, "--summary-warpage", "1"], 2)
            path.write_text(json.dumps(make_sidecar()), encoding="utf-8")
            self.cli(["--sidecar", path], 2)
            self.cli(["--sidecar", path, "--summary-warpage", "1.375", "--residual"], 2)
            self.cli([], 2)


if __name__ == "__main__":
    unittest.main()
