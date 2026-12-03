# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 Zhiwei Duan
"""Check an I14 thickness sidecar or the multiplicative true-residual gate.

Pure checks return verdict/reason dictionaries. The CLI emits exactly one JSON
object, with exit 0 for PASS, 1 for semantic failure and 2 for input errors.
Approved PRODUCT-ROUTE section 4.10 gates supersede I14's older lower p bound.
"""
import argparse
import json
import math
from pathlib import Path
import sys

if __package__:
    from .gci_reference import richardson
else:
    from gci_reference import richardson


def _fail(reason, **details):
    return {"verdict": "FAIL", "reason": reason, **details}


def _number(value):
    try:
        return type(value) in (int, float) and math.isfinite(value)
    except OverflowError:
        return False


def _integer(value):
    return type(value) is int


def check_residual(true_residual_norm, rhs_norm, rtol, iterations, reason):
    """Compare x <= rtol*y directly, including rounded subnormal products."""
    x, y = true_residual_norm, rhs_norm
    if not all(map(_number, (x, y, rtol))) or x < 0 or y < 0 or rtol <= 0:
        return _fail("invalid_residual_input")
    if not _integer(iterations) or iterations < 0:
        return _fail("invalid_iterations")
    if type(reason) not in (int, str) or (isinstance(reason, str) and not reason.strip()):
        return _fail("missing_or_invalid_reason")
    if y == 0:
        passed = x == 0
    else:
        bound = rtol * y
        if not math.isfinite(bound):
            return _fail("numerical_overflow")
        passed = x <= bound
    return {"verdict": "PASS" if passed else "FAIL",
            "reason": None if passed else "residual_gate"}


def check_sidecar(obj, summary_warpage, grading=None):
    """Validate structure, independent hard gates, then R/p consistency.

    levels are coarse-to-fine; quantities f1/f2/f3 are fine-to-coarse.
    GCI/extrapolate presence, finite values and nullability are mandatory;
    numerical consistency is explicitly required for R and p by I14.
    """
    top = ("schema", "kind", "direction", "rtol", "method", "levels",
           "production_level", "quantities")
    if not isinstance(obj, dict) or any(key not in obj for key in top):
        return _fail("missing_sidecar_field")
    if obj["schema"] != "chipcae.thickness-convergence/1.0":
        return _fail("invalid_schema")
    if (obj["kind"] != "postprocessed_extrapolation" or obj["direction"] != "thickness" or
            not isinstance(obj["method"], str) or not obj["method"].strip()):
        return _fail("invalid_metadata")
    if not _integer(obj["production_level"]) or obj["production_level"] != 1:
        return _fail("invalid_production_level")
    quantities = obj["quantities"]
    if not isinstance(quantities, list) or not all(isinstance(q, dict) for q in quantities):
        return _fail("invalid_quantities")
    names = [q.get("name") for q in quantities]
    if (any(not isinstance(name, str) for name in names) or
            len(set(names)) != len(names) or names.count("warpage_pv") != 1):
        return _fail("missing_or_duplicate_quantity")
    q = quantities[names.index("warpage_pv")]
    required = ("name", "unit", "kz", "f1", "f2", "f3", "r", "R", "p",
                "f_ext", "gci_fine", "gci_production", "asymptotic", "reason")
    if any(key not in q for key in required):
        return _fail("missing_quantity_field")
    if q["unit"] != "m":
        return _fail("invalid_unit")
    # Frozen numerical diagnostic priority: input, ratio, grading, resolution.
    if not all(_number(q[key]) for key in ("f1", "f2", "f3")):
        return _fail("nonfinite_input")
    if not _number(q["r"]) or q["r"] != 2:
        return _fail("invalid_refinement_ratio")
    if grading is not None and (not _number(grading) or grading != 1):
        return _fail("nonuniform_grading")
    if not _number(obj["rtol"]) or obj["rtol"] < 0:
        return _fail("invalid_tolerance")
    levels = obj["levels"]
    if not isinstance(levels, list) or len(levels) != 3:
        return _fail("invalid_levels")
    previous = None
    tau = obj["rtol"]
    for index, level in enumerate(levels):
        required = ("index", "kz_min", "layer_kz", "floor_accepted", "true_rel_residual")
        if not isinstance(level, dict) or any(key not in level for key in required):
            return _fail("missing_level_field")
        if not _integer(level["index"]) or level["index"] != index:
            return _fail("invalid_level_index")
        cells = level["layer_kz"]
        minimum = level["kz_min"]
        if (not _integer(minimum) or minimum < 4 or not isinstance(cells, list) or
                not cells or any(not _integer(n) or n < minimum for n in cells)):
            return _fail("invalid_layer_kz")
        if previous is not None and (
                minimum != 2 * previous["kz_min"] or len(cells) != len(previous["layer_kz"]) or
                any(n != 2 * old for n, old in zip(cells, previous["layer_kz"]))):
            return _fail("invalid_layer_ratio")
        if type(level["floor_accepted"]) is not bool:
            return _fail("invalid_floor_flag")
        residual = level["true_rel_residual"]
        if not _number(residual) or residual < 0:
            return _fail("invalid_residual_input")
        tau = max(tau, residual)
        previous = level
    kz = q["kz"]
    if not isinstance(kz, dict) or any(
            not _integer(kz.get(key)) or kz[key] != levels[index]["kz_min"]
            for key, index in (("f1", 2), ("f2", 1), ("f3", 0))):
        return _fail("invalid_quantity_kz")
    recomputed = richardson(q["f1"], q["f2"], q["f3"], r=q["r"], tau=tau)
    if recomputed["reason"] not in (None, "zero_fine_value"):
        return _fail(recomputed["reason"], asymptotic=False)
    # Hard gates must precede the 1e-12 agreement check on BOTH paths.
    for values in (q, recomputed):
        if not _number(values["R"]) or not 0 < values["R"] < 1:
            return _fail("R_gate", asymptotic=False)
        if not _number(values["p"]):
            return _fail("invalid_p", asymptotic=False)
        if values["p"] > 4:
            return _fail("p_above_range", asymptotic=False)
        if values["p"] < 2:
            return _fail("p_below_range")
    if q["asymptotic"] is not True:
        return _fail("nonasymptotic", asymptotic=False)
    for key in ("R", "p"):
        if abs(q[key] - recomputed[key]) > 1e-12 * abs(recomputed[key]):
            return _fail("inconsistent_" + key)
    for key, zero in (("f_ext", False), ("gci_fine", q["f1"] == 0),
                      ("gci_production", q["f2"] == 0)):
        if zero:
            if q[key] is not None:
                return _fail("invalid_" + key)
        elif not _number(q[key]) or (key.startswith("gci_") and q[key] < 0):
            return _fail("invalid_" + key)
    if q["reason"] != recomputed["reason"]:
        return _fail("inconsistent_reason")
    if not _number(summary_warpage):
        return _fail("invalid_summary_warpage")
    if float(summary_warpage).hex() != float(q["f2"]).hex():
        return _fail("summary_mismatch")
    return {"verdict": "PASS", "reason": None, "asymptotic": True}


