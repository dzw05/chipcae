"""Read the candidate's files independently of its importer and writer."""

from array import array
from hashlib import sha256
import json
import math
from pathlib import Path
import re
import struct
import sys


def unique(pairs):
    obj = dict(pairs)
    assert len(obj) == len(pairs), "duplicate output key"
    return obj


def read_json(path):
    assert path.is_file(), f"missing {path.name}"
    return json.loads(path.read_bytes(), object_pairs_hook=unique)


def require_missing(report, field):
    found = [item for item in report["missing"] if item["field"] == field]
    assert len(found) == 1 and found[0]["owner"].strip(), (field, found)
    assert found[0]["status"] == "UNVERIFIED", found


def isolation(report):
    assert report["schema"] == "chipcae.screen-trace-evidence/1"
    assert report["status"] == "UNVERIFIED" and report["eligible"] is False
    assert report["real_board_status"] == "UNVERIFIED"
    assert report["screen_sources"] == "UNVERIFIED"
    assert report.get("capability_version") in (None, "UNVERIFIED")
    assert report["thermal_solve_count"] == 0
    require_missing(report, "checker_lock")


def verified_bytes(root, ref):
    path = Path(ref["path"])
    assert not path.is_absolute() and root.resolve() in (root / path).resolve().parents
    data = (root / path).read_bytes()
    assert len(data) == ref["length"], path
    assert sha256(data).hexdigest() == ref["sha256"], path
    return data


def read_arrays(root, refs, manifest):
    axes = manifest["grid_m"]
    shape = [len(axes[d]) - 1 for d in "yxz"]
    types = dict(material="<u4", fraction="<f8", vertical_fraction="<f8",
                 through="|u1", direction="|u1", unconfirmed="|u1")
    expected = {name: (kind, shape) for name, kind in types.items()}
    for key, values in axes.items():
        expected[key + "_m"] = ("<f8", [len(values)])
    expected["layer_volume_m3"] = ("<f8", [len(manifest["layers"])])
    table_shape = refs["k_W_mK"]["shape"]
    assert len(table_shape) == 2 and 0 < table_shape[0] <= math.prod(shape)
    expected["k_W_mK"] = ("<f8", [table_shape[0], 3])
    assert refs.keys() == expected.keys()
    assert len({r["path"] for r in refs.values()}) == len(refs)
    data = {}
    for name, (dtype, dims) in expected.items():
        ref = refs[name]
        assert ref["shape"] == dims and ref["dtype"] == dtype and ref["order"] == "C", name
        raw = verified_bytes(root, ref)
        values = array({"<u4": "I", "<f8": "d", "|u1": "B"}[dtype])
        values.frombytes(raw)
        if sys.byteorder != "little":
            values.byteswap()
        assert len(values) == math.prod(dims), name
        if dtype == "<f8":
            assert all(map(math.isfinite, values)), name
        data[name] = values
    for key, values in axes.items():
        fmt = f"<{len(values)}d"
        assert struct.pack(fmt, *data[key + "_m"]) == struct.pack(fmt, *values), key
    assert max(data["material"]) < table_shape[0]
    assert all(v > 0 for v in data["k_W_mK"])
    assert all(0 <= v <= f <= 1 for v, f in zip(data["vertical_fraction"], data["fraction"]))
    assert max(data["through"]) <= 7
    assert max(data["direction"]) <= 1 and max(data["unconfirmed"]) <= 1
    return data


def digest(kind, payload):
    # Restricted JCS vectors: ASCII keys, safe integers, and nonintegral
    # decimal numbers in [0.01, 1). Axes use their verified f8 file digests.
    raw = json.dumps([kind, "screen-c14n/1", payload], separators=(",", ":"),
                     sort_keys=True, ensure_ascii=False, allow_nan=False)
    return sha256(raw.encode()).hexdigest()


def signatures(report, manifest):
    native = report["mapper"]
    assert native["version"] == "trace-mapping/1"
    assert native["raw_sha256"] == manifest["originals"][0]["sha256"]
    for key in ("layout_signature", "material_signature", "projection_signature"):
        assert re.fullmatch("[0-9a-f]{64}", native[key]), key
    binding = native["version"] + native["material_signature"] + native["projection_signature"]
    assert sha256(binding.encode()).hexdigest() == native["signature"]

    evidence = report["material_evidence"]
    assert evidence["applicability"].strip() and isinstance(evidence["risks"], list)
    # Leaf-local preimages, using logical identifiers and content, never paths.
    layout = {k: manifest[k] for k in ("source", "layers", "connection_source", "connections")}
    equivalent = dict(materials=sorted(manifest["materials"], key=lambda m: m["material_id"]),
                      representation=manifest["representation"])
    projection = {name: {key: ref[key] for key in ("shape", "dtype", "order", "length", "sha256")}
                  for name, ref in report["arrays"].items()}
    previous = manifest["originals"][0]["sha256"]
    for name, payload in (("layout", layout), ("equivalent", equivalent),
                          ("projection", projection), ("recovery", {})):
        if name == "recovery" and name not in manifest:
            assert evidence[name] is None
            require_missing(report, "recovery")
            break
        dependencies = [previous]
        if name == "equivalent":
            dependencies.append(manifest["material_map"]["sha256"])
        if name == "recovery":
            dependencies.append(manifest["recovery"]["sha256"])
        node = evidence[name]
        assert node["version"] == "screen-c14n/1" and node["source"].strip()
        assert node["depends_on"] == dependencies, name
        previous = digest("trace-" + name, dict(depends_on=dependencies, data=payload))
        assert node["sha256"] == previous, name


def check_output(root, manifest, report):
    for field in ("source", "originals", "authorization", "layers", "material_map",
                  "connection_source", "connections", "representation"):
        assert report[field] == manifest[field], field
    assert report["materials"] == sorted(manifest["materials"], key=lambda m: m["material_id"])
    products = report["import_products"]
    for role, filename in manifest["import_products"].items():
        assert products[role]["path"] == filename
        verified_bytes(root, products[role])
    stack = read_json(root / products["stack"]["path"])
    assert [layer["name"] for layer in stack["layers"]] == [l["layer_id"] for l in manifest["layers"]]
    assert stack["external_refs"] == [
        dict(path=products["polyset"]["path"], sha256=products["polyset"]["sha256"])]
    poly = verified_bytes(root, products["polyset"])
    assert poly[:8] == b"CCPOLY01"
    imported = [c for c in manifest["connections"] if c["ownership"] == "imported"]
    assert poly[8:16] == struct.pack("<d", 1e-7 if imported else 1e-6)
    if imported:
        assert stack["layers"][2]["copper"]["orientation"] == "vertical"
    for layer, source in zip(stack["layers"], manifest["layers"]):
        assert layer["material"] == source["material_id"]
        if source["copper_thickness_um"]:
            assert layer["copper"]["metal"] == "cu"
    arrays = read_arrays(root, report["arrays"], manifest)
    signatures(report, manifest)
    costs = report["cost"]
    for phase in ("import", "mapping", "write"):
        seconds = costs["wall_s"][phase]
        assert math.isfinite(seconds) and seconds >= 0, phase
    assert costs["cells"] == len(arrays["material"])
    assert costs["exchange_bytes"] >= sum(r["length"] for r in report["arrays"].values())
    return arrays
