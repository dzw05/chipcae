"""Functional acceptance and separate unsigned formal gates."""
import copy
import json
import math
import os
from pathlib import Path
import resource
import struct
import subprocess
import sys
import time
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "fixtures"))
from synthetic import case

start = time.monotonic()
failures = []
count = 0
# No fabricated checker lock: provide the signed lock identity when available.
lock = os.environ.get("SCREEN_CHECKER_LOCK_SHA256",
                      "a1f6495a5c1ad82958959a2f1c665573ea34f5655435116532a2e0baefe73769")
exchange_bytes = 0

def run(name, body):
    global count
    count += 1
    try:
        body()
        print("SYNTHETIC PASS", name)
    except Exception as exc:
        failures.append(name)
        print("FAIL", name, str(exc))

def request(c=None, edit=None, raw=None):
    data = {"schema": "screen-power/1", "checker_lock_sha256": lock,
            "case": case() if c is None else c,
            "edit": {"op": "validate"} if edit is None else edit}
    global exchange_bytes
    payload = json.dumps(data) if raw is None else raw
    p = subprocess.run([sys.argv[1]], input=payload,
                       text=True, capture_output=True, timeout=10)
    assert p.returncode == 0, p.stderr
    exchange_bytes += len(payload.encode()) + len(p.stdout.encode())
    out = json.loads(p.stdout)
    assert set(out) == {"schema", "checker_lock_sha256", "ok", "case", "rows", "total_W", "errors"}
    return out

def accepted(c=None, edit=None):
    out = request(c, edit)
    assert out["ok"] is True, "valid request rejected: " + repr(out)
    assert out["errors"] == [] and out["case"] is not None
    assert out["checker_lock_sha256"] == lock
    return out

def rejected(c=None, edit=None, raw=None, object_id=None):
    out = request(c, edit, raw)
    assert out["ok"] is False
    assert all(out[k] is None for k in ("case", "rows", "total_W"))
    assert out["errors"], "business rejection must locate object and field; empty errors from stub"
    if object_id:
        assert object_id in json.dumps(out["errors"]), "wrong object diagnostic"
    assert "/" in json.dumps(out["errors"]), "missing field pointer"
    return out

def nan_parse_rejected(c):
    # json.dumps emits bare NaN; jsoncons rejects it before number() is reached.
    out = rejected(c)
    assert len(out["errors"]) == 1, out
    error = out["errors"][0]
    assert error["code"] == "INPUT_INVALID", error
    assert error["affected_object"] == {"type": "input", "id": None}, error
    assert error["field"] == "/", error
    assert error["reason"].startswith("Expected value at line "), error

def positive():
    o = accepted()
    assert [r["die_id"] for r in o["rows"]] == ["D1", "D2"]
    assert abs(o["rows"][0]["background_W"] - .05) <= 1e-12 * .08
    assert o["rows"][1]["power_W"] == 0
    assert abs(o["total_W"] - .08) <= 1e-12 * .08
run("N0 positive including zero watt die", positive)

# Actual f8 subtraction controls classification, not decimal vector labels.
for label, spot in [("zero", 1.), ("minus_half", 1. + .5e-12),
                    ("minus_one", 1. + 1e-12), ("minus_two", 1. + 2e-12),
                    ("positive_small", 1. - .5e-12),
                    ("threshold_below", math.nextafter(1. + 1e-12, 0.)),
                    ("threshold_above", math.nextafter(1. + 1e-12, math.inf))]:
    def boundary(spot=spot):
        c = case()
        c["dies"][0]["power_W"] = 1.
        c["dies"][0]["spots"][0]["power_W"] = spot
        b = 1. - spot
        print("signed residual", b.hex(), "threshold", (-1e-12).hex())
        if b < -1e-12:
            rejected(c, object_id="D1")
        else:
            o = accepted(c)
            if b <= 0:
                assert o["rows"][0]["background_W"] == 0
            elif b > 1e-12:
                assert o["rows"][0]["background_W"] == b
            else:
                assert o["rows"][0]["background_W"] == 0
                print("UNVERIFIED historical positive-small wording; final brief interval applied")
    run("remainder " + label, boundary)