class InputError(ValueError):
    pass


class JsonParser(argparse.ArgumentParser):
    def error(self, message):
        raise InputError(message)


def _reject_constant(value):
    raise ValueError("invalid JSON constant: " + value)


def _unique_object(pairs):
    obj = {}
    for key, value in pairs:
        if key in obj:
            raise ValueError("duplicate JSON key: " + key)
        obj[key] = value
    return obj


def main(argv=None):
    parser = JsonParser(description=__doc__, add_help=False, allow_abbrev=False)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--sidecar")
    modes.add_argument("--residual", action="store_true")
    parser.add_argument("--summary-warpage", type=float)
    parser.add_argument("--grading", type=float)
    parser.add_argument("--true-residual-norm", type=float)
    parser.add_argument("--rhs-norm", type=float)
    parser.add_argument("--rtol", type=float)
    parser.add_argument("--iterations", type=int)
    parser.add_argument("--reason")
    code = 2
    try:
        args = parser.parse_args(argv)
        if args.sidecar is not None:
            if args.summary_warpage is None:
                raise InputError("--sidecar requires --summary-warpage")
            if any(value is not None for value in (args.rtol, args.true_residual_norm,
                                                   args.rhs_norm, args.iterations, args.reason)):
                raise InputError("residual arguments are only valid with --residual")
            try:
                payload = Path(args.sidecar).read_text(encoding="utf-8")
            except FileNotFoundError:
                print(json.dumps(_fail("SIDECAR_MISSING")))
                return 2
            obj = json.loads(payload, parse_constant=_reject_constant,
                             object_pairs_hook=_unique_object)
            result = check_sidecar(obj, args.summary_warpage, args.grading)
        else:
            if args.summary_warpage is not None or args.grading is not None:
                raise InputError("sidecar arguments are only valid with --sidecar")
            values = (args.true_residual_norm, args.rhs_norm, args.rtol,
                      args.iterations, args.reason)
            if any(value is None for value in values):
                raise InputError("--residual requires norms, rtol, iterations and reason")
            result = check_residual(*values)
        code = 0 if result["verdict"] == "PASS" else 1
    except (InputError, OSError, UnicodeError, ValueError, RecursionError) as error:
        result = _fail("INPUT_ERROR", detail=str(error))
    print(json.dumps(result, allow_nan=False))
    return code


if __name__ == "__main__":
    sys.exit(main())
