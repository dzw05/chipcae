"""One CTest aggregate. Every case runs a fresh CLI process, including each exit 77."""

import json
import math
from pathlib import Path
import sys
import tempfile
import traceback
import xml.etree.ElementTree as ET

import evidence
import layout_integral
import measure
import reference_geometry as geometry

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "fixtures"))
import generate


def snapshot(directory):
    return {p.relative_to(directory): p.read_bytes() for p in directory.rglob("*") if p.is_file()}


class Run:
    def __init__(self, cli, work, name, mode="ring"):
        self.cli, self.work, self.name = cli, work, name
        self.source = work / "original files"
        self.manifest = generate.board(self.source, mode)
        self.calls = 0

    def launch(self, target="result", *, missing=None, error=None, duplicate=False):
        path = self.source / "manifest.json"
        text = json.dumps(self.manifest)
        if duplicate:
            text = '{"representation":"diag3",' + text[1:]
        path.write_text(text, encoding="utf-8")
        output = self.work / target
        before = snapshot(self.source)
        code, stderr = measure.invoke(self.cli, path, output, self.name, self.name == "million")
        self.calls += 1
        assert before == snapshot(self.source), "CLI modified external input"
        if error:
            status, field = error
            assert code > 0 and code != 77 and status in stderr and field in stderr, (
                f"expected rejection {status} at {field}, got exit {code}: {stderr.strip()}")
            return
        wanted = 77 if missing else 0
        assert code == wanted, f"expected exit {wanted}, got {code}: {stderr.strip()}"
        report = evidence.read_json(output / "evidence.json")
        evidence.isolation(report)
        if missing:
            evidence.require_missing(report, missing)
            assert not report.get("arrays"), "published a projection with incomplete inputs"
            assert not report.get("mapper"), "fabricated layout evidence"
            return
        # JSON round-trip normalizes the fixture's polygon tuples to lists.
        arrays = evidence.check_output(output, json.loads(text), report)
        if self.name in ("ring", "odb", "gap", "span", "scalar", "change-axes", "change-connections"):
            layout_integral.check_layout(self.source, self.manifest, arrays)
        return report, arrays


def positive(run):
    if run.name == "via":
        xml = ET.parse(run.source / "board.xml")
        diameter = float(xml.find(".//Hole").attrib["diameter"])
        wall = float(xml.find(".//Property").attrib["value"])
    report, arrays = run.launch()
    if run.name in ("ring", "odb"):
        geometry.check_ring(arrays)
    elif run.name == "via":
        geometry.check_via(arrays, diameter, wall)
    elif run.name == "span":
        geometry.check_span(arrays)
    elif run.name == "gap":
        geometry.check_gap(arrays)
        assert "未确认" in report["material_evidence"]["risks"]
    elif run.name == "order":
        geometry.check_order(arrays)
        assert "方向性未表达、需局部精算或升级" in report["material_evidence"]["risks"]
    elif run.name == "million":
        assert len(arrays["fraction"]) == 1_000_000
        geometry.volume("million L3", arrays["layer_volume_m3"][2], 500 * 100 * 10)
    else:
        raise AssertionError(f"untested geometry {run.name}")


def scalar(run):
    run.manifest["representation"] = "scalar"
    run.manifest["grid_m"]["x"][1] = math.nextafter(3e-6, math.inf)
    _, arrays = run.launch()
    geometry.check_ring(arrays)
    table = arrays["k_W_mK"]
    assert table[::3].tobytes() == table[1::3].tobytes() == table[2::3].tobytes()


def persistence(run):
    run.launch()
    first = snapshot(run.work / "result")
    run.launch()
    assert first and first == snapshot(run.work / "result"), "replay rewrote evidence"
    run.manifest["materials"][1]["k_W_mK"] = 200
    run.launch(error=("INTEGRITY_FAILED", "output"))
    assert first == snapshot(run.work / "result"), "conflict damaged prior evidence"


