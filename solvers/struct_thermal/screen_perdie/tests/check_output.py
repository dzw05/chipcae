"""Independent checks on serialized audit-data §6 records. Run by CTest."""
import hashlib
import json
import math
import re
import resource
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def near(value, expected, field):
    # Auxiliary synthetic arithmetic only. This is not a checker tolerance.
    require(type(value) in (int, float) and math.isfinite(value)
            and abs(value - expected) <= 1e-10, f"{field}: expected {expected}, got {value}")


def bits(value, expected):
    require(struct.pack("<d", value) == struct.pack("<d", expected),
            f"binary64 round trip changed {expected!r} to {value!r}")


def coordinates(actual, expected):
    require(len(actual) == 3, "expected xyz")
    for a, b in zip(actual, expected):
        near(a, b, "position (um)")


def fields(record, names):
    require(set(record) == set(names.split()), f"wrong fields {list(record)}")


def unique(pairs):
    result = dict(pairs)
    require(len(pairs) == len(result), "duplicate output key")
    return result


def finite(value):
    raise AssertionError(f"nonfinite JSON number {value}")


def read(path):
    return json.loads(path.read_bytes(), object_pairs_hook=unique, parse_constant=finite)


def dies(data, ids=("D1",)):
    rows = data["dies"]
    actual = [row["die_id"] for row in rows]
    require(actual == list(ids), f"expected die order {ids}, got {actual}")
    for row in rows:
        fields(row, "die_id native_region_id material_side read_method power_W volume_m3 "
                    "integrated_power_W peak_C mean_C peak_rise_ambient_K mean_rise_ambient_K "
                    "peak_xyz_um candidates outside_spot missing risks")
        require(row["read_method"] == "cv-cell/1", "wrong die read_method")
        require(type(row["native_region_id"]) is int, "wrong native region type")
        require(isinstance(row["risks"], list) and isinstance(row["missing"], list),
                "missing evidence lists")
        fields(row["outside_spot"], "volume_m3 peak reason")
    return rows


def point(p, cv, parts, xyz, temp, die="D1", side="Si-A"):
    fields(p, "die_id material_side read_method xyz_um cv_id parts temperature_C rise_ambient_K")
    require((p["die_id"], p["material_side"], p["read_method"]) == (die, side, "cv-cell/1"),
            f"wrong point identity {p}")
    require(type(p["cv_id"]) is int and p["cv_id"] == cv and p["parts"] == parts
            and all(type(i) is int for i in p["parts"]), f"wrong CV or support {p}")
    coordinates(p["xyz_um"], xyz)
    near(p["temperature_C"], temp, "temperature_C")
    near(p["rise_ambient_K"], temp - 35, "rise_ambient_K")


def volume(row, um3):
    # Compare in fixture units, so a missing microscopic volume cannot pass.
    if um3 > 1000:
        near(row["volume_m3"] / 1e-12, um3 / 1e6, "volume (10^6 um^3)")
    else:
        near(row["volume_m3"] / 1e-18, um3, "volume (um^3)")


def audit(data, values):
    evidence = data["evidence"]
    fields(evidence, "field_sha256 metrics")
    raw = b"".join(struct.pack("<d", t) for t in values)
    require(evidence["field_sha256"] == hashlib.sha256(raw).hexdigest(),
            "digest must cover absolute K in part order")
    keys = []
    for metric in evidence["metrics"]:
        fields(metric, "die_id metric source position_ambiguous coverage risks missing next_action")
        keys.append((metric["die_id"], metric["metric"]))
        require("UNVERIFIED" in metric["risks"], "unverified evidence promoted")
    require(keys and keys == sorted(set(keys)), "unordered or duplicate metric keys")


def rectangles(data):
    row, = dies(data)
    audit(data, [310, 330, 321, 320])
    outside = row["outside_spot"]
    volume(outside, 9)
    point(outside["peak"], 1, [2], (3, 0.5, 0.5), 47.85)
    require([p["cv_id"] for p in row["candidates"]] == [2, 1, 3, 0], "lost covered peak")


def mapped(data):
    value = probe(data, ["mapped"], [4, 5, 6], frame="material", side="old-side")
    point(value, 1, [0, 1], (1, 0.5, 0.5), 44.85)
    audit(data, [318, 307])
    require(any(m["die_id"] == "D1" and m["position_ambiguous"] is True
                for m in data["evidence"]["metrics"]), "no mapped ambiguity evidence")


