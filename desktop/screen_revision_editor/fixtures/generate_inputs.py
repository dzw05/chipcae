"""Deterministic synthetic inputs only. Never reads or generates expected outputs."""
import json
from pathlib import Path

ROOT = Path(__file__).parent
CASE = {
    "schema": "chipcae.screen-case/1", "footprint_um": [320, 240],
    "materials": [{"material_id": k, "k_W_mK": v} for k, v in [("M1", 12), ("M2", 8), ("M3", 45)]],
    "layers": [{"layer_id": k, "thickness_um": 40, "material_id": m} for k, m in [("L1", "M1"), ("L2", "M2")]],
    "dies": [
        {"die_id": "D1", "display_name": "synthetic front", "layer_id": "L2", "material_id": "M3", "rect_um": [0, 0, 160, 160], "power_W": 0.08,
         "spots": [{"spot_id": "S1", "rect_um": [21, 33, 61, 73], "power_W": 0.03}]},
        {"die_id": "D2", "display_name": "synthetic bypass", "layer_id": "L2", "material_id": "M3", "rect_um": [160, 0, 320, 160], "power_W": 0, "spots": []}],
    "boundary": {"ambient_C": 35, "bottom_C": 35, "top_W_m2K": 5000, "stress_free_C": 25, "sides": "adiabatic", "contact": "none"},
    "metrics": ["die_peak", "hotspot"]}
INITIAL = {"case": CASE, "original_case": CASE, "current_version": "V1", "published_index": ["R1"], "active_field": "F1", "old_field_current": True, "selection": ["D1", "S1"], "result_id": "R1", "physics_hash": "1" * 64, "numerical_summary": {"peak_C": 60.63768216846236}, "native_calls": 1, "submit_calls": 0, "eligible": False, "confirmed": False}

def event(action, **kw):
    return {"action": action, **kw}

def write(name, scenarios):
    (ROOT / (name + ".json")).write_text(json.dumps({"initial": INITIAL, "scenarios": scenarios}, ensure_ascii=False, indent=2) + "\n")

power = []
for name, distribution, target in [("scale", "scale", 0.16), ("clear", "clear", 0), ("repower_unspecified", None, 0.08), ("repower_uniform", "uniform", 0.08), ("repower_spots", [{"spot_id": "S2", "rect_um": [25, 35, 65, 75], "power_W": 0.02}], 0.08)]:
    events = [] if name in ("scale", "clear") else [event("edit", op="set", die_id="D1", power_W=0, distribution="clear")]
    events.append(event("edit", op="set", die_id="D1", power_W=target, **({"distribution": distribution} if distribution is not None else {})))
    power.append({"name": name, "events": events})
power.extend([
    {"name": "move_valid", "events": [event("edit", op="move", die_id="D1", spot_id="S1", delta_um=[1, -1])]},
    {"name": "transfer_uniform", "events": [event("edit", op="transfer", from_die_id="D1", to_die_id="D2", power_W=0.04, receiver_distribution="uniform")]},
])
write("editor-power-scale", power)
scenarios = [{"name": "move_outside", "events": [event("edit", op="move", die_id="D1", spot_id="S1", delta_um=[200, 0]), event("preview")]}]
for terminal in ["failed", "cancelled", "timeout"]:
    scenarios.append({"name": "accepted_" + terminal, "events": [event("edit", op="set", die_id="D1", power_W=0.16, distribution="scale"), event("preview", request_id="P2"), event("preview_reply", request_id="P2", generation=2, preview_sha256="2" * 64, snapshot={"design_id": "V2"}), event("confirm"), event("submit", request_id="Q2"), event("accepted", request_id="Q2", design_id="V2", generation=2), event(terminal, request_id="Q2", design_id="V2", generation=2), event("read_history", result_id="R1")]})
for reason, payload in [("fractional_move", {"op": "move", "delta_um": [0.5, 0]}), ("overflow_move", {"op": "move", "delta_um": [9223372036854775807, 0]}), ("wrong_enum", {"op": "set", "distribution": "Uniform", "power_W": 0.1}), ("missing_reference", {"op": "move", "spot_id": "missing", "delta_um": [1, 0]})]:
    scenarios.append({"name": reason, "events": [event("edit", **({"die_id": "D1", "spot_id": "S1"} | payload))]})
for name, events in [("unconfirmed_submit", [event("submit")]), ("missing_lock", [event("preview", checker_lock_sha256=None)]), ("late_preview", [event("preview", request_id="P2"), event("edit", op="move", die_id="D1", spot_id="S1", delta_um=[1, 0]), event("preview_reply", request_id="P2", generation=1, preview_sha256="2"*64)]), ("confirm_then_edit", [event("preview"), event("confirm"), event("edit", op="move", die_id="D1", spot_id="S1", delta_um=[1, 0]), event("submit")])]:
    scenarios.append({"name": name, "events": events})
# Complete raw case requests exercise parsing before any edit is applied.
import copy
for name in ["duplicate_key", "duplicate_die", "duplicate_spot", "no_dies", "missing_layer", "missing_material", "nan", "infinity", "negative_volume", "block_order", "duplicate_block"]:
    case = copy.deepcopy(CASE)
    if name == "duplicate_die": case["dies"].append(copy.deepcopy(case["dies"][0]))
    if name == "duplicate_spot": case["dies"][0]["spots"].append(copy.deepcopy(case["dies"][0]["spots"][0]))
    if name == "no_dies": case["dies"] = []
    if name == "missing_layer": case["dies"][0]["layer_id"] = "missing"
    if name == "missing_material": case["dies"][0]["material_id"] = "missing"
    if name == "nan": case["dies"][0]["power_W"] = float("nan")
    if name == "infinity": case["dies"][0]["power_W"] = float("inf")
    if name == "negative_volume": case["dies"][0]["rect_um"] = [160, 0, 0, 160]
    if name in ("block_order", "duplicate_block"):
        case["material_blocks"] = [{"block_id": i, "layer_id": "L1", "rect_um": [x, 0, x+80, 80], "material_id": "M1"} for i,x in [(10,0),(2 if name == "block_order" else 10,80)]]
    raw = json.dumps(case)
    if name == "duplicate_key": raw = raw.replace('"power_W": 0.08', '"power_W": 0.08, "power_W": 0.16', 1)
    scenarios.append({"name": name, "events": [event("load_candidate_utf8", raw=raw), event("preview")]})
for name in ["method", "budget", "checker_lock", "plan", "candidate"]:
    scenarios.append({"name": "invalidate_" + name, "events": [event("preview"), event("confirm"), event("change_" + name, value="changed"), event("submit")]})
for status in ["BUSY", "REQUEST_CONFLICT", "duplicate"]:
    scenarios.append({"name": "preaccept_" + status, "events": [event("preview"), event("confirm"), event("submit", request_id="Q1"), event("submit_reply", request_id="Q1", status=status)]})
ordered = copy.deepcopy(CASE)
ordered["dies"][0]["die_id"] = "é"
ordered["dies"][1]["die_id"] = "A"
ordered["materials"][0]["material_id"] = "a"
ordered["layers"][0]["material_id"] = "a"
scenarios.append({"name": "utf8_case_sensitive_order", "events": [event("load_candidate_utf8", raw=json.dumps(ordered)), event("edit", op="validate")]})
write("editor-reject-and-fail", scenarios)
write("editor-limit-reevaluate", [{"name": "limit_60", "events": [event("trial_limit", assessment_id="A60", limit_C=60)]}, {"name": "limit_61", "events": [event("trial_limit", assessment_id="A60", limit_C=60), event("trial_limit", assessment_id="A61", limit_C=61)]}])