def invalidate(run, field):
    m = run.manifest
    rule = run.source / "recovery.json"
    rule.write_text('{"version":"synthetic/1","rule":"cell-average"}', encoding="utf-8")
    m["recovery"] = generate.file_ref(rule)
    original, old = run.launch()
    if field == "raw":
        board = run.source / "board.xml"
        board.write_bytes(board.read_bytes() + b"\n")
        m["originals"] = [generate.file_ref(board)]
    elif field == "materials":
        m["materials"][1]["k_W_mK"] = 80
    elif field == "axes":
        m["grid_m"]["x"][1] = 2e-6
    elif field == "connections":
        m["connections"][0]["last"] = "L3"
    elif field == "sequence":
        m["connections"].reverse()
    else:
        raise AssertionError(field)
    changed, new = run.launch("changed")
    first_changed = {"materials": 1, "axes": 2}.get(field, 0)
    for index, key in enumerate(("layout", "equivalent", "projection", "recovery")):
        a, b = (r["material_evidence"][key]["sha256"] for r in (original, changed))
        assert (a != b) == (index >= first_changed), (field, key)
    assert original["mapper"]["signature"] != changed["mapper"]["signature"]
    if field == "materials":
        assert old["k_W_mK"] != new["k_W_mK"]
    if field in ("connections", "axes"):
        assert old["fraction"] != new["fraction"]


def missing_input(run, key):
    m = run.manifest
    m["source"]["kind"] = "board"
    del m[key]
    if key == "originals":
        (run.source / "board.xml").unlink()
        # A previous result alongside the manifest cannot replace original artwork.
        (run.source / "result.json").write_text(
            '{"die_peak":{"D1":42,"D2":35},"temperature_K":[315.15,308.15]}', encoding="utf-8")
    elif key == "authorization":
        (run.source / "authorization.txt").unlink()
        # A stale digest must not take precedence over missing authorization.
        (run.source / "board.xml").write_bytes(b"unreadable ECAD")
    run.launch(missing=key)


# A generic error, signal, or 77 must never satisfy an invalid-input assertion.
INVALID = {
    "duplicate-key": ("representation", None),
    "unknown-field": ("extra", lambda m: m.update(extra=True)),
    "bad-schema": ("schema", lambda m: m.update(schema="chipcae.screen-case/1")),
    "empty-id": ("source", lambda m: m["source"].update(id="")),
    "empty-stack": ("layers", lambda m: m.update(layers=[])),
    "empty-materials": ("materials", lambda m: m.update(materials=[])),
    "duplicate-layer": ("layers", lambda m: m["layers"][1].update(layer_id="L1")),
    "layer-order": ("layers", lambda m: m["layers"].reverse()),
    "wrong-thickness": ("layers", lambda m: m["layers"][1].update(copper_thickness_um=9)),
    "negative-thickness": ("layers", lambda m: m["layers"][1].update(thickness_um=-10)),
    "duplicate-material": ("materials", lambda m: m["materials"].append(m["materials"][0])),
    "duplicate-connection": ("connections", lambda m: m["connections"].append(generate.column())),
    "unknown-endpoint": ("connections", lambda m: m["connections"][0].update(first="l2")),
    "unknown-metal": ("connections", lambda m: m["connections"][0].update(metal="CU")),
    "wrong-feature": ("connections", lambda m: m["connections"][0].update(feature="VIA")),
    "false-ownership": ("connections", lambda m: m["connections"][0].update(ownership="imported")),
    "unknown-ownership": ("connections", lambda m: m["connections"][0].pop("ownership")),
    "missing-section": ("connections", lambda m: m["connections"][0].pop("section")),
    "wrong-enum": ("representation", lambda m: m.update(representation="Diag3")),
    "tensor": ("representation", lambda m: m.update(representation="inplane2_kz")),
    "zero-k": ("materials", lambda m: m["materials"][0].update(k_W_mK=0)),
    "tensor-k": ("materials", lambda m: m["materials"][0].update(k_W_mK=[1, 2, 3])),
    "temperature-k": ("materials", lambda m: m["materials"][0].update(k_W_mK={"T_K": [300]})),
    "nan": ("materials", lambda m: m["materials"][0].update(k_W_mK=math.nan)),
    "inf": ("grid_m", lambda m: m["grid_m"]["x"].append(math.inf)),
    "zero-cells": ("grid_m", lambda m: m["grid_m"].update(x=[0])),
    "reversed-axis": ("grid_m", lambda m: m["grid_m"]["y"].reverse()),
    "equal-axis": ("grid_m", lambda m: m["grid_m"].update(x=[0, 0, 6e-6])),
    "missing-interface": ("grid_m", lambda m: m["grid_m"]["z"].pop(2)),
    "volume-overflow": ("grid_m", lambda m: m["grid_m"].update(x=[0, 1e200], y=[0, 1e200])),
    "volume-underflow": ("grid_m", lambda m: m["grid_m"].update(x=[0, 1e-200], y=[0, 1e-200])),
    # Exceeds the mapper's uint32 count before any cell allocation.
    "cell-overflow": ("grid_m", lambda m: m["grid_m"].update(
        x=[i * 2e-10 for i in range(30001)], y=[i * 2e-10 for i in range(30001)])),
    "length-overflow": ("originals", lambda m: m["originals"][0].update(length=2**64)),
    "logical-name": ("originals", lambda m: m["originals"].append(m["originals"][0])),
    "bad-length": ("originals", lambda m: m["originals"][0].update(length=1)),
    "bad-auth": ("authorization", lambda m: m["authorization"].update(sha256="0" * 64)),
    "bad-map": ("material_map", lambda m: m["material_map"].update(sha256="0" * 64)),
    "unmapped": ("material_map", None),
    "tamper": ("originals", None),
    "non-ecad": ("originals", None),
}


