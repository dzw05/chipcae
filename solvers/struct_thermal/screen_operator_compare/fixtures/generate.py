"""Emit small, deterministic test inputs. No solver or solver output is needed."""

from copy import deepcopy
import hashlib
import json
from pathlib import Path
import sys


# Synthetic case-v3, with ASCII display labels. D2 still occupies its entire region.
CASE = {
    "schema": "chipcae.screen-case/1",
    "footprint_um": [320, 240],
    "materials": [{"material_id": name, "k_W_mK": k}
                  for name, k in (("M1", 12), ("M2", 8), ("M3", 45))],
    "layers": [{"layer_id": "L1", "thickness_um": 40, "material_id": "M1"},
               {"layer_id": "L2", "thickness_um": 40, "material_id": "M2"}],
    "dies": [
        {"die_id": "D1", "display_name": "active", "layer_id": "L2", "material_id": "M3",
         "rect_um": [0, 0, 160, 160], "power_W": 0.08,
         "spots": [{"spot_id": "S1", "rect_um": [21, 33, 61, 73], "power_W": 0.03}]},
        {"die_id": "D2", "display_name": "idle", "layer_id": "L2", "material_id": "M3",
         "rect_um": [160, 0, 320, 160], "power_W": 0, "spots": []},
    ],
    "boundary": {"ambient_C": 35, "bottom_C": 35, "top_W_m2K": 5000,
                 "stress_free_C": 25, "sides": "adiabatic", "contact": "none"},
    "metrics": ["die_peak", "hotspot"],
}


def compact(value):
    return json.dumps(value, separators=(",", ":"), allow_nan=False)


def projected_case():
    case = deepcopy(CASE)
    case["materials"][1] = {"material_id": "M2",
                            "tensor": {"kind": "diag3", "values_W_mK": [32, 16, 8]}}
    case["material_blocks"] = [
        {"block_id": 2, "layer_id": "L1", "rect_um": [0, 0, 160, 80], "material_id": "M2"},
        {"block_id": 10, "layer_id": "L1", "rect_um": [160, 0, 320, 80], "material_id": "M2"},
    ]
    evidence = {"layout": None, "applicability": "synthetic only", "risks": ["no layout"]}
    deps = []
    for name, data in (("equivalent", case["materials"]), ("projection", case["material_blocks"]),
                       ("recovery", "cv-cell/1")):
        digest = hashlib.sha256(compact(data).encode()).hexdigest()
        evidence[name] = {"version": "synthetic/1", "source": name,
                          "sha256": digest, "depends_on": deps}
        deps = [digest]
    case["material_evidence"] = evidence
    return case


def zero_power_case():
    case = projected_case()
    for die in case["dies"]:
        die["power_W"] = 0
        die["spots"] = []
    return case


def validation_vectors():
    raw = compact(CASE)
    yield "zero-power die and empty spots", raw, "OK"
    yield "all dies at zero power with empty spots", compact(zero_power_case()), "OK"
    overflow = zero_power_case()
    for die in overflow["dies"]:
        die["power_W"] = 1e308
    yield "overflowing total die power", compact(overflow), "INPUT_INVALID"
    yield "duplicate key", raw.replace('{"schema"', '{"schema":"bad","schema"'), "INPUT_INVALID"
    for name, path, value in (
        ("wrong schema", ["schema"], "chipcae.Screen-case/1"),
        ("wrong side spelling", ["boundary", "sides"], "Adiabatic"),
        ("no materials", ["materials"], []),
        ("no layers", ["layers"], []),
        ("no dies", ["dies"], []),
        ("missing reference", ["layers", 0, "material_id"], "m1"),
        ("duplicate die", ["dies", 1, "die_id"], "D1"),
        ("negative volume", ["layers", 0, "thickness_um"], -40),
        ("zero conductivity", ["materials", 2, "k_W_mK"], 0),
    ):
        case = deepcopy(CASE)
        target = case
        for key in path[:-1]:
            target = target[key]
        target[path[-1]] = value
        yield name, compact(case), "INPUT_INVALID"
    case = projected_case()
    yield "diag3, numeric block order 2 then 10", compact(case), "OK"
    case["material_blocks"].reverse()
    yield "unsorted block ids", compact(case), "INPUT_INVALID"
    case["material_blocks"][0]["block_id"] = 2
    yield "duplicate block id", compact(case), "INPUT_INVALID"
    case = projected_case()
    case["materials"][1]["tensor"] = {"kind": "inplane2_kz", "values_W_mK": [32, 1, 16, 8]}
    yield "reserved tensor", compact(case), "UNSUPPORTED"


def axis(n, split, end):
    # Piecewise linear. Put the material interface on a face and perturb alternate
    # interior faces by 1/8 cell, leaving the spot cut through cells.
    left = n // 2
    result = []
    for count, lo, hi in [(left, 0, split), (n - left, split, end)]:
        for i in range(count):
            result.append((lo + (i + (i % 2) / 8) * (hi - lo) / count) * 1e-6)
    result.append(end * 1e-6)
    return "{" + ",".join(x.hex() for x in result) + "}"


def generate():
    yield "#pragma once"
    yield "#include <array>"
    yield "#include <vector>"
    yield "namespace acceptance::fixtures {"
    yield "struct Case { const char *name, *json, *expected; };"
    yield "inline constexpr Case cases[] = {"
    for name, case, status in validation_vectors():
        yield f'{{"{name}", R"json({case})json", "{status}"}},'
    yield "};"
    yield "inline const std::array<std::vector<double>, 3> grids[] = {"
    for nx, ny in [(20, 25), (50, 100), (100, 100)]:
        yield "{{" + ",".join([axis(nx, 160, 320), axis(ny, 160, 240), axis(10, 40, 80)]) + "}},"
    yield "};"
    yield "} // namespace acceptance::fixtures"


if __name__ == "__main__":
    Path(sys.argv[1]).write_text("\n".join(generate()) + "\n", encoding="utf-8")
    if len(sys.argv) == 3:
        with Path(sys.argv[2]).open("x", encoding="utf-8") as dest:
            dest.write(compact(projected_case()) + "\n")
