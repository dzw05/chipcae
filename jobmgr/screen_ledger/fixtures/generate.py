"""Deterministic public synthetic fixtures; never derive expected values from the SUT."""
import copy
import json
from pathlib import Path

ROOT = Path(__file__).parent


def load(name):
    return json.loads((ROOT / name).read_text(encoding="utf-8"))


def command(op="submit", request_id="Q1"):
    value = copy.deepcopy(load("vectors.json")["submit_without_case"])
    value.update(op=op, request_id=request_id, case=load("case-v3.json"))
    if op == "preview":
        del value["preview_sha256"]
    return value


def legacy():
    return {"schema_version": "chipcae.results/1.0", "steps": [], "fields": [],
            "summary": [{"name": "T_max", "step": 0, "value": 42}],
            "result_id": "native-old-7", "model_hash": "c" * 64,
            "selection_mesh_sig": "d" * 64, "native_mesh_sig": "e" * 64,
            "reuse": {"action": "none", "source": None}, "checker_version": "old",
            "verification_version": "old", "checker_lock_sha256": "f" * 64,
            "call_state": "CALLED", "start": {}, "confirmation": {},
            "method": "cc_struct_tpfa/1", "material_signature": "1" * 64}