def material_history(data):
    value = probe(data, ["stored"], [4, 5, 6], frame="material", side="old-side")
    point(value, 1, [0, 1], (1, 0.5, 0.5), 44.85)
    probe(data, ["incomplete"], [4, 5, 6], frame="material", side="old-side",
          result="unresolved", missing=True)


def escaped(data):
    name = 'D\\"\n'
    row, = dies(data, (name,))
    require(row["candidates"][0]["die_id"] == name, "escaped candidate id was changed")


def weighted(data):
    row, = dies(data)
    volume(row, 4)
    near(row["mean_C"], 41.85, "mean_C (315 K)")
    near(row["mean_rise_ambient_K"], 6.85, "mean rise")
    near(row["peak_C"], 46.85, "peak_C (320 K)")
    near(row["peak_rise_ambient_K"], 11.85, "peak rise")
    coordinates(row["peak_xyz_um"], (2.5, 0.5, 0.5))
    hot, cold = row["candidates"]
    point(hot, 1, [1], (2.5, 0.5, 0.5), 46.85)
    point(cold, 0, [0], (0.5, 0.5, 0.5), 26.85)
    outside = row["outside_spot"]
    volume(outside, 3)
    require(outside["peak"] == hot, "peak outside the source was lost")


def ownership(data):
    rows = dies(data, ("D1", "D2", "d1", "片"))
    expected = [
        (7, "Si-A", 1, (80, 80, 60), 60, 0.08, math.nextafter(0.08, 1.0)),
        (3, "Si-B", 4, (240, 80, 60), 45.85, 0, 0),
        (11, "Si-C", 2, (80, 80, 100), 43.85, 0.02, 0.02),
        (2, "Si-D", 3, (240, 80, 20), 71.85, 0.01, 0.01),
    ]
    for row, (region, side, cv, xyz, temp, power, actual) in zip(rows, expected):
        require((row["native_region_id"], row["material_side"]) == (region, side),
                f"wrong owner for {row['die_id']}")
        volume(row, 1024000)
        bits(row["power_W"], power)
        bits(row["integrated_power_W"], actual)
        near(row["mean_C"], temp, "mean")
        near(row["peak_C"], temp, "peak")
        coordinates(row["peak_xyz_um"], xyz)
        candidate, = row["candidates"]
        point(candidate, cv, [cv], xyz, temp, row["die_id"], side)


def ties(data):
    row, = dies(data)
    require(any(m["position_ambiguous"] for m in data["evidence"]["metrics"]), "lost tied peak evidence")
    a, b, almost, cold = row["candidates"]
    point(a, 2, [1], (0.5, 1.5, 0.5), 46.85)
    point(b, 1, [2], (1.5, 0.5, 0.5), 46.85)
    point(almost, 0, [0], (0.5, 0.5, 0.5), 46.85)
    point(cold, 3, [3], (1.5, 1.5, 0.5), 26.85)
    require(almost["temperature_C"] < b["temperature_C"], "rounded away near tie")
    coordinates(row["peak_xyz_um"], a["xyz_um"])
    require(row["outside_spot"]["peak"] == a, "no-spot tie order changed")


def multipart(data):
    row, = dies(data)
    volume(row, 3)
    audit(data, [320, 300, 320])
    require(any("first part" in r for r in row["risks"]), "no multipart fallback explanation")
    near(row["mean_C"], 40.18333333333333, "multipart CV counted twice")
    coordinates(row["peak_xyz_um"], (0.5, 0.5, 0.5))
    hot, cold = row["candidates"]
    point(hot, 0, [0, 2], (0.5, 0.5, 0.5), 46.85)
    point(cold, 1, [1], (1.5, 0.5, 0.5), 26.85)
    require(row["risks"] or row["missing"], "missing first-part fallback reason")


def outside(data, remaining, x):
    row, = dies(data)
    volume(row, 100)
    near(row["mean_C"], 60, "333.15 K mean")
    near(row["peak_C"], 60, "333.15 K peak")
    near(row["mean_rise_ambient_K"], 25, "ambient mean rise")
    near(row["peak_rise_ambient_K"], 25, "ambient peak rise")
    peak, = row["candidates"]
    point(peak, 0, [0], (5, 5, 0.5), 60)
    outer = row["outside_spot"]
    volume(outer, remaining)
    if remaining:
        require(outer["reason"] is None, "unexpected missing outside support")
        point(outer["peak"], 0, [0], (x, 5, 0.5), 60)
    else:
        require(outer["peak"] is None and isinstance(outer["reason"], str)
                and outer["reason"].strip(), "full coverage needs a null peak and reason")


