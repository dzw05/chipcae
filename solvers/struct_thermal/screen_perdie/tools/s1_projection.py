"""Project the #550 numeric report into #600 die/probe fragments only.

No result identity, attachment, publication, or acceptance envelope is created.
The caller must retain the original report and its evidence independently.
"""
import json
import math

U64_MAX = (1 << 64) - 1
SUPPORT_LIMIT = 10**16
METHOD = "cv-cell/1"


def _require(condition, path, reason):
    if not condition:
        raise ValueError(f"{path}: {reason}")


def _object(value, fields, path):
    _require(isinstance(value, dict) and fields <= value.keys(), path, "required fields missing")
    return value


def _array(value, path):
    _require(isinstance(value, list), path, "array required")
    return value


def _text(value, path):
    _require(isinstance(value, str) and bool(value), path, "nonempty text required")
    return value


def _number(value, path):
    _require(type(value) in (int, float) and abs(value) <= float.fromhex("0x1.fffffffffffffp1023")
             and math.isfinite(value), path, "finite number required")
    return value


def _xyz(value, path):
    _require(isinstance(value, list) and len(value) == 3, path, "three coordinates required")
    return [_number(x, path) for x in value]


def _u64(value, path):
    _require(type(value) is int and 0 <= value <= U64_MAX, path, "exact unsigned integer required")
    return value


def _support(parts, path):
    _array(parts, path)
    _require(bool(parts), path, "support rows required")
    rows = [_u64(row, path) for row in parts]
    _require(all(a < b for a, b in zip(rows, rows[1:])), path, "strictly ordered part rows required")
    _require(rows[0] < SUPPORT_LIMIT, path, "first support row exceeds S1 width")
    return f"part:{rows[0]:016d}"


def _identity(point, die_id, side, path):
    _object(point, {"die_id", "material_side", "read_method", "xyz_um", "cv_id",
                    "parts", "temperature_C"}, path)
    _require(point["die_id"] == die_id and point["material_side"] == side,
             path, "point identity differs from die")
    _require(point["read_method"] == METHOD, path, "unsupported read method")
    _u64(point["cv_id"], path + "/cv_id")
    return {"temperature_C": _number(point["temperature_C"], path),
            "xyz_um": _xyz(point["xyz_um"], path),
            "material_side": side,
            "support_key": _support(point["parts"], path + "/parts")}


def _project(report):
    _object(report, {"dies", "probes"}, "/")
    dies, probes, sides = [], [], {}
    for i, die in enumerate(_array(report["dies"], "/dies")):
        p = f"/dies/{i}"
        _object(die, {"die_id", "native_region_id", "peak_C", "peak_xyz_um", "power_W",
                      "volume_m3", "material_side", "read_method", "candidates", "missing"}, p)
        name = _text(die["die_id"], p)
        side = _text(die["material_side"], p)
        _require(name not in sides, p, "duplicate die")
        sides[name] = side
        _require(die["read_method"] == METHOD, p, "unsupported read method")
        _require(die["missing"] == [], p, "incomplete die report")
        candidates = [_identity(c, name, side, p + "/candidates")
                      for c in _array(die["candidates"], p)]
        keys = [c["support_key"] for c in candidates]
        _require(bool(keys) and len(keys) == len(set(keys)), p, "missing or duplicate support")
        peak = _number(die["peak_C"], p)
        xyz = _xyz(die["peak_xyz_um"], p)
        ranked = sorted(candidates, key=lambda c: (-c["temperature_C"], *c["xyz_um"],
                                                    c["material_side"], c["support_key"]))
        _require(ranked[0]["temperature_C"] == peak and ranked[0]["xyz_um"] == xyz,
                 p, "peak inconsistent with ranked candidates")
        power, volume = (_number(die[k], p) for k in ("power_W", "volume_m3"))
        _require(power >= 0 and volume > 0, p, "invalid power or volume")
        dies.append({"die_id": name, "native_region_id": str(_u64(die["native_region_id"], p)),
                     "peak_C": peak, "peak_xyz_um": xyz, "power_W": power, "volume_m3": volume,
                     "material_side": side, "read_method": METHOD, "candidates": candidates})
    _require(bool(dies) and any(d["power_W"] > 0 for d in dies), "/dies", "empty or all-zero package")
    key_fields = {"source_result_id", "die_id", "frame", "xyz_um", "material_side", "read_method"}
    for i, probe in enumerate(_array(report["probes"], "/probes")):
        p = f"/probes/{i}"
        _object(probe, {"key", "origins", "point", "missing"}, p)
        key = _object(probe["key"], key_fields, p + "/key")
        _require(key.keys() == key_fields, p, "unknown probe key field")
        for k in key_fields - {"xyz_um"}:
            _text(key[k], p)
        _require(key["frame"] == "design" and key["read_method"] == METHOD, p,
                 "material correspondence or unsupported read method is not represented by S1")
        _require(probe["missing"] == [] and probe["point"] is not None, p, "unavailable probe")
        name, side = key["die_id"], key["material_side"]
        _require(sides.get(name) == side, p, "unknown probe die or material side")
        point = _identity(probe["point"], name, side, p + "/point")
        _require(point["xyz_um"] == _xyz(key["xyz_um"], p), p, "resolved point differs from key")
        origins = [_text(x, p) for x in _array(probe["origins"], p)]
        _require(bool(origins), p, "probe origin required")
        probes.append({"key": dict(key), "temperature_C": point["temperature_C"],
                       "origins": list(origins), "valid": True})
    return {"dies": dies, "probes": probes}


def project_report(raw: str):
    """Return only #600 die/probe fragments, or raise ValueError without output."""
    def unique(items):
        out = {}
        for key, value in items:
            _require(key not in out, "/", f"duplicate JSON member {key}")
            out[key] = value
        return out

    def invalid_constant(value):
        raise ValueError(f"/: invalid number {value}")

    return _project(json.loads(raw, object_pairs_hook=unique, parse_constant=invalid_constant))