for name, edit in [
    ("scale", {"op": "set", "die_id": "D1", "power_W": .16, "distribution": "scale"}),
    ("clear", {"op": "set", "die_id": "D1", "power_W": 0, "distribution": "clear"}),
    ("transfer", {"op": "transfer", "from_die_id": "D1", "to_die_id": "D2", "power_W": .02,
                  "receiver_distribution": "uniform"}),
    ("move", {"op": "move", "die_id": "D1", "spot_id": "S1", "delta_um": [40, 0]})]:
    def editing(name=name, edit=edit):
        c = case()
        if name == "clear":
            c["dies"][1]["power_W"] = .01
        o = accepted(c, edit)
        d = o["case"]["dies"][0]
        if name == "scale":
            assert d["spots"][0]["power_W"] == .06
            assert abs(o["rows"][0]["background_W"] - .1) <= 1e-12 * .16
        elif name == "clear":
            assert d["spots"] == [] and d["power_W"] == 0
        elif name == "transfer":
            assert abs(o["total_W"] - .08) <= 1e-12 * .08
        else:
            assert d["spots"][0] == {"spot_id": "S1", "rect_um": [61, 33, 101, 73], "power_W": .03}
    run(name + " atomic edit", editing)

def clear_only_powered_die():
    o = accepted(edit={"op": "set", "die_id": "D1", "power_W": 0,
                       "distribution": "clear"})
    assert abs(o["total_W"]) <= 1e-10
    assert abs(o["case"]["dies"][0]["power_W"]) <= 1e-10
    assert o["case"]["dies"][0]["spots"] == []
run("clear only powered die to zero package power", clear_only_powered_die)

def repower_zero_package():
    c = case()
    c["dies"][0]["power_W"] = 0
    c["dies"][0]["spots"] = []
    o = accepted(c, {"op": "set", "die_id": "D1", "power_W": .08,
                     "distribution": "uniform"})
    assert abs(o["total_W"] - .08) <= 1e-12 * .08
    assert abs(o["case"]["dies"][0]["power_W"] - .08) <= 1e-12 * .08
    assert abs(o["rows"][0]["background_W"] - .08) <= 1e-12 * .08
    assert o["case"]["dies"][0]["spots"] == []
run("uniform repower from zero package power", repower_zero_package)

def lower_bound(name, powers, edit=None):
    c = case()
    for d, power in zip(c["dies"], powers):
        d.update(power_W=power, spots=[])
    rejected(c, edit, object_id="D1")

run("FR2 negative die with positive package", lambda: lower_bound("negative", [-.01, .08]))
run("FR2 negative die with zero package", lambda: lower_bound("cancel", [-.08, .08]))
run("FR2 signed zero die with positive package", lambda: lower_bound("signed", [-0.0, .08]))
run("FR2 all signed zero package", lambda: lower_bound("all signed", [-0.0, -0.0]))
run("FR2 set signed zero", lambda: rejected(edit={"op": "set", "die_id": "D1",
    "power_W": -0.0, "distribution": "clear"}, object_id="D1"))

def signed_zero_spot():
    c = case()
    c["dies"][0]["spots"][0]["power_W"] = -0.0
    out = rejected(c, object_id="S1")
    assert len(out["errors"]) == 1, out
    error = out["errors"][0]
    assert error["code"] == "INPUT_INVALID", error
    assert error["affected_object"] == {"type": "input", "id": "S1"}, error
    assert error["field"] == "/case/dies/D1/spots/power_W", error
    assert error["reason"] == "positive spot power required", error
run("FR2 signed zero spot rejected at S1", signed_zero_spot)

def positive_zero_spot():
    c = case()
    c["dies"][0]["spots"][0]["power_W"] = +0.0
    out = rejected(c, object_id="S1")
    assert len(out["errors"]) == 1, out
    error = out["errors"][0]
    assert error["code"] == "INPUT_INVALID", error
    assert error["affected_object"] == {"type": "input", "id": "S1"}, error
    assert error["field"] == "/case/dies/D1/spots/power_W", error
    assert error["reason"] == "positive spot power required", error
run("FR2 positive zero spot rejected at S1", positive_zero_spot)

def nan_spot():
    c = case()
    c["dies"][0]["spots"][0]["power_W"] = math.nan
    nan_parse_rejected(c)
run("FR2 NaN spot rejected by JSON parser", nan_spot)

# Insert numeric tokens verbatim so Python never converts overflow to Infinity.
def numeric_payload(target, token, clear=False):
    c = case()
    edit = {"op": "validate"}
    if target == "die":
        c["dies"][0].update(power_W="RAW_NUMBER", spots=[])
    elif target == "spot":
        c["dies"][0]["spots"][0]["power_W"] = "RAW_NUMBER"
    else:
        edit = {"op": "set", "die_id": "D1", "power_W": "RAW_NUMBER",
                "distribution": "clear" if clear or token in ("0", "0.0") else "scale"}
    return json.dumps({"schema": "screen-power/1", "checker_lock_sha256": lock,
                       "case": c, "edit": edit}).replace('"RAW_NUMBER"', token)

