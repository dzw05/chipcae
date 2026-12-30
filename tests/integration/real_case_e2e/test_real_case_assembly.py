"""Generated lid and axis-aligned ring, with assembly material membership checks."""
import copy
import os
from pathlib import Path
import shutil
import subprocess

from test_real_case_thermal import (driver, read_json, run_synthetic, solve_runs,
                                    source_root, write_json)


ORIENTED_BOARD = "tests/integration/real_case_e2e/data/board_2layer_oriented.xml"
LEGACY_BOARD = "tests/integration/ecad/data/board_2layer.xml"
ORIENTATION_EDITS = (('<Layer name="F.Cu" layerFunction="SIGNAL" side="INTERNAL"',
                      '<Layer name="F.Cu" layerFunction="SIGNAL" side="BOTTOM"'),
                     ('<Layer name="B.Cu" layerFunction="SIGNAL" side="INTERNAL"',
                      '<Layer name="B.Cu" layerFunction="SIGNAL" side="TOP"'))


def oriented_board_text(source):
    """The committed data/board_2layer_oriented.xml, derived from the frozen board (two side marks)."""
    text = (source / LEGACY_BOARD).read_text(encoding="utf-8")
    for before, after in ORIENTATION_EDITS:
        assert text.count(before) == 1, before
        text = text.replace(before, after)
    return text


def assert_oriented_board_equivalent(root, source, importer):
    """The oriented fixture differs from the frozen board only in the two outer Layer/@side marks and
    imports to byte-identical stack and polyset outputs (same layer order, thickness, materials,
    copper geometry and therefore the same top attachment face); only the orientation warning goes."""
    expected = oriented_board_text(source)
    assert (source / ORIENTED_BOARD).read_text(encoding="utf-8") == expected, "oriented fixture drifted"
    assert (root / "board.xml").read_text(encoding="utf-8") == expected, "board.xml is not the oriented fixture"
    reference = root / "legacy-board"
    reference.mkdir()
    shutil.copyfile(source / LEGACY_BOARD, reference / "board.xml")
    subprocess.run([importer, str(reference / "board.xml"), "-o", str(reference / "board.stack.json"),
                    "--polyset", str(reference / "board.polyset"), "--material-map", str(root / "map.json")],
                   check=True, timeout=60)
    for name in ("board.stack.json", "board.polyset", "import_report.json"):
        assert (root / name).read_bytes() == (reference / name).read_bytes(), name
    layers, legacy_layers = read_json(root / "import_layers.json"), read_json(reference / "import_layers.json")
    assert layers["warnings"] == [], layers["warnings"]
    assert any("ORIENTATION_UNVERIFIED" in w for w in legacy_layers["warnings"]), legacy_layers["warnings"]
    assert dict(layers, warnings=None) == dict(legacy_layers, warnings=None)
    shutil.rmtree(reference)


