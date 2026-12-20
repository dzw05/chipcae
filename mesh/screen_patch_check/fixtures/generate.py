"""Independent deterministic acceptance vectors; never invokes the checker."""
import itertools
import json
from fractions import Fraction
from pathlib import Path

cases = []
def add(name, data, check, status):
    cases.append(dict(case_id=name, input=data, check_id=check, expected=status))

for nx, ny, nz, ratio, selection in itertools.product(
        (2, 4, 8), (2, 4, 8), (2, 4, 8), (2, 4),
        ("empty", "interior", "boundary", "cross_block")):
    prefix = f"{nx}-{ny}-{nz}-r{ratio}-{selection}"
    data = dict(schema="patch-check/1", shape=[nx, ny, nz], ratio=ratio,
                selection=selection, a=300, b=[2, 4, 8], K=[1, 2, 4],
                q=[-2, -8, -32], parent_area=4,
                child_areas=[float(Fraction(4, ratio * ratio))] * (ratio * ratio),
                original_indices=[(j * nx + i) * nz + k
                                  for j in range(ny) for i in range(nx) for k in range(nz)])
    for check in ("coverage", "transition_area", "face_conservation", "linear_field"):
        add(prefix + "-" + check, data, check, "PASS")
    for fault, check in (
        ("duplicate_block", "coverage"), ("out_of_bounds", "coverage"),
        ("overlap", "coverage"), ("missing_cell", "coverage"),
        ("missing_child", "transition_area"), ("duplicate_child", "transition_area"),
        ("wrong_adjacency", "transition_area"),
        ("flip_normal", "face_conservation"), ("delete_face", "face_conservation"),
        ("local_errors_cancel_globally", "face_conservation"),
        ("temperature_corrupt", "linear_field"), ("flux_corrupt", "linear_field")):
        add(prefix + "-" + fault, dict(data, fault=fault), check, "FAIL")
for fault in ("missing_key", "duplicate_key", "nan", "infinity", "overflow",
              "nonpositive_span", "invalid_original", "unordered_block_id", "enum_case"):
    add("invalid-" + fault, dict(schema="patch-check/1", fault=fault), "input", "INPUT_INVALID")
for fault in ("missing_lock", "digest_mismatch", "missing_signatures",
              "missing_stage", "missing_real_temperature", "missing_limit"):
    add("evidence-" + fault, dict(schema="patch-check/1", fault=fault),
        "engineering", "UNVERIFIED")
Path(__file__).with_name("manifest.json").write_text(
    json.dumps(cases, sort_keys=True, separators=(",", ":")) + "\n")