def overflow_number(target, token, clear=False):
    out = rejected(raw=numeric_payload(target, token, clear))
    expected_field = {"die": "/case/dies/D1/power_W",
                      "spot": "/case/dies/D1/spots/power_W",
                      "set": "/edit/power_W"}[target]
    expected_id = {"die": "D1", "spot": "S1", "set": "edit"}[target]
    assert len(out["errors"]) == 1, out
    error = out["errors"][0]
    assert error["code"] == "INPUT_INVALID", error
    assert error["affected_object"] == {"type": "input", "id": expected_id}, error
    assert error["field"] == expected_field, error
    assert error["reason"] == "finite number required", error

for target in ("die", "spot", "set"):
    for token in ("1e999", "-1e999", "1e400"):
        run("F1 overflow " + target + " " + token,
            lambda target=target, token=token: overflow_number(target, token))

# Exact integer tokens: no decimal point or exponent; set+clear reproduces B2.
for target in ("die", "spot", "set"):
    for sign in ("", "-"):
        token = sign + "1" + "0" * 400
        run("B2 bigint " + target + " " + ("negative" if sign else "positive"),
            lambda target=target, token=token: overflow_number(target, token, clear=True))

def compatible_number(target, token):
    out = request(raw=numeric_payload(target, token))
    assert out["ok"] is True and out["errors"] == [], out

for target, tokens in (("die", ("0", "0.0", "1", "0.08", "8E-2", "1000000")),
                       ("spot", ("0.03", "3e-2")),
                       ("set", ("0", "0.0", "1", "0.08", "8E-2"))):
    for token in tokens:
        run("F1 compatible " + target + " " + token,
            lambda target=target, token=token: compatible_number(target, token))

def zero_source_path():
    o = accepted(edit={"op": "set", "die_id": "D1", "power_W": 0.0,
                       "distribution": "clear"})
    assert o["total_W"] == 0.0 and math.copysign(1., o["total_W"]) == 1.
    payload = json.dumps({"schema": "screen-power/1", "checker_lock_sha256": lock,
                          "case": o["case"], "edit": {"op": "validate"}})
    p = subprocess.run([sys.argv[3], "--zero"], input=payload, text=True,
                       capture_output=True, timeout=30)
    print(p.stdout, p.stderr)
    assert p.returncode == 0, "zero source integration failed"
run("FR2 zero package through q_vol and norms", zero_source_path)

for name, mutate in [
    ("no dies", lambda c: c.update(dies=[])),
    ("missing layer", lambda c: c["dies"][0].update(layer_id="missing")),
    ("missing material", lambda c: c["dies"][0].update(material_id="missing")),
    ("boolean watts", lambda c: c["dies"][0].update(power_W=True)),
    ("NaN", lambda c: c["dies"][0].update(power_W=math.nan)),
    ("Inf", lambda c: c["dies"][0].update(power_W=math.inf)),
    ("negative watts", lambda c: c["dies"][0].update(power_W=-1)),
    ("unknown key", lambda c: c.update(unknown=1)),
    ("zero volume", lambda c: c["dies"][0].update(rect_um=[0, 0, 0, 160])),
    ("overflow coordinate", lambda c: c["dies"][0].update(rect_um=[0, 0, 10**100, 160])),
    ("excess spot", lambda c: c["dies"][0]["spots"][0].update(power_W=.09))]:
    def invalid(name=name, mutate=mutate):
        c = case()
        mutate(c)
        if name == "NaN":
            nan_parse_rejected(c)
        else:
            rejected(c)
    run(name, invalid)
def nested_duplicate():
    payload = json.dumps({"schema": "screen-power/1", "checker_lock_sha256": lock,
                          "case": case(), "edit": {"op": "validate"}})
    payload = payload.replace('"power_W": 0.08', '"power_W": 0.08, "power_W": 0.08', 1)
    rejected(raw=payload)
run("nested duplicate in otherwise valid snapshot", nested_duplicate)
run("duplicate key", lambda: rejected(raw='{"schema":"screen-power/1","schema":"screen-power/1"}'))
run("move outside parent atomic rejection", lambda: rejected(edit={"op": "move", "die_id": "D1", "spot_id": "S1", "delta_um": [999, 0]}, object_id="S1"))
run("zero restart requires distribution", lambda: rejected(edit={"op": "set", "die_id": "D2", "power_W": .02, "distribution": "scale"}, object_id="D2"))

def roundtrip():
    c = case()
    c["boundary"]["ambient_C"] = c["boundary"]["bottom_C"] = math.nextafter(35., 36.)
    o = accepted(c)
    assert struct.pack('d', o["case"]["boundary"]["ambient_C"]) == struct.pack('d', c["boundary"]["ambient_C"])