def probe(data, origins, xyz, *, side="Si-A", frame="design", result="old", missing=False):
    matches = [p for p in data["probes"] if p["origins"] == origins]
    require(len(matches) == 1, f"expected one probe for {origins}, got {len(matches)}")
    p = matches[0]
    fields(p, "key origins point missing")
    require(p["key"] == dict(source_result_id=result, die_id="D1", frame=frame,
                             xyz_um=xyz, material_side=side, read_method="cv-cell/1"),
            f"changed probe key {p['key']}")
    if missing:
        require(p["point"] is None, "substituted an unavailable point")
        reason, = p["missing"]
        fields(reason, "field code reason")
        require(reason["code"] == "POINT_MISSING" and reason["reason"] and reason["field"],
                "expected POINT_MISSING with field and reason")
    else:
        require(p["point"] is not None and not p["missing"], "lost readable point")
    return p["point"]


def probes(data):
    row, = dies(data)
    near(row["peak_C"], 44.85, "readable peak with missing points")
    require(len(data["probes"]) == 3, "duplicate keys were not coalesced")
    require([p["origins"] for p in data["probes"]] ==
            [["a", "z"], ["wrong-side"], ["no-correspondence"]], "incorrect full probe order")
    xyz = [1, 0.5, 0.5]
    point(probe(data, ["a", "z"], xyz), 1, [0, 1], xyz, 44.85)
    probe(data, ["wrong-side"], xyz, side="Si-B", missing=True)
    probe(data, ["no-correspondence"], xyz, frame="material", missing=True)
    require(any(m["die_id"] == "D1" and m["position_ambiguous"] is True
                for m in data["evidence"]["metrics"]), "no ambiguity evidence")


def history(data):
    require(len(data["probes"]) == 3, "expected saved and both absent keys")
    xyz = [0.5, 0.5, 0.5]
    saved = probe(data, ["saved"], xyz)
    point(saved, 0, [1], xyz, 60.63768216846236)
    bits(saved["temperature_C"], 60.63768216846236)
    bits(saved["rise_ambient_K"], 25.637682168462362)
    probe(data, ["unstored"], [1.5, 0.5, 0.5], missing=True)
    probe(data, ["other-result"], xyz, result="another", missing=True)


# The million equal-temperature candidates sort by (x, y, z). Decode one
# object at a time and keep the surrounding die record for ordinary checks.
def million(path):
    decoder = json.JSONDecoder(object_pairs_hook=unique, parse_constant=finite)
    with path.open(encoding="utf-8") as stream:
        head = stream.read(65536)
        start = re.search(r'"candidates"\s*:\s*\[', head)
        require(start, "expected 1,000,000 candidates, no candidate array found")
        prefix = head[:start.end()]
        buf = head[start.end():]
        cursor = 0
        for e in range(1_000_000):
            if len(buf) - cursor < 4096:
                buf = buf[cursor:] + stream.read(65536)
                cursor = 0
            delimiter = re.compile(r"\s*,\s*" if e else r"\s*").match(buf, cursor)
            require(delimiter, f"missing candidate {e}")
            p, cursor = decoder.raw_decode(buf, delimiter.end())
            i, rem = divmod(e, 10_000)
            j, k = divmod(rem, 100)
            point(p, (j * 100 + i) * 100 + k, [e], (i + 0.5, j + 0.5, k + 0.5), 41.85)
        rest = buf[cursor:] + stream.read(65536)
        require(not stream.read(1) and rest.lstrip().startswith("]"), "extra candidates")
        row, = dies(json.loads(prefix + rest, object_pairs_hook=unique, parse_constant=finite))
        volume(row, 1_000_000)
        near(row["mean_C"], 41.85, "million-cell mean")


