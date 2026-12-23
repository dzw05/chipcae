"""Single input regressions and prewritten boundary decisions."""
import copy
import json
import math
import sys
from generate import INVALID, MISSING, mesh
from sources import LOCK

GATES = {
    "original_relative": (3e-10, "PPF"),
    "max_cell_abs": (1e-8, "PFF"),
    "global_abs": (1e-9, "PFF"),
    "xmin": (1e-9, "PFF"), "xmax": (1e-9, "PFF"),
    "ymin": (1e-9, "PFF"), "ymax": (1e-9, "PFF"),
    "copper_nonzero": (1e-12, "PPF"), "anisotropy_residual": (3e-10, "PPF"),
    "iteration_growth": (1.5, "PPF"), "layer_temperature": (1e-6, "PPF"),
    "same_grid_temperature": (1e-5, "PPF"),
    "diag3": (1e-9, "PPF"), "affine": (1e-6, "PPF"),
    "near_zero": (1e-10, "PPF"), "hmm_floor_nonzero": (1e-12, "PPF"),
}


def cost_samples():
    common = dict(hardware="fixture", threads=1, build_sha="a"*40, input_sha="b"*64,
                  boundary="prescribed", material="M", power=0, output="all", reference_version="1",
                  import_s=1, map_s=1, assemble_s=1, solve_s=1, write_s=1, exit_s=1,
                  total_s=6, rss_B=128, pss_B=96, exchange_B=10, solve_calls=0, failure_s=0)
    return dict(full_domain=dict(common, rss_B=256), whole_layer=dict(common, rss_B=192),
                local_candidate=common)


def singles():
    base = mesh(2, 3, 4, 2, "empty")
    for name in INVALID:
        data = copy.deepcopy(base)
        raw = json.dumps(data)
        if name == "missing_key":
            del data["a"]
        elif name == "duplicate_key":
            raw = raw.replace('"original": 0', '"original": 0, "original": 0', 1)
        elif name in ("nan", "infinity", "overflow"):
            raw = raw.replace('"a": 300', '"a": '+dict(nan="NaN", infinity="Infinity",
                                                       overflow="1e999")[name])
        elif name == "nonpositive_span":
            data["domain"][3] = 0
        elif name == "invalid_original":
            data["cells"][0]["original"] = 24
        elif name == "unordered_block_id":
            data["blocks"].reverse()
        elif name == "enum_case":
            data["schema"] = "PATCH-check/1"
        yield dict(case_id="invalid-"+name, input=data,
                   raw_input=raw if data == base else json.dumps(data),
                   check_id="input", expected="INPUT_INVALID")
    for name in (*MISSING, "different_threads", "complete"):
        costs = cost_samples()
        if name == "missing_stage":
            del costs["local_candidate"]["exit_s"]
        if name == "different_threads":
            costs["whole_layer"]["threads"] = 2
        evidence = dict(checker_lock_sha256=LOCK)
        if name == "missing_lock":
            evidence.clear()
        if name == "digest_mismatch":
            evidence["checker_lock_sha256"] = "0"*64
        if name == "missing_signatures":
            evidence["signatures"] = []
        if name == "missing_real_temperature":
            evidence["temperature"] = None
        if name == "missing_limit":
            evidence["limit"] = None
        yield dict(case_id="evidence-"+name, input=dict(base, costs=costs, evidence=evidence),
                   check_id="engineering", expected="UNVERIFIED")
    for name, value in (("minimum_normal", sys.float_info.min), ("maximum", sys.float_info.max),
                        ("negative", -math.pi), ("next", math.nextafter(1, 2))):
        yield dict(case_id="roundtrip-"+name, input=dict(base, metrics=dict(xmin=value)),
                   check_id="engineering", expected="FAIL" if abs(value) >= 1e-9 else "UNVERIFIED")
    for name in ("lost_child", "flipped_child", "reference_flux", "probe", "actual_flux"):
        data = mesh(2, 2, 2, 2, "boundary")
        i = next(i for i, f in enumerate(data["faces"])
                 if f["right"] is not None and f["left"] < 8 <= f["right"])
        check = "linear_field"
        if name == "lost_child":
            data["faces"].pop(i)
            check = "transition_area"
        elif name == "flipped_child":
            f = data["faces"][i]
            f["normal"][f["axis"]] = -1
            check = "face_conservation"
        elif name == "reference_flux":
            data["reference"]["fluxes"][i] += 1
        elif name == "probe":
            data["reference"]["probes"][0][5] += 1
        else:
            data["a"] = 300.1
            data["faces"][i]["flux"] += 1
            check = "engineering"
        yield dict(case_id="extra-"+name, input=data, check_id=check, expected="FAIL")
    for name in ("order", "layer", "material", "original", "duplicate_patch",
                 "overlapping_patch", "missing_ref", "bad_face_ref", "coordinate_overflow",
                 "negative_k", "bad_probe", "real_field", "subnormal", "signed_zero"):
        data = copy.deepcopy(base)
        expected, check = "FAIL", "coverage"
        if name == "order":
            data["cells"][:2] = data["cells"][1::-1]
            data["reference"]["probes"][:2] = data["reference"]["probes"][1::-1]
        elif name in ("layer", "material", "original"):
            data["cells"][0][name] = dict(layer="l0", material="m", original=1)[name]
        elif name.endswith("patch"):
            data["patches"] = [[0, 0, 0, 2, 2, 2], [int(name.startswith("over")), 0, 0, 2, 2, 2]]
        elif name == "real_field":
            data["a"] = 300.1
            expected, check = "UNVERIFIED", "linear_field"
        elif name in ("subnormal", "signed_zero"):
            data["metrics"] = dict(xmin=5e-324 if name == "subnormal" else -0.0)
            expected, check = "UNVERIFIED", "engineering"
        else:
            expected, check = "INPUT_INVALID", "input"
            if name == "missing_ref":
                del data["reference"]
            elif name == "bad_face_ref":
                data["faces"][0]["left"] = 9999
            elif name == "coordinate_overflow":
                data["domain"][3] = 2**63
            elif name == "negative_k":
                data["K"][2] = -1
            elif name == "bad_probe":
                data["reference"]["probes"][0][0] += 1
        yield dict(case_id="extra-"+name, input=data, check_id=check, expected=expected)


