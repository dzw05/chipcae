"""Read out actual serialized metrics; expectations are analytic test values."""
import hashlib
import json
import math
import struct
import subprocess
import sys


def close(a, b, description):
    assert math.isfinite(a) and abs(a - b) <= 1e-10, (description, a, b)


report = json.loads(subprocess.check_output([sys.argv[1]], text=True))
d1, d2 = report["dies"]
assert [(d["die_id"], d["native_region_id"], d["material_side"]) for d in (d1, d2)] == [
    ("D1", 7, "Si-A"), ("D2", 8, "Si-B")]
for d, peak, weights, power, volume in [
    (d1, 340, (320, 330, 340), 6, 9),
    (d2, 370, (350, 360, 370), 0, 18),
]:
    close(d["peak_C"], peak - 273.15, "peak C")
    close(d["peak_rise_ambient_K"], peak - 300, "temperature rise from ambient")
    close(d["mean_C"], sum(w * t for w, t in zip((2, 3, 4), weights)) / 9 - 273.15, "mean C")
    close(d["volume_m3"] / 1e-18, volume, "volume um^3")
    close(d["power_W"], power, "nominal W")
    close(d["integrated_power_W"], power, "actual assembled W")
    assert len(d["candidates"]) == 3 and d["read_method"] == "cv-cell/1"
    assert "UNVERIFIED" in d["risks"]
    assert [c["temperature_C"] for c in d["candidates"]] == [t - 273.15 for t in reversed(weights)]
for actual, expected in zip(d1["peak_xyz_um"], (0.5, 7, 0.5)):
    close(actual, expected, "peak xyz um")
# Support row order is native element ID (10,20,40,60,80,90), not ijk.
raw = b"".join(struct.pack("<d", t) for t in (360, 330, 350, 370, 320, 340))
assert report["evidence"]["field_sha256"] == hashlib.sha256(raw).hexdigest()
probe = report["probes"][0]
assert probe["key"]["source_result_id"] == "analytic-before"
assert probe["point"]["cv_id"] == 4 and probe["point"]["parts"] == [5]
close(probe["point"]["temperature_C"], 340 - 273.15, "old hotspot C")
assert not probe["missing"]
print("analytic adapter and serialized peak/mean/old-point/candidates/power/identity/digest verified")
