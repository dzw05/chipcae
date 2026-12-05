"""Generated lid and axis-aligned ring, with assembly material membership checks."""
import copy
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from test_real_case_thermal import (driver, read_json, run_synthetic, solve_runs,
                                    source_root, write_json)


def assembly_params(root, source):
    generator = os.environ.get("SP4_FIXTURE_GENERATOR")
    importer = os.environ.get("CHIPCAE_IMPORT_EXE")
    if not generator or not Path(generator).is_file() or not importer:
        print("SKIP: assembly fixture generator/import executable missing (NEEDS-ATTENTION)")
        return None
    subprocess.run([generator, str(root), "normal"], check=True, timeout=60)
    shutil.copyfile(source / "tests/integration/ecad/data/board_2layer.xml", root / "board.xml")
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
            "mesh": {"nx": 4, "ny": 4, "levels": 0, "max_ratio": 100, "min_elems_per_layer": 1}}


def inspect_assembly(record, folder):
    import h5py
    import numpy as np
    stack = read_json(folder / "inputs/stack.json")
    regions = [region for layer in stack["layers"] for region in layer.get("regions", [])]
    parts = [region for region in regions if region.get("body") in ("lid", "stiffener")]
    assert {"lid", "stiffener"} <= {part["body"] for part in parts}, parts
    assert all("box" in part and "polygon" not in part for part in parts), parts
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


class AssemblyMaterialAcceptance(unittest.TestCase):
    def setUp(self):
        self.source = Path(__file__).resolve().parents[3]
        self.library = read_json(self.source / "schema/examples/fcbga_demo.materials.json")

    def assemble(self, library):
        """Exercise the real fixture and JSON I/O; replace only the external CLIs."""
        written = {}
        real_write_json = write_json

        def capture(path, value):
            real_write_json(path, value)
            written[path.name] = value

        with tempfile.TemporaryDirectory(prefix="chipcae-assembly-materials-") as tmp:
            root = Path(tmp)
            source = root / "source"
            demo = source / "schema/examples/fcbga_demo.materials.json"
            demo.parent.mkdir(parents=True)
            write_json(demo, library)
            board = source / "tests/integration/ecad/data/board_2layer.xml"
            board.parent.mkdir(parents=True)
            shutil.copyfile(self.source / "tests/integration/ecad/data/board_2layer.xml", board)
            # The importer supplies this layer name; STEP geometry is unused here.
            write_json(root / "board.stack.json", {"layers": [{"name": "top"}]})
            with patch.dict(os.environ, {"SP4_FIXTURE_GENERATOR": __file__,
                                         "CHIPCAE_IMPORT_EXE": "fixture-importer"}), \
                    patch.object(subprocess, "run"), \
                    patch(__name__ + ".write_json", side_effect=capture):
                params = assembly_params(root, source)
            self.assertIsNotNone(params)
            self.assertEqual(read_json(root / "materials.json"), written["materials.json"])
        # Retain the pre-serialization object to check nested copy independence.
        return written["materials.json"]

    @staticmethod
    def constant_library(library):
        """Expected pre-existing temperature truncation, independent of append rules."""
        expected = copy.deepcopy(library)
        for material in expected["materials"]:
            for section in ("elastic", "thermal_expansion"):
                table = material[section]["table"]
                table["temperatures"] = [table["temperatures"][0]]
                table["columns"] = {key: [values[0]] for key, values in table["columns"].items()}
                table.update(interpolation="constant", extrapolation="clamp")
        return expected

    def test_demo_adds_only_fr4_eq_and_preserves_existing_copper(self):
        original_ids = [material["id"] for material in self.library["materials"]]
        self.assertEqual(original_ids.count("copper"), 1)
        self.assertNotIn("fr4_eq", original_ids)
        expected = self.constant_library(self.library)
        actual = self.assemble(self.library)
        ids = [material["id"] for material in actual["materials"]]
        with self.subTest(rule="length"):
            self.assertEqual(len(actual["materials"]), len(self.library["materials"]) + 1)
        with self.subTest(rule="order"):
            self.assertEqual(ids, original_ids + ["fr4_eq"])
        with self.subTest(rule="copper preservation"):
            self.assertEqual([material for material in actual["materials"]
                              if material["id"] == "copper"],
                             [material for material in expected["materials"]
                              if material["id"] == "copper"])
        with self.subTest(rule="fr4_eq copy"):
            self.assertEqual([material for material in actual["materials"]
                              if material["id"] == "fr4_eq"],
                             [dict(copy.deepcopy(expected["materials"][0]), id="fr4_eq")])

    def test_both_existing_candidates_leave_library_unchanged(self):
        self.library["materials"].insert(
            1, dict(copy.deepcopy(self.library["materials"][-1]), id="fr4_eq"))
        self.assertEqual(self.assemble(self.library), self.constant_library(self.library))

    def test_both_missing_candidates_append_in_candidate_order(self):
        self.library["materials"] = [material for material in self.library["materials"]
                                     if material["id"] not in ("fr4_eq", "copper")]
        expected = self.constant_library(self.library)
        first = expected["materials"][0]
        expected["materials"] += [dict(copy.deepcopy(first), id="fr4_eq"),
                                  dict(copy.deepcopy(first), id="copper")]
        self.assertEqual(self.assemble(self.library), expected)

    def test_candidate_ids_are_case_sensitive(self):
        next(material for material in self.library["materials"]
             if material["id"] == "copper")["id"] = "Copper"
        expected = self.constant_library(self.library)
        first = expected["materials"][0]
        expected["materials"] += [dict(copy.deepcopy(first), id="fr4_eq"),
                                  dict(copy.deepcopy(first), id="copper")]
        self.assertEqual(self.assemble(self.library), expected)

    def test_new_material_is_a_deep_copy(self):
        actual = self.assemble(self.library)
        first = copy.deepcopy(actual["materials"][0])
        added = next(material for material in actual["materials"] if material["id"] == "fr4_eq")
        added["elastic"]["table"]["columns"]["E"].append(1)
        self.assertEqual(actual["materials"][0], first)

    def test_driver_still_rejects_duplicate_material_ids(self):
        self.library["materials"].append(copy.deepcopy(self.library["materials"][-1]))
        with self.assertRaisesRegex(driver._UsageError, "^invalid or duplicate material id$"):
            driver._material_content(self.library)


if __name__ == "__main__":
    fixture_tests = unittest.TextTestRunner(verbosity=2).run(
        unittest.defaultTestLoader.loadTestsFromTestCase(AssemblyMaterialAcceptance))
    e2e_rc = run_synthetic("assembly", source_root(), assembly_params, inspect_assembly)
    raise SystemExit(e2e_rc if fixture_tests.wasSuccessful() else 1)
