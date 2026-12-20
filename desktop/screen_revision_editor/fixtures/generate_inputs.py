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
write("editor-power-scale", power)
scenarios = [{"name": "move_outside", "events": [event("edit", op="move", die_id="D1", spot_id="S1", delta_um=[200, 0]), event("preview")]}]
for terminal in ["failed", "cancelled", "timeout"]:
    scenarios.append({"name": "accepted_" + terminal, "events": [event("edit", op="set", die_id="D1", power_W=0.16, distribution="scale"), event("preview", request_id="P2"), event("preview_reply", request_id="P2", generation=2, preview_sha256="2" * 64, snapshot={"design_id": "V2"}), event("confirm"), event("submit", request_id="Q2"), event("accepted", request_id="Q2", design_id="V2", generation=2), event(terminal, request_id="Q2", design_id="V2", generation=2), event("read_history", result_id="R1")]})
for reason, payload in [("fractional_move", {"op": "move", "delta_um": [0.5, 0]}), ("overflow_move", {"op": "move", "delta_um": [9223372036854775807, 0]}), ("wrong_enum", {"op": "set", "distribution": "Uniform", "power_W": 0.1}), ("missing_reference", {"op": "move", "spot_id": "missing", "delta_um": [1, 0]})]:
    scenarios.append({"name": reason, "events": [event("edit", **({"die_id": "D1", "spot_id": "S1"} | payload))]})
for name, events in [("unconfirmed_submit", [event("submit")]), ("missing_lock", [event("preview", checker_lock_sha256=None)]), ("late_preview", [event("preview", request_id="P2"), event("edit", op="move", die_id="D1", spot_id="S1", delta_um=[1, 0]), event("preview_reply", request_id="P2", generation=1, preview_sha256="2"*64)]), ("confirm_then_edit", [event("preview"), event("confirm"), event("edit", op="move", die_id="D1", spot_id="S1", delta_um=[1, 0]), event("submit")])]:
    scenarios.append({"name": name, "events": events})
write("editor-reject-and-fail", scenarios)
write("editor-limit-reevaluate", [{"name": "limit_60", "events": [event("trial_limit", assessment_id="A60", limit_C=60)]}, {"name": "limit_61", "events": [event("trial_limit", assessment_id="A60", limit_C=60), event("trial_limit", assessment_id="A61", limit_C=61)]}])
