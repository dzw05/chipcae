# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 Zhiwei Duan
"""Independent Richardson/GCI reference, fine/production/coarse input order.

Raw diagnostics do not impose the full sidecar gate 2 <= p <= 4. Fs=1.25.
Sources: PRODUCT-ROUTE section 4.10; I14 section 12.2; Celik et al. (2008),
doi:10.1115/1.2960953. No unverified original equation numbers are assumed.
"""
import argparse
from decimal import Decimal, DecimalException, localcontext
from fractions import Fraction
import itertools
import json
import math

FIELDS = ("R", "p", "f_ext", "gci_fine", "gci_production")


def _empty(reason):
    return dict.fromkeys(FIELDS) | {"asymptotic": False, "reason": reason}


def _finite(value):
    try:
        return type(value) in (int, float) and math.isfinite(value)
    except OverflowError:
        return False


def _extrapolate(a, b, c):
    # Exact rational evaluation of binary inputs protects cancellation in
    # a*c-b*b, including exact zeros. Round only the result to binary64.
    # This precision guard is independent of the Decimal reference below.
    a, b, c = map(Fraction, (a, b, c))
    return float((a * c - b * b) / (a - 2 * b + c))


def richardson(f1, f2, f3, *, r=2.0, tau=0.0):
    """Constant-r formulas with finite values or None on every exit.

    tau=0 exposes raw zero branches; tau>0 checks indistinguishable first.
    f1=0 preserves R/p/extrapolate and leaves the fine GCI undefined.
    """
    result = _empty(None)
    if not all(map(_finite, (f1, f2, f3))):
        return _empty("nonfinite_input")
    if not _finite(r) or r <= 1:
        return _empty("invalid_refinement_ratio")
    if not _finite(tau) or tau < 0:
        return _empty("invalid_tolerance")
    a, b, c = map(float, (f1, f2, f3))
    d21, d32 = a - b, b - c
    if not all(map(math.isfinite, (d21, d32))):
        return _empty("numerical_overflow")
    if tau > 0 and min(abs(d21), abs(d32)) <= 10 * tau * abs(a):
        raw = richardson(a, b, c, r=r, tau=0.0)
        return _empty("indistinguishable") | {"R": raw["R"], "p": raw["p"]}
    if d32 == 0:
        return _empty("undefined_ratio")
    ratio = d21 / d32
    if not math.isfinite(ratio) or (ratio == 0 and d21 != 0):
        return _empty("numerical_overflow")
    result["R"] = ratio
    if d21 == 0:
        result["reason"] = "zero_difference"
        return result
    if ratio < 0:
        result["reason"] = "oscillatory"
        return result
    try:
        result["p"] = -math.log(ratio) / math.log(r)
        if not math.isfinite(result["p"]):
            return _empty("numerical_overflow")
        if ratio >= 1:
            result["reason"] = "divergent"
            return result
        # Algebraically r**p=d32/d21; avoid exp(log()) roundoff.
        denominator = d32 / d21 - 1
        result["f_ext"] = _extrapolate(a, b, c)
        result["gci_fine"] = 1.25 * abs(d21 / a) / denominator if a else None
        result["gci_production"] = 1.25 * abs(d32 / b) / denominator if b else None
        if not math.isfinite(denominator) or any(
                result[key] is not None and not math.isfinite(result[key]) for key in FIELDS):
            return _empty("numerical_overflow")
    except (ArithmeticError, ValueError):
        return _empty("numerical_overflow")
    result["asymptotic"] = True
    result["reason"] = "zero_fine_value" if a == 0 else None
    # I14 fixes nullability but does not name a zero-production-value reason.
    return result


def celik(f1, f2, f3, *, r21, r32, max_iter=200):
    """Celik fixed-point apparent order for unequal refinement ratios."""
    result = _empty(None) | {"iterations": 0}
    if not all(map(_finite, (f1, f2, f3))):
        result["reason"] = "nonfinite_input"
        return result
    if not all(_finite(r) and r > 1 for r in (r21, r32)):
        result["reason"] = "invalid_refinement_ratio"
        return result
    if type(max_iter) is not int or not 1 <= max_iter <= 200:
        result["reason"] = "p_iteration_not_converged"
        return result
    e21, e32 = f2 - f1, f3 - f2
    if not all(map(math.isfinite, (e21, e32))):
        result["reason"] = "numerical_overflow"
        return result
    if e21 == 0 or e32 == 0:
        return richardson(f1, f2, f3, r=r21) | {"iterations": 0}
    try:
        ratio = e21 / e32
        if not math.isfinite(ratio) or ratio == 0:
            raise ValueError("unrepresentable ratio")
        result["R"] = ratio
        if ratio < 0:
            result["reason"] = "oscillatory"
            return result
        if ratio >= 1:
            result["p"] = -math.log(ratio) / math.log(r21)
            result["reason"] = "divergent"
            return result
        logarithm = -math.log(ratio)
        p = abs(logarithm) / math.log(r21)
        for iteration in range(1, max_iter + 1):
            # s=sign(e32/e21)=+1 after the oscillatory branch.
            q = math.log((r21**p - 1) / (r32**p - 1))
            next_p = abs(logarithm + q) / math.log(r21)
            result["iterations"] = iteration
            if not math.isfinite(next_p):
                raise ValueError("nonfinite iterate")
            converged = abs(next_p - p) <= 1e-14 * max(1.0, abs(p))
            p = next_p
            if converged:
                break
        else:
            result["reason"] = "p_iteration_not_converged"
            return result
        result["p"] = p
        result["f_ext"] = (_extrapolate(f1, f2, f3) if r21 == r32 else
                           f1 + (f1 - f2) / (r21**p - 1))
        result["gci_fine"] = 1.25 * abs(e21 / f1) / (r21**p - 1) if f1 else None
        result["gci_production"] = 1.25 * abs(e32 / f2) / (r32**p - 1) if f2 else None
        if any(result[key] is not None and not math.isfinite(result[key]) for key in FIELDS):
            raise ValueError("nonfinite result")
    except (ArithmeticError, ValueError):
        return _empty("numerical_overflow") | {"iterations": result["iterations"]}
    result["asymptotic"] = True
    result["reason"] = "zero_fine_value" if f1 == 0 else None
    return result


