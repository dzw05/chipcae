import copy
import json
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from s1_projection import project_report

DIE = {"die_id", "native_region_id", "peak_C", "peak_xyz_um", "power_W", "volume_m3",
       "material_side", "read_method", "candidates"}
CANDIDATE = {"temperature_C", "xyz_um", "material_side", "support_key"}
PROBE = {"key", "temperature_C", "origins", "valid"}

def project(report):
    return project_report(json.dumps(report))

def reject(report, mutation, reason):
    broken = copy.deepcopy(report)
    mutation(broken)
    try:
        project(broken)
    except ValueError as error:
        assert reason in str(error), str(error)
    else:
        raise AssertionError("accepted invalid data: " + reason)

raw = subprocess.check_output([sys.argv[1]], text=True)
report = json.loads(raw)
fragment = project_report(raw)
assert fragment.keys() == {"dies", "probes"}
for source, target in zip(report["dies"], fragment["dies"]):
    assert target.keys() == DIE
    assert target["native_region_id"] == str(source["native_region_id"])
    for field in DIE - {"native_region_id", "candidates"}:
        assert target[field] == source[field]
    for original, mapped in zip(source["candidates"], target["candidates"]):
        assert mapped.keys() == CANDIDATE
        assert mapped["support_key"] == f'part:{original["parts"][0]:016d}'
        for field in CANDIDATE - {"support_key"}:
            assert mapped[field] == original[field]
probe = fragment["probes"][0]
assert probe.keys() == PROBE and probe["valid"] is True
assert probe["key"] == report["probes"][0]["key"]
assert probe["origins"] == report["probes"][0]["origins"]
assert probe["temperature_C"] == report["probes"][0]["point"]["temperature_C"]
assert probe["temperature_C"] == 340 - 273.15
# Distinct CV and part identifiers; no CV-based key.
assert report["probes"][0]["point"]["cv_id"] != report["probes"][0]["point"]["parts"][0]

# Integer boundaries and independent lists: these are schema fixtures, not a solver artifact.
fixture = copy.deepcopy(report)
fixture["dies"][0]["native_region_id"] = 2**64 - 1
fixture["dies"][0]["candidates"][0]["parts"] = [10**16 - 1]
fixture["dies"][1]["candidates"][0]["parts"] = [10**16 - 1]
fixture["probes"][0]["point"]["parts"] = [10**16 - 1]
mapped = project(fixture)
assert mapped["dies"][0]["native_region_id"] == "18446744073709551615"
assert all(d["candidates"][0]["support_key"] == "part:9999999999999999" for d in mapped["dies"])
fixture["dies"][0]["candidates"][0]["parts"] = [2**53 + 1]
assert project(fixture)["dies"][0]["candidates"][0]["support_key"] == "part:9007199254740993"

for invalid in (-1, 1.0, True, 2**64, "1"):
    reject(report, lambda r: r["dies"][0].update(native_region_id=invalid), "unsigned integer")
for invalid in (-1, 1.0, True, 2**64, "1"):
    reject(report, lambda r: r["dies"][0]["candidates"][0].update(parts=[invalid]), "unsigned integer")
reject(report, lambda r: r["dies"][0]["candidates"][0].update(parts=[10**16]), "S1 width")
for tail in (10**16, 2**64 - 1):
    reject(report, lambda r: r["dies"][0]["candidates"][0].update(parts=[5, tail]), "S1 width")
    reject(report, lambda r: r["probes"][0]["point"].update(parts=[5, tail]), "S1 width")
fixture["dies"][0]["candidates"][0]["parts"] = [5, 10**16 - 1]
fixture["probes"][0]["point"]["parts"] = [5, 10**16 - 1]
assert project(fixture)["dies"][0]["candidates"][0]["support_key"] == "part:0000000000000005"
reject(report, lambda r: r["dies"][0]["candidates"][0].update(parts=[]), "support rows")
reject(report, lambda r: r["dies"][0]["candidates"][0].update(parts=[2,1]), "ordered")
reject(report, lambda r: r["dies"][0]["candidates"][0].update(parts=r["dies"][0]["candidates"][1]["parts"]), "duplicate support")
reject(report, lambda r: r["dies"][0]["candidates"][0].update(material_side="unknown"), "identity")
reject(report, lambda r: r["dies"][0].pop("native_region_id"), "required fields")
reject(report, lambda r: r["dies"][0].update(peak_C=123), "peak inconsistent")
reject(report, lambda r: r["probes"][0].update(point=None), "unavailable probe")
reject(report, lambda r: r["probes"][0]["key"].update(frame="material"), "not represented")
reject(report, lambda r: r["probes"][0]["point"].update(xyz_um=[0,0,0]), "resolved point")
try:
    project_report('{"dies":[],"dies":[],"probes":[]}')
except ValueError as error:
    assert "duplicate JSON" in str(error)
else:
    raise AssertionError("duplicate raw member accepted")

# Independent actual structured thermal solver output, not a synthetic input report.
solved = json.loads(subprocess.check_output([sys.argv[2]], text=True))
actual = project(solved)
assert len(actual["dies"]) == 1 and actual["probes"] == []
die = actual["dies"][0]
assert len(die["candidates"]) == 6
assert abs(die["peak_C"] - (911/3 - 273.15)) < 1e-8
assert die["power_W"] == 12 and die["volume_m3"] == 12
assert die["native_region_id"] == "7"
assert "UNVERIFIED" in solved["dies"][0]["risks"]
print("S1 projection: adapter, actual solve, uint64 boundaries, list scoping and rejects passed")