def reject(run):
    field, mutate = INVALID[run.name]
    if mutate:
        mutate(run.manifest)
    elif run.name == "tamper":
        p = run.source / "board.xml"
        p.write_bytes(p.read_bytes().replace(b'board', b'Board'))
    elif run.name == "unmapped":
        p = run.source / "map.json"
        p.write_bytes(b'{"Resin":"resin_eq"}')
        run.manifest["material_map"] = generate.file_ref(p)
    elif run.name == "non-ecad":
        p = run.source / "board.xml"
        p.write_bytes(b'{"temperature_K":[300,301]}')
        run.manifest["originals"] = [generate.file_ref(p)]
    code = "INPUT_INVALID"
    if run.name in ("bad-length", "tamper", "bad-auth", "bad-map", "logical-name"):
        code = "INTEGRITY_FAILED"
    elif run.name == "tensor":
        code = "UNSUPPORTED"
    run.launch(error=(code, field), duplicate=run.name == "duplicate-key")


def main(cli):
    if not __debug__:
        raise RuntimeError("Python assertions must be enabled")
    Path("trace-real-costs.jsonl").write_text("", encoding="utf-8")
    print("Independent ring + column union areas (um^2)", geometry.ring_areas())
    required = {"ring", "odb", "via", "via-open", "gap", "span", "order", "million", "scalar", "persistence",
                "missing-originals", "missing-authorization", "missing-connections",
                "change-raw", "change-materials", "change-axes", "change-connections",
                "change-sequence", *INVALID}
    attempted, passed = set(), set()

    def case(name, test, *args, mode="ring", calls=1):
        assert name in required and name not in attempted, name
        with tempfile.TemporaryDirectory(dir=Path.cwd()) as folder:
            run = Run(cli, Path(folder), name, mode)
            try:
                test(run, *args)
                assert run.calls == calls, f"{name} expected {calls} child runs, got {run.calls}"
            except AssertionError as exc:
                print(f"FAIL {name}: {exc}")
                if not str(exc):
                    traceback.print_exc()
            else:
                passed.add(name)
                print(f"functional OK {name}")
            if run.calls:
                attempted.add(name)

    for name in ("ring", "odb", "via", "gap", "span", "order", "million"):
        case(name, positive, mode=name)
    case("via-open", lambda run: run.launch(error=("open via endpoint contact", "contact")),
         mode="via-open")
    case("scalar", scalar)
    case("persistence", persistence, calls=3)
    for field in ("raw", "materials", "axes", "connections", "sequence"):
        case("change-" + field, invalidate, field, mode="span" if field == "sequence" else "ring",
             calls=2)
    for key in ("originals", "authorization", "connections"):
        case("missing-" + key, missing_input, key)
    for name in INVALID:
        case(name, reject)

    print(f"functional cases attempted={len(attempted)}/{len(required)} passed={len(passed)}")
    print("UNVERIFIED real board, copper volume and connectivity; eligible=false. "
          "Checker locks pending independent review and dual signoff.")
    assert required and attempted == required, f"unexecuted cases: {required - attempted}"
    return 0 if passed == required else 1


if __name__ == "__main__":
    sys.exit(main(Path(sys.argv[1]).resolve()))