# Independent execution manifest. A missing branch or an empty runner must
# fail even if the executable exits successfully.
DIRECT = set("""
    index reference bad-reference rise moved cell-crossing temperature-only below equal above cooling
    valid-field cross-region-cv empty-dies missing-layer missing-material missing-side duplicate-die
    duplicate-support duplicate-region missing-support wrong-region cross-boundary
    bad-cv wrong-inverse bad-offset truncated-field truncated-source nonmonotone-axis
    nan-temperature infinite-power zero-volume negative-volume dimension-overflow
    sum-overflow unpermuted
    wrong-kind negative-absolute nonfinite-centroid wrong-volume wrong-centroid
    off-axis duplicate-side duplicate-spot spot-outside spot-inf
    negative-injection invalid-utf8 invalid-subcell missing-input bad-csr-row wrong-layout-tag
    overflow-reference double-normalization bad-prototype tied-diagnostic changed-side
    bad-sink bad-scratch bad-request duplicate-saved
""".split())
REPORTS = {
    "weighted": weighted, "ownership": ownership, "reordered": ownership,
    "ties": ties, "ties-wide": ties, "multipart": multipart,
    "no-spots": lambda data: outside(data, 100, 5),
    "union": lambda data: outside(data, 20, 9),
    "covered": lambda data: outside(data, 0, None),
    "probes": probes, "probes-wide": probes, "history": history, "mapped": mapped, "escaped": escaped,
    "material-history": material_history,
    "rectangles": rectangles, "rectangles-reversed": rectangles,
}
REQUIRED = DIRECT | REPORTS.keys() | {"million"}


def coverage(names):
    actual = set(names)
    require(names and len(names) == len(actual) and actual == REQUIRED,
            f"missing={sorted(REQUIRED - actual)}, extra={sorted(actual - REQUIRED)}, "
            f"duplicates={len(names)-len(actual)}")


def must_fail(check, name):
    try:
        check()
    except AssertionError:
        return
    raise AssertionError(f"checker accepted {name}")


def check_harness():
    coverage(list(REQUIRED))
    must_fail(lambda: coverage([]), "zero cases")
    must_fail(lambda: coverage(list(REQUIRED - {"moved"})), "omitted moved-spot branch")
    sample = dict(die_id="D1", material_side="Si-A", read_method="cv-cell/1",
                  xyz_um=[9, 5, 0.5], cv_id=0, parts=[0], temperature_C=60, rise_ambient_K=25)
    point(sample, 0, [0], (9, 5, 0.5), 60)
    must_fail(lambda: point(sample, 0, [0], (8, 5, 0.5), 60), "corrupted expected centroid")
    for wrong in (70, 50):
        must_fail(lambda: point(sample, 0, [0], (9, 5, 0.5), wrong), "wrong reference")


def check_run(exe, directory):
    start = time.monotonic()
    run = subprocess.run([exe, str(directory)], stdout=subprocess.PIPE, check=False)
    seconds = time.monotonic() - start
    peak = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss
    peak_bytes = peak if sys.platform == "darwin" else peak * 1024
    output_bytes = sum(p.stat().st_size for p in directory.glob("*.json"))
    print(f"synthetic only, formal checks UNVERIFIED, eligible=false child exit={run.returncode} "
          f"wall_s={seconds:.6f} peak_rss_bytes={peak_bytes} max_input_cells=1000000 "
          f"output_bytes={output_bytes} exchange_bytes={output_bytes + len(run.stdout)}")
    errors = []
    names = []
    for line in run.stdout.decode().splitlines():
        status, name, *message = line.split(" ", 2)
        names.append(name)
        if status != "OK":
            errors.append(f"{name}: {' '.join(message)}")
    coverage(names)
    if run.returncode != int(bool(errors)):
        errors.append(f"driver status disagrees with case results: {run.returncode}")
    if peak_bytes > 1_000_000_000:
        errors.append("synthetic process exceeds 1,000,000,000 B")
    for name, check in REPORTS.items():
        path = directory / (name + ".json")
        try:
            check(read(path))
        except (AssertionError, ValueError, TypeError, KeyError, OSError) as exc:
            errors.append(f"{name}: {exc}")
    try:
        million(directory / "million.json")
    except (AssertionError, ValueError, TypeError, KeyError, OSError) as exc:
        errors.append(f"million: {exc}")
    for first, second in (("ties", "ties-wide"), ("ownership", "reordered"),
                          ("rectangles", "rectangles-reversed"), ("probes", "probes-wide")):
        if (directory / (first + ".json")).read_bytes() != (directory / (second + ".json")).read_bytes():
            errors.append(f"{first} and {second}: different ordered output")
    for error in errors:
        print(f"FAIL {error}")
    print(f"{len(names)} cases executed, {len(errors)} failures")
    return int(bool(errors))


if __name__ == "__main__":
    check_harness()
    with tempfile.TemporaryDirectory(dir=".") as tmp:
        sys.exit(check_run(sys.argv[1], Path(tmp)))