run("nonphysical serialization f8 bits", roundtrip)
def empty_spots():
    c = case()
    c["dies"][0]["spots"] = []
    o = accepted(c)
    assert o["rows"][0]["background_W"] == .08
run("empty active spots retain full background", empty_spots)

def multi_spots():
    c = case()
    c["dies"][0]["spots"].append({"spot_id": "S0", "rect_um": [41, 33, 81, 73], "power_W": .02})
    o = accepted(c)
    assert [s["spot_id"] for s in o["rows"][0]["spots"]] == ["S0", "S1"]
    assert abs(o["rows"][0]["background_W"] - .03) <= 1e-12 * .08
run("multiple overlapping spots counted once and sorted", multi_spots)

def identity():
    c = case()
    c["dies"][1]["die_id"] = "d1"
    c["dies"].reverse()
    o = accepted(c)
    assert [r["die_id"] for r in o["rows"]] == ["D1", "d1"]
    assert [r["layer_id"] for r in o["case"]["layers"]] == ["L1", "L2"]
run("case sensitive identities sorted; physical layers preserved", identity)

for edit in [
    {"op": "move", "die_id": "D1", "spot_id": "S1", "delta_um": [.5, 0]},
    {"op": "transfer", "from_die_id": "D1", "to_die_id": "D2", "power_W": .09,
     "receiver_distribution": "uniform"}]:
    run("invalid atomic edit " + edit["op"], lambda edit=edit: rejected(edit=edit))
adapter_case = case()
adapter_case["dies"][0]["spots"].append({"spot_id": "S0", "rect_um": [41, 33, 81, 73], "power_W": .02})
adapter_payload = json.dumps({"schema": "screen-power/1", "checker_lock_sha256": lock,
                              "case": adapter_case, "edit": {"op": "validate"}})
p = subprocess.run([sys.argv[3]], input=adapter_payload, text=True, capture_output=True, timeout=30)
exchange_bytes += len(adapter_payload.encode()) + len(p.stdout.encode())
print(p.stdout, p.stderr)
if p.returncode:
    failures.append("adapter assertions")
# A spot and a different die's background would share D/spot/X/background
# if the adapter joined opaque IDs with unescaped delimiters.
opaque = copy.deepcopy(adapter_case)
opaque["dies"][0]["die_id"] = "D"
opaque["dies"][0]["spots"][0]["spot_id"] = "X/background"
opaque["dies"][1]["die_id"] = "D/spot/X"
opaque_payload = json.dumps({"schema": "screen-power/1", "checker_lock_sha256": lock,
                             "case": opaque, "edit": {"op": "validate"}})
p = subprocess.run([sys.argv[3]], input=opaque_payload, text=True, capture_output=True, timeout=30)
exchange_bytes += len(opaque_payload.encode()) + len(p.stdout.encode())
print(p.stdout, p.stderr)
if p.returncode:
    failures.append("opaque die and spot IDs")
p = subprocess.run([sys.argv[2]], text=True, capture_output=True, timeout=30)
print(p.stdout, p.stderr)
if p.returncode:
    failures.append("integral assertions")
print("UNVERIFIED geometric and load moment gates: checker-lock §5; method double signatures missing; owner Zhiwei")
print("UNVERIFIED 1M whole-process RSS formal evidence; native assembly integration")
print("CONFLICT positive small residual; owner Zhiwei; Acceptance vs 11:14 ruling")
print("UNVERIFIED checker lock identity" if not lock else "checker lock supplied")
print(json.dumps({"executed_rules": count, "failures": failures,
                  "wall_s": time.monotonic()-start,
                  "peak_children_RSS_KiB": resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss,
                  "exchange_bytes": exchange_bytes, "eligible": False}))
# Formal gates remain unresolved; synthetic success cannot override them.
unverified = ["checker-lock §5 moment component gates and method double signatures; owner Zhiwei",
              "1M whole-process RSS formal evidence; owner Zhiwei",
              "positive small residual wording conflict; owner Zhiwei"]
assert count >= 32, "missing rule branches"
result = {"executed_rules": count, "failures": failures, "unverified": unverified,
          "eligible": False, "wall_s": time.monotonic() - start,
          "peak_children_RSS_KiB": resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss,
          "exchange_bytes": exchange_bytes}
Path("source-result-formal.json" if "--formal" in sys.argv else "source-result.json").write_text(json.dumps(result))
sys.exit(1 if failures or "--formal" in sys.argv else 0)