def decimal_reference(f1, f2, f3, *, r=Decimal(2)):
    """Independent 80-digit direct evaluation, with no binary64 path calls.

    Float inputs mean their exact binary values; Decimal inputs retain their
    full supplied precision. Invalid or undefined results fail explicitly.
    """
    result = _empty(None)
    with localcontext() as ctx:
        ctx.prec = 80
        try:
            a, b, c = (Decimal(value) for value in (f1, f2, f3))
            refinement = Decimal(r)
            if not all(value.is_finite() for value in (a, b, c)):
                return _empty("nonfinite_input")
            if not refinement.is_finite() or refinement <= 1:
                return _empty("invalid_refinement_ratio")
            if b == c:
                return _empty("undefined_ratio")
            ratio = (a - b) / (b - c)
            result["R"] = +ratio
            if a == b:
                result["reason"] = "zero_difference"
                return result
            if ratio < 0:
                result["reason"] = "oscillatory"
                return result
            result["p"] = +((1 / ratio).ln() / refinement.ln())
            if ratio >= 1:
                result["reason"] = "divergent"
                return result
            divisor = (c - b) / (b - a) - 1
            result["f_ext"] = +((a * c - b * b) / (a - 2 * b + c))
            result["gci_fine"] = +(Decimal("1.25") * abs((a - b) / a) / divisor) if a else None
            result["gci_production"] = +(Decimal("1.25") * abs((b - c) / b) / divisor) if b else None
        except (DecimalException, ValueError, TypeError):
            return _empty("nonfinite_input")
    result["asymptotic"] = True
    result["reason"] = "zero_fine_value" if a == 0 else None
    return result


def poisson_closed_form(n):
    """80-digit sine eigenmode midpoint of the centered Poisson difference."""
    if type(n) is not int or n < 2 or n % 2:
        raise ValueError("n must be an even integer >= 2")
    with localcontext() as ctx:
        ctx.prec = 80
        pi = Decimal("3.1415926535897932384626433832795028841971693993751058209749445923078164062862089986280348253421170679")
        x = pi / (2 * n)
        term = total = x
        for k in range(1, 200):
            term *= -x * x / ((2 * k) * (2 * k + 1))
            updated = total + term
            if updated == total:
                return +(x / total) ** 2
            total = updated
    raise ArithmeticError("Taylor sine did not converge")


def selftest():
    """Print calculated values, independent expectations and differences."""
    failed = False

    def report(case, source, result, expected, tolerances):
        nonlocal failed
        delta = {key: result[key] - float(value) for key, value in expected.items()}
        passed = all(abs(delta[key]) <= tolerances[key] for key in expected)
        failed |= not passed
        print(json.dumps({"case": case, "source": source, "calculated": result,
                          "expected": {k: float(v) for k, v in expected.items()},
                          "delta": delta, "tolerance": tolerances,
                          "verdict": "PASS" if passed else "FAIL"}, allow_nan=False))

    report("Celik Table 1 column 1", "doi:10.1115/1.2960953; secondary transcription, primary unavailable",
           celik(6.063, 5.972, 5.863, r21=1.5, r32=4 / 3),
           {"p": 1.53, "f_ext": 6.1685, "gci_fine": 0.022},
           {"p": 0.005, "f_ext": 5e-5, "gci_fine": 0.0005})
    for p, coefficient, limit in itertools.product((1.5, 2., 3., 3.9), (-1., 1.), (0., 1.25)):
        a, b, c = values = tuple(limit + coefficient * h**p for h in (0.25, 0.5, 1.0))
        expected = {"p": p, "f_ext": limit,
                    "gci_fine": 1.25 * abs((a - b) / a) / (2**p - 1),
                    "gci_production": 1.25 * abs((b - c) / b) / (2**p - 1)}
        report(f"power p={p}, C={coefficient}, limit={limit}", "analytic f(h)=limit+C*h**p",
               richardson(*values), expected,
               {k: 1e-12 * max(1., abs(v)) for k, v in expected.items()})
    values = tuple(poisson_closed_form(n) for n in (64, 32, 16))
    reference = decimal_reference(*values)
    report("Poisson midpoint", "sine eigenmode: ((pi*h/2)/sin(pi*h/2))**2; 80-digit Decimal",
           richardson(*map(float, values)), {k: reference[k] for k in FIELDS},
           {k: 1e-12 * abs(float(reference[k])) for k in FIELDS})
    return int(failed)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--selftest", action="store_true", required=True)
    parser.parse_args()
    raise SystemExit(selftest())