def boundaries(small):
    def case(name, metrics, fail, gate):
        return dict(case_id="gate-"+name, input=dict(small, metrics=metrics), gate=gate,
                    check_id="engineering", expected="FAIL" if fail else "UNVERIFIED")
    for key, (limit, decisions) in GATES.items():
        points = [math.nextafter(limit, 0), limit, math.nextafter(limit, math.inf)]
        for i, (x, decision) in enumerate(zip(
                points+[-v for v in points]+[0, "NaN", "Infinity", "-Infinity"],
                decisions+("FFF" if key == "iteration_growth" else decisions)+"PFFF")):
            yield case(f"{key}-{i}", {key: x}, decision == "F", key)
    for i, x in enumerate([math.nextafter(1.8, 0), 1.8, math.nextafter(1.8, math.inf),
                           -1.8, 0, "NaN", "Infinity", "-Infinity"]):
        yield case(f"mms-{i}", dict(mms_order=x), i not in (1, 2), "mms_order")
    for i, x in enumerate([0, 5e-324, -5e-324, "NaN"]):
        yield case(f"copper-zero-{i}", dict(copper_zero=x), i != 0, "copper_zero")
    yield case("cancel", dict(xmin=1e-9, xmax=-1e-9), True, "xmin")
    yield case("zero-rule", dict(diag3_zero_reference=0), False, "diag3_zero_reference")
    for i, r in enumerate((math.nextafter(1e-12, 0), 1e-12, math.nextafter(1e-12, math.inf),
                           1e-12, 0, 0)):
        native = dict(bnorm=int(i < 4), rnorm=r, rtol=1e-12, exit_ok=i != 3,
                      zero_solution=i == 4, zero_branch=True)
        yield case("native-"+str(i), dict(native=native), i in (2, 3, 5), "native")
