# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 Zhiwei Duan
"""Independent numerical oracles for v-int-gci-calc-reference.

These tests catch lost signs, the wrong mesh ordering, relaxed gates, cancellation
in the reference path, and a runner that silently accepts incomplete execution.
No solver or existing Richardson implementation supplies expected values.
"""
from __future__ import annotations

from decimal import Decimal, localcontext
import importlib
import itertools
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import textwrap
import unittest

ROOT = Path(__file__).resolve().parents[2]
FIELDS = ("R", "p", "f_ext", "gci_fine", "gci_production")


def power_sequence(p, coefficient=1.0, limit=0.0):
    """f(h)=limit+C*h**p, in fine/production/coarse order."""
    return tuple(limit + coefficient * h**p for h in (0.25, 0.5, 1.0))


def decimal_oracle(values, r=Decimal(2)):
    """Test-only direct evaluation; never calls the tool under test."""
    with localcontext() as ctx:
        ctx.prec = 70
        a, b, c = (v if isinstance(v, Decimal) else Decimal.from_float(v)
                   for v in values)
        ratio = (a - b) / (b - c)
        p = (1 / ratio).ln() / r.ln()
        # r**p=(c-b)/(b-a). Reduce algebraically to avoid creating an
        # exp/log rounding residue when the exact extrapolate is zero.
        denominator = (c - b) / (b - a) - 1
        extrapolate = (a * c - b * b) / (a - 2 * b + c)
        return {"R": +ratio, "p": +p,
                "f_ext": +extrapolate,
                "gci_fine": +(Decimal("1.25") * abs((a - b) / a) / denominator)
                if a else None,
                "gci_production": +(Decimal("1.25") * abs((b - c) / b) / denominator)
                if b else None}


def poisson_closed_form(n):
    # The sine mode of -D_h^2 has eigenvalue 4/h^2*sin(pi*h/2)^2.
    # Its forcing has amplitude pi^2, hence at x=1/2 the solution is
    # pi^2/lambda_h = ((pi*h/2)/sin(pi*h/2))^2. This is a derivation,
    # not a golden obtained from the calculator. LeVeque (SIAM, 2007),
    # chapter 2; finer section numbering has not been verified.
    with localcontext() as ctx:
        ctx.prec = 70
        pi = Decimal("3.141592653589793238462643383279502884197169399375105820974944592307816")
        x = pi / (2 * n)
        term = total = x
        for k in range(1, 100):
            term *= -x * x / Decimal((2 * k) * (2 * k + 1))
            previous = total
            total += term
            if total == previous:
                break
        return +(x / total) ** 2