def assembly_params(root, source):
    generator = os.environ.get("SP4_FIXTURE_GENERATOR")
    importer = os.environ.get("CHIPCAE_IMPORT_EXE")
    if not generator or not Path(generator).is_file() or not importer:
        print("SKIP: assembly fixture generator/import executable missing (NEEDS-ATTENTION)")
        return None
    subprocess.run([generator, str(root), "normal"], check=True, timeout=60)
    # Oriented copy of the frozen board_2layer.xml (see data/README.md): the frozen fixture has only
    # INTERNAL sides, which the formal A1 orientation gate rejects; it is kept unchanged.
    (root / "board.xml").write_text(oriented_board_text(source), encoding="utf-8")
    write_json(root / "map.json", {"FR4": "fr4_eq", "copper": "copper"})
    library = read_json(source / "schema/examples/fcbga_demo.materials.json")
    for material in library["materials"]:
        for section in ("elastic", "thermal_expansion"):
            table = material[section]["table"]
            table["temperatures"] = table["temperatures"][:1]
            table["columns"] = {key: values[:1] for key, values in table["columns"].items()}
            table.update(interpolation="constant", extrapolation="clamp")
    for name in ("fr4_eq", "copper"):
        if any(material["id"] == name for material in library["materials"]):
            continue
        library["materials"].append(dict(copy.deepcopy(library["materials"][0]), id=name))
    write_json(root / "materials.json", library)
    subprocess.run([importer, str(root / "board.xml"), "-o", str(root / "board.stack.json"),
                    "--polyset", str(root / "board.polyset"), "--material-map", str(root / "map.json")],
                   check=True, timeout=60)
    top = read_json(root / "board.stack.json")["layers"][-1]["name"]
    document = {"schema": "chipcae.assembly/0.1",
                "board": {"path": "board.xml", "format": "ipc2581", "material_map": "map.json"},
                "materials": "materials.json", "parts": [
                    {"id": part, "step": part + ".step", "material": "copper",
                     "placement": {"attach": "layer:" + top + "@top"}}
                    for part in ("lid", "stiffener")]}
    write_json(root / "assembly.json", document)
    return {"case_id": "generated-assembly", "data_class": "synthetic",
            "input": str(root / "assembly.json"), "material_map": None, "materials": None,
            "linear": {"preconditioner": "gamg", "rtol": 1e-12},
            "mesh": {"nx": 4, "ny": 4, "levels": 0, "max_ratio": 100, "min_elems_per_layer": 1}}


def oriented_assembly_params(root, source):
    """E2E entry: assembly_params plus the oriented-fixture equivalence checks against the frozen board."""
    params = assembly_params(root, source)
    if params is None:
        return None
    assert_oriented_board_equivalent(root, source, os.environ["CHIPCAE_IMPORT_EXE"])
    top = read_json(root / "board.stack.json")["layers"][-1]["name"]
    assert top == "B.Cu", top
    return params


def assert_parts_are_boxes(parts):
    assert all(
        "box" in part["footprint"] and "polygon" not in part["footprint"]
        for part in parts
    ), parts


def inspect_assembly(record, folder):
    import h5py
    import numpy as np
    stack = read_json(folder / "inputs/stack.json")
    regions = [region for layer in stack["layers"] for region in layer.get("regions", [])]
    parts = [region for region in regions if region.get("body") in ("lid", "stiffener")]
    assert {"lid", "stiffener"} <= {part["body"] for part in parts}, parts
    assert_parts_are_boxes(parts)
    manifest = read_json(folder / "np1_r1/manifest.json")
    with h5py.File(folder / "np1_r1" / manifest["steps"][0]["file"]) as output:
        names = output["VTKHDF/hex/FieldData/material_names"].asstr()[...].tolist()
        ids = output["VTKHDF/hex/CellData/material_id"][...]
        assert {"copper", "fr4_eq"} <= {names[int(i) - 1] for i in ids}, (names, ids)
        assert np.sum(output["VTKHDF/cut/NumberOfCells"][...]) == 0
    assert isinstance(record["assembly"]["welded_interfaces"], int)
    if driver.readiness("warpage", source_root())[0]:
        assert record["checks"]["W4"] is True
        uniform = [(case, out, m) for case, out, m in solve_runs(record)
                   if len(case.get("loads", [])) == 2
                   and {load.get("target") for load in case["loads"]} == {"face:zmin", "face:zmax"}
                   and all(load.get("type") == "fixed_temperature"
                           and load.get("T") == case["physics"][1]["T_ref"] for load in case["loads"])]
        assert uniform, "assembly W4 requires a uniform T_ref solve"
        for _, out, m in uniform:
            assert next(q["value"] for q in m["summary"] if q["name"] == "warpage_pv") == 0
            with h5py.File(out / m["steps"][0]["file"]) as output:
                for block in ("hex", "cut"):
                    assert np.all(output["VTKHDF/" + block + "/PointData/U"][...] == 0)


if __name__ == "__main__":
    raise SystemExit(run_synthetic("assembly", source_root(), oriented_assembly_params, inspect_assembly))