def poisson_thomas(n):
    """Solve (2u_j-u_{j-1}-u_{j+1})=h^2*pi^2*sin(pi*j*h)."""
    diagonal = [2.0] * (n - 1)
    rhs = [(math.pi / n) ** 2 * math.sin(math.pi * j / n)
           for j in range(1, n)]
    for j in range(1, n - 1):
        multiplier = -1.0 / diagonal[j - 1]
        diagonal[j] += multiplier
        rhs[j] -= multiplier * rhs[j - 1]
    solution = [0.0] * (n - 1)
    solution[-1] = rhs[-1] / diagonal[-1]
    for j in range(n - 3, -1, -1):
        solution[j] = (rhs[j] + solution[j + 1]) / diagonal[j]
    return solution[n // 2 - 1]


class GciReferenceTests(unittest.TestCase):
    def run(self, result=None):
        started = time.perf_counter()
        try:
            return super().run(result)
        finally:
            print(f"{self.id()} wall_s={time.perf_counter() - started:.6f}", file=sys.stderr)

    def tool(self, name="gci_reference"):
        path = ROOT / "tools" / "vv" / (name + ".py")
        self.assertTrue(path.is_file(), f"missing acceptance tool: tools/vv/{name}.py")
        return importlib.import_module("tools.vv." + name)

    def relative(self, actual, expected, tolerance=1e-12):
        self.assertIsNotNone(actual)
        self.assertTrue(math.isfinite(float(actual)))
        expected = float(expected)
        if expected == 0.0:
            self.assertLessEqual(abs(float(actual)), tolerance)
        else:
            self.assertLessEqual(abs(float(actual) - expected) / abs(expected), tolerance)

    def fields(self, result):
        self.assertIsInstance(result, dict)
        for field in (*FIELDS, "asymptotic", "reason"):
            self.assertIn(field, result)
        self.assertIs(type(result["asymptotic"]), bool)
        for field in FIELDS:
            if result[field] is not None:
                self.assertTrue(math.isfinite(float(result[field])), (field, result))

    def test_literature(self):
        # Celik et al. (2008), DOI 10.1115/1.2960953, reported example.
        # Constants supplied by the brief (secondary transcription); the ASME
        # primary scan was inaccessible during this TEST-FIRST pass. No
        # unverified equation numbers are claimed here. Assertions always run.
        tool = self.tool()
        result = tool.celik(6.063, 5.972, 5.863,
                            r21=math.sqrt(18000 / 8000), r32=math.sqrt(8000 / 4500))
        self.fields(result)
        self.assertLessEqual(abs(result["p"] - 1.53), 0.005)
        self.assertLessEqual(abs(result["f_ext"] - 6.1685), 5e-5)
        self.assertLessEqual(abs(100 * result["gci_fine"] - 2.2), 0.05)
        self.assertIsNone(result["reason"])
        self.assertGreater(result["iterations"], 0)
        self.assertLessEqual(result["iterations"], 200)

    def test_closed_form_vs_iterative(self):
        tool = self.tool()
        for p, coefficient, limit in itertools.product((1.5, 2.0, 3.0, 3.9),
                                                       (-1.0, 1.0), (0.0, 1.25)):
            values = power_sequence(p, coefficient, limit)
            with self.subTest(p=p, coefficient=coefficient, limit=limit):
                closed = tool.richardson(*values, r=2.0, tau=0.0)
                iterative = tool.celik(*values, r21=2.0, r32=2.0)
                reference = tool.decimal_reference(*values, r=Decimal(2))
                oracle = decimal_oracle(values)
                self.fields(closed)
                self.fields(iterative)
                self.relative(closed["p"], iterative["p"])
                for field in FIELDS:
                    with self.subTest(field=field):
                        if oracle[field] is None:
                            self.assertIsNone(reference[field])
                            self.assertIsNone(closed[field])
                        else:
                            self.assertIsInstance(reference[field], Decimal)
                            # A double converted to Decimal cannot pass this
                            # check: the independent reference retains 50 digits.
                            with localcontext() as ctx:
                                ctx.prec = 70
                                error = abs(reference[field] - oracle[field])
                                self.assertLessEqual(error, Decimal("1e-48") *
                                                     max(Decimal(1), abs(oracle[field])))
                            self.relative(closed[field], oracle[field])

    def test_power_law_mms(self):
        tool = self.tool()
        for p, coefficient, limit in itertools.product((1.5, 2.0, 3.0, 3.9),
                                                       (-1.0, 1.0), (0.0, 1.25)):
            values = power_sequence(p, coefficient, limit)
            a, b, c = values
            with self.subTest(p=p, coefficient=coefficient, limit=limit):
                result = tool.richardson(*values)
                self.fields(result)
                self.assertLessEqual(abs(result["p"] - p), 1e-12 * max(1.0, abs(p)))
                self.assertLessEqual(abs(result["f_ext"] - limit),
                                     1e-12 * max(1.0, abs(limit)))
                self.relative(result["gci_fine"], 1.25 * abs((a - b) / a) / (2**p - 1))
                self.relative(result["gci_production"],
                              1.25 * abs((b - c) / b) / (2**p - 1))
                self.assertTrue(result["asymptotic"])
                self.assertIsNone(result["reason"])
        hand = tool.richardson(1.0, 0.0, -4.0)
        for field, expected in (("R", 0.25), ("p", 2.0), ("f_ext", 4 / 3),
                                ("gci_fine", 5 / 12)):
            self.relative(hand[field], expected)
        self.assertIsNone(hand["gci_production"])
        # No reason string for zero f2 is invented: section 12.2 only fixes
        # the null production GCI. zero_fine_value is separately frozen.

    def test_poisson_mms(self):
        exact = tuple(poisson_closed_form(n) for n in (64, 32, 16))
        for n, value in zip((64, 32, 16), exact):
            with self.subTest(n=n):
                self.relative(poisson_thomas(n), value)
        tool = self.tool()
        result = tool.richardson(*(float(value) for value in exact))
        expected = decimal_oracle(exact)
        self.relative(result["p"], expected["p"])
        self.assertLessEqual(abs(result["p"] - 2.0), 0.01)
        a = float(exact[0])
        self.assertLessEqual(abs(a - 1.0), result["gci_fine"] * abs(a))

    def test_p_gates(self):
        from tests.vv.test_error_report_check import make_sidecar
        checker = self.tool("check_error_report")
        for p, verdict in ((2.0, "PASS"), (1.999, "FAIL"), (3.9, "PASS"),
                           (4.0, "PASS"), (4.1, "FAIL")):
            with self.subTest(p=p):
                obj = make_sidecar(p=p, limit=0.0)
                # Deliberately claim asymptotic even above 4: the independent
                # full gate must diagnose this itself, rather than trust it.
                result = checker.check_sidecar(obj, obj["quantities"][0]["f2"])
                self.assertEqual(result["verdict"], verdict)
                if p > 4:
                    self.assertIs(result["asymptotic"], False)

    def test_failure_branches(self):
        tool = self.tool()
        cases = [((1., 2., 1.), {}, "oscillatory"),
                 ((1., 2., 3.), {}, "divergent"),
                 ((1., 3., 4.), {}, "divergent"),
                 ((1., 1., 2.), {}, "zero_difference"),
                 ((1., 2., 2.), {}, "undefined_ratio")]
        for value in (math.nan, math.inf, -math.inf):
            for index in range(3):
                values = [1., 4., 16.]
                values[index] = value
                cases.append((tuple(values), {}, "nonfinite_input"))
            cases.append(((1., 4., 16.), {"r": value}, "invalid_refinement_ratio"))
        for ratio in (-2., 0., 1.):
            cases.append(((1., 4., 16.), {"r": ratio}, "invalid_refinement_ratio"))
        # Invalid input/ratio precede indistinguishable, which precedes zeros.
        cases.extend([((math.nan, 1., 1.), {"r": 1., "tau": 1.}, "nonfinite_input"),
                      ((1., 1., 1.), {"r": 1., "tau": 1.}, "invalid_refinement_ratio"),
                      ((1., 1., 2.), {"tau": 0.01}, "indistinguishable"),
                      ((1., 2., 2.), {"tau": 0.01}, "indistinguishable")])
        for values, kwargs, reason in cases:
            with self.subTest(values=values, kwargs=kwargs, reason=reason):
                result = tool.richardson(*values, **kwargs)
                self.fields(result)
                self.assertEqual(result["reason"], reason)
                self.assertIs(result["asymptotic"], False)
                if reason == "oscillatory":
                    self.relative(result["R"], -1.0)
                    self.assertIsNone(result["p"])
                elif reason == "divergent":
                    expected_r = (values[0] - values[1]) / (values[1] - values[2])
                    self.relative(result["R"], expected_r)
                    self.relative(result["p"], math.log(1 / expected_r) / math.log(2))
                elif reason == "zero_difference":
                    self.relative(result["R"], 0.0)
                    self.assertIsNone(result["p"])
                elif reason == "undefined_ratio":
                    self.assertIsNone(result["R"])
                    self.assertIsNone(result["p"])
                for field in ("f_ext", "gci_fine", "gci_production"):
                    self.assertIsNone(result[field])
        zero = tool.richardson(0., 1., 5.)
        self.fields(zero)
        self.assertEqual(zero["reason"], "zero_fine_value")
        self.assertTrue(zero["asymptotic"])
        for field, expected in (("R", 0.25), ("p", 2.), ("f_ext", -1 / 3),
                                ("gci_production", 5 / 3)):
            self.relative(zero[field], expected)
        self.assertIsNone(zero["gci_fine"])
        # All values and both thresholds are exact binary rationals.
        # tau=1/80 gives 10*tau*|f1|=1/8 exactly. Below/equal/above
        # perturb the *difference*, avoiding nextafter lost in subtraction.
        threshold = 0.125
        step = 2.0**-48
        for index, delta in itertools.product((0, 1), (-step, 0., step)):
            difference = threshold + delta
            values = ((1., 1. + difference, 1. + 5 * difference)
                      if index == 0 else (1., 1.25, 1.25 + difference))
            with self.subTest(adjacent_difference=index, delta=delta):
                result = tool.richardson(*values, tau=1 / 80)
                self.fields(result)
                if delta <= 0:
                    self.assertEqual(result["reason"], "indistinguishable")
                    self.assertIsNone(result["f_ext"])
                else:
                    self.assertNotEqual(result["reason"], "indistinguishable")
        failed_iteration = tool.celik(6.063, 5.972, 5.863, r21=1.5,
                                      r32=4 / 3, max_iter=1)
        self.assertEqual(failed_iteration["reason"], "p_iteration_not_converged")
        self.assertIsNone(failed_iteration["f_ext"])
        self.assertIsNone(failed_iteration["gci_fine"])
        # I14 retains R/p whenever defined, even if resolution is inadequate.
        with self.subTest(diagnostic="unresolved retains defined fields"):
            unresolved = tool.richardson(1., 4., 16., tau=0.3)
            self.assertEqual(unresolved["reason"], "indistinguishable")
            self.relative(unresolved["R"], 0.25)
            self.relative(unresolved["p"], 2.0)
            self.assertIsNone(unresolved["f_ext"])
        # R=1 has p=0 and is divergent; no fixed-point 0/0 is needed.
        with self.subTest(diagnostic="Celik R=1"):
            divergent = tool.celik(1., 2., 3., r21=2., r32=2.)
            self.assertEqual(divergent["reason"], "divergent")
            self.relative(divergent["R"], 1.0)
            self.relative(divergent["p"], 0.0)
            self.assertIsNone(divergent["f_ext"])
        # Finite inputs whose subtraction overflows must never emit infinity.
        huge = tool.richardson(1e308, -1e308, -1.5e308)
        self.fields(huge)
        self.assertIsNotNone(huge["reason"])
        self.assertIsNone(huge["gci_fine"])

    def test_strict_runner(self):
        runner = ROOT / "tools/vv/run_unittest_strict.py"
        self.assertTrue(runner.is_file(), "missing strict unittest runner")
        # Synthetic child tests are data for the runner; none are discovered
        # in this suite. No acceptance test is decorated to skip or xfail.
        source = textwrap.dedent('''\
            import unittest
            class Probe(unittest.TestCase):
                def test_ok(self): self.assertTrue(True)
                @unittest.skip("synthetic skipped child")
                def test_skip(self): pass
                @unittest.expectedFailure
                def test_expected(self): self.fail("synthetic expected failure")
                @unittest.expectedFailure
                def test_unexpected(self): self.assertTrue(True)
                def test_fail(self): self.fail("synthetic assertion")
                def test_error(self): raise RuntimeError("synthetic exception")
            ''')
        with tempfile.TemporaryDirectory() as directory:
            Path(directory, "gci_runner_probe.py").write_text(source, encoding="utf-8")
            env = dict(os.environ)
            env["PYTHONPATH"] = os.pathsep.join((directory, str(ROOT), env.get("PYTHONPATH", "")))
            probes = [("success", 1, ["test_ok"], True),
                      ("skip", 1, ["test_skip"], False),
                      ("expected failure", 1, ["test_expected"], False),
                      ("unexpected success", 1, ["test_unexpected"], False),
                      ("failure", 1, ["test_fail"], False),
                      ("error", 1, ["test_error"], False),
                      ("wrong count", 2, ["test_ok"], False),
                      ("duplicate ID", 2, ["test_ok", "test_ok"], False),
                      ("load failure", 1, ["test_missing"], False),
                      ("no IDs", 0, [], False)]
            for label, count, methods, success in probes:
                with self.subTest(label=label):
                    ids = ["gci_runner_probe.Probe." + method for method in methods]
                    proc = subprocess.run([sys.executable, str(runner), "--expect", str(count), *ids],
                                          cwd=directory, env=env, capture_output=True, text=True,
                                          timeout=10)
                    output = proc.stdout + proc.stderr
                    if success:
                        self.assertEqual(proc.returncode, 0, output)
                        self.assertRegex(output, r"wall_s[\s=:]+[0-9.]+")
                        self.assertIn("test_ok", output)
                    else:
                        self.assertNotEqual(proc.returncode, 0,
                                            f"strict runner accepted {label}:\n{output}")


if __name__ == "__main__":
    unittest.main()
