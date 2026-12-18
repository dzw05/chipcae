"""Exercise symmetric stack grading through FVM conduction and Q2/VEM warpage."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest

import h5py
import numpy as np

# The product CLI tests share the binary event decoder. test_product_cli runs on import.
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "integration" / "fvm_case_e2e"))
from fvm_case_util import decode_events


FIXTURE = Path(__file__).resolve().parents[1] / "fixtures" / "via-vertical-mixing" / "inputs.json"
INPUTS = json.loads(FIXTURE.read_text(encoding="utf-8"))
PLATE = INPUTS["kz_plate"]
MATERIALS = INPUTS["materials"][PLATE["material"]]
LX, LY, SINGLE_H = PLATE["lx_m"], PLATE["ly_m"], PLATE["thickness_m"]
# Keep the fixture footprint and the single-layer thickness. In the three-layer
# stack the smallest monotone cell is .8*H/63 high. A 4 mm stack brings its
# width/height from 394 to 98.4 while retaining all ten cells through the stack
# and the default GAMG iteration budget.
H = 4 * SINGLE_H
REFERENCE = PLATE["T_cold_K"]
RISE = 3.0
COORD_TOL = 1e-12
DISPLACEMENT_TOL = 2e-8
VOLUME_TOL = 2e-11


def table(columns):
    return {"temperatures": [REFERENCE],
            "columns": {key: [value] for key, value in columns.items()},
            "interpolation": "constant", "extrapolation": "clamp"}


def material(props):
    return {
        "id": props["id"], "schema_version": "1", "unit_system": "SI",
        "model": "thermo_elastic", "density": 1, "conductivity": props["k"],
        "elastic": {"symmetry": "isotropic", "table": table({"E": props["E"], "nu": props["nu"]})},
        "thermal_expansion": {"symmetry": "isotropic", "cte_type": "tangent",
                              "stress_free_temperature": REFERENCE,
                              "table": table({"alpha": props["alpha"]})},
        "provenance": {"source_type": "illustrative", "confidence": "illustrative"},
    }


def stack(mode="symmetric", *, cut=False, single=False, top="matrix"):
    outline = {"box": [0, 0, LX, LY]}
    if cut:
        outline["polygon"] = [[0, 0], [LX, 0], [LX, .8 * LY], [.8 * LX, LY], [0, LY]]
    core = {"name": "core", "kind": "Explicit", "material": "matrix",
            "thickness": SINGLE_H if single else .8 * H, "n_elem_min": 6,
            "grading": 2.0}
    if mode is not None:
        core["grading_mode"] = mode
    skin = {"kind": "Explicit", "thickness": .1 * H, "n_elem_min": 2, "grading": 1}
    layers = [core] if single else [
        {**skin, "name": "bottom", "material": "matrix"},
        core,
        {**skin, "name": "top", "material": top},
    ]
    return {"id": "graded-plate", "unit": "m", "symmetry": "none",
            "package_type": "FCBGA", "outline": outline, "layers": layers}


def isothermal_loads(cut):
    temperature = REFERENCE + RISE
    loads = [{"type": "fixed_temperature", "target": f"face:{face}", "T": temperature}
             for face in ("xmin", "xmax", "ymin", "ymax", "zmin", "zmax")]
    if cut:
        # Embedded Dirichlet is unsupported. A Robin boundary at the same ambient
        # temperature preserves the exact constant solution on the chamfer.
        loads.append({"type": "convection", "target": "boundary:embedded",
                      "h": MATERIALS["matrix"]["k"] / H, "T_inf": temperature})
    return loads


def read_fields(step):
    blocks = []

    def visit(name, node):
        if not isinstance(node, h5py.Group) or "Points" not in node:
            return
        points = np.asarray(node["Points"]).reshape(-1, 3)
        if not points.size:  # VTKHDF also writes empty partition templates.
            return
        displacement = np.asarray(node["PointData/U"]).reshape(-1, 3)
        temperature = np.asarray(node["PointData/T"]).ravel()
        volumes = np.asarray(node["CellData/volume"]).ravel()
        kinds = np.asarray(node["CellData/cell_kind"]).ravel()
        assert len(points) == len(displacement) == len(temperature), name
        assert volumes.size == kinds.size > 0 and np.all(volumes > 0), name
        for field, values in (("Points", points), ("U", displacement),
                              ("T", temperature), ("volume", volumes)):
            assert np.isfinite(values).all(), f"nonfinite {name}/{field}"
        blocks.append((points, displacement, temperature, volumes, kinds))

    with h5py.File(step, "r") as h5:
        h5.visititems(visit)
    assert blocks, "missing nonempty physical results"
    return tuple(np.concatenate(parts) for parts in zip(*blocks))


def core_widths(points, bottom, top):
    z = np.sort(points[:, 2])
    z = z[np.r_[True, np.diff(z) > COORD_TOL]]
    z = z[(z >= bottom - COORD_TOL) & (z <= top + COORD_TOL)]
    assert len(z) == 7, f"expected seven core vertex planes, got {z}"
    np.testing.assert_allclose(z[[0, -1]], [bottom, top], atol=COORD_TOL, rtol=0)
    dz = np.diff(z)
    assert np.all(dz > 0), dz
    return dz


def check_symmetric(points, bottom, top):
    dz = core_widths(points, bottom, top)
    np.testing.assert_allclose(dz, dz[::-1], atol=COORD_TOL, rtol=0)
    assert dz.max() > 1.1 * dz[0], dz
    ratios = np.maximum(dz[1:] / dz[:-1], dz[:-1] / dz[1:])
    assert ratios.max() <= 2.0 + 1e-12, ratios
    expected = (top - bottom) / 14 * np.array([1, 2, 4, 4, 2, 1])
    np.testing.assert_allclose(dz, expected, atol=COORD_TOL, rtol=0)


def center_deflection(points, displacement):
    def top_uz(x, y):
        mask = np.all(np.abs(points - [x, y, H]) <= COORD_TOL, axis=1)
        values = displacement[mask]
        assert len(values), f"missing top point at {(x, y)}"
        assert np.ptp(values, axis=0).max() <= DISPLACEMENT_TOL, values
        return values[:, 2].mean()

    # Subtracting the four-corner plane at its center cancels rigid tilt and translation.
    corners = [top_uz(x, y) for x in (0, LX) for y in (0, LY)]
    return top_uz(LX / 2, LY / 2) - np.mean(corners)


class SymmetricThermalWarpage(unittest.TestCase):
    @classmethod
    def tearDownClass(cls):
        if sys.platform in ("linux", "darwin"):
            import resource
            peak = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss
            peak_mib = peak / (1024 if sys.platform == "linux" else 1024**2)
            print(f"child peak RSS={peak_mib:.2f} MiB", flush=True)
            if peak_mib >= 256:
                raise AssertionError(f"child peak RSS must be below 256 MiB, got {peak_mib:.2f} MiB")

    def invoke(self, geometry, loads, order):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        profile = {"schema": "chipcae.run_profile/1.0", "ranks": 1, "backend": "cpu", "gpus": 0}
        names = sorted({layer["material"] for layer in geometry["layers"]})
        library = {"schema": "chipcae.material_library/1",
                   "materials": [material(MATERIALS[name]) for name in names]}
        case = {
            "schema": "chipcae.case/1.0", "stack": {"ref": "stack.json"},
            "materials": {"ref": "materials.json"}, "x-vem-order": order,
            "mesh": {"type": "aligned_cartesian_cut", "nx": 2, "ny": 2,
                     "levels": 1, "min_elems_per_layer": 2, "max_ratio": 10},
            "physics": [{"id": "thermal", "solver": "fvm.conduction", "mode": "steady"},
                        {"id": "mech", "solver": "fem_vem.solid", "temp_from": "thermal",
                         "T_ref": REFERENCE}],
            "loads": loads, "constraints": {"rigid": "3-2-1"},
            "solver": {"linear": {"preconditioner": "gamg"}}, "output": {"format": "vtkhdf"},
        }
        for name, data in (("case", case), ("stack", geometry),
                           ("materials", library), ("profile", profile)):
            (root / f"{name}.json").write_text(json.dumps(data), encoding="utf-8")
        output = root / "output"
        start = time.monotonic()
        result = subprocess.run([self.executable, "--case", str(root / "case.json"),
                                 "--profile", str(root / "profile.json"), "--out", str(output)],
                                capture_output=True, text=True, timeout=45)
        elapsed = time.monotonic() - start
        core = next(layer for layer in geometry["layers"] if layer["name"] == "core")
        print(f"{self._testMethodName} order={order} mode={core.get('grading_mode', 'omitted')} "
              f"grading={core['grading']} exit={result.returncode} elapsed={elapsed:.3f}s",
              flush=True)
        self.assertLess(elapsed, 10.0, "each CLI run must finish in under 10 s")
        return result, output

    def solve(self, geometry, loads, order=2):
        result, output = self.invoke(geometry, loads, order)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        events = decode_events((output / "events.bin").read_bytes())
        lines = [event["text"] for event in events if event["kind"] == 20]

        def linear_record(stage):
            records = [json.loads(line.split(" ", 1)[1]) for line in lines
                       if line.startswith(stage + " ")]
            self.assertEqual(len(records), 1, (stage, lines))
            return records[0]

        thermal = linear_record("FVM_LINEAR")
        self.assertEqual(thermal["field"], "thermal")
        self.assertEqual(thermal["pc"], "gamg")
        solid = linear_record("VEM_LINEAR")
        self.assertEqual(solid["order"], order)
        self.assertEqual(solid["pc_requested"], "gamg")
        self.assertEqual(solid["pc_used"], "gamg")
        self.assertGreater(solid["reason"], 0, solid)
        iterations = [point["iteration"] for event in events for point in event.get("points", ())
                      if point["solver"] == "fem_vem.solid"]
        self.assertTrue(iterations, "missing fem_vem.solid residual batch")
        print(f"GAMG iterations thermal={thermal['its']} solid={iterations[-1]}")
        return read_fields(output / "out" / "step-0.vtkhdf")

    def check_expansion(self, order, *, cut):
        geometry = stack(cut=cut, single=not cut)
        points, u, temperature, volumes, kinds = self.solve(geometry, isothermal_loads(cut), order)
        if cut:
            self.assertEqual(set(kinds), {0, 1}, "expected both Q2 hexes and VEM cut prisms")
        # The 3-2-1 anchors include the origin. The chamfer removes a .2 by .2 triangle.
        expected_u = MATERIALS["matrix"]["alpha"] * RISE * points
        expected_volume = (.98 * H if cut else SINGLE_H) * LX * LY
        print(f"max |T-T_target|={np.max(np.abs(temperature - (REFERENCE + RISE))):.6g} K "
              f"max |U-U_exact|={np.max(np.abs(u - expected_u)):.6g} m "
              f"|V-V_exact|={abs(volumes.sum() - expected_volume):.6g} m^3")
        np.testing.assert_allclose(temperature, REFERENCE + RISE, atol=1e-6, rtol=0)
        np.testing.assert_allclose(u, expected_u, atol=DISPLACEMENT_TOL, rtol=0)
        self.assertLessEqual(abs(volumes.sum() - expected_volume), VOLUME_TOL)
        check_symmetric(points, .1 * H if cut else 0, .9 * H if cut else SINGLE_H)

    def test_cut_free_expansion(self):
        for order in (1, 2):
            with self.subTest(order=order):
                self.check_expansion(order, cut=True)

    def test_single_layer_free_expansion(self):
        self.check_expansion(2, cut=False)

    def hot_copper_deflection(self, mode):
        loads = [{"type": "fixed_temperature", "target": "face:zmin", "T": REFERENCE},
                 {"type": "fixed_temperature", "target": "face:zmax", "T": PLATE["T_hot_K"]}]
        points, u, temperature, _, _ = self.solve(stack(mode, top="copper"), loads)
        self.assertGreater(np.ptp(temperature), 1.0)
        if mode == "symmetric":
            check_symmetric(points, .1 * H, .9 * H)
        else:
            dz = core_widths(points, .1 * H, .9 * H)
            expected = .8 * H / 63 * np.array([1, 2, 4, 8, 16, 32])
            np.testing.assert_allclose(dz, expected, atol=COORD_TOL, rtol=0)
        w = center_deflection(points, u)
        print(f"{mode or 'omitted'} w_center={w:.17g} m max|U|={np.linalg.norm(u, axis=1).max():.17g} m")
        # The hotter, higher-CTE top stretches more and arches above the corners.
        self.assertGreater(w, 1e-10, mode)
        return w

    def test_hot_copper_warpage(self):
        deflections = {}
        for mode in ("symmetric", "monotone"):
            with self.subTest(mode=mode):
                deflections[mode] = self.hot_copper_deflection(mode)
        if len(deflections) == 2:  # A failed solve has already failed its subtest.
            ratio = abs(deflections["symmetric"] / deflections["monotone"])
            print(f"|w_symmetric/w_monotone|={ratio:.17g}")
            self.assertTrue(.1 <= ratio <= 10, ratio)
            # Uniform layers cannot distinguish the two grading modes. Omit the
            # field on the graded core and check both its widths and its bending.
            with self.subTest(mode="omitted"):
                implicit = self.hot_copper_deflection(None)
                self.assertAlmostEqual(implicit, deflections["monotone"], delta=DISPLACEMENT_TOL)

    def test_invalid_core_rejected_before_publication(self):
        for field, value in (("grading_mode", "bogus"), ("grading", .5)):
            with self.subTest(field=field, value=value):
                geometry = stack(cut=True)
                geometry["layers"][1][field] = value
                result, output = self.invoke(geometry, isothermal_loads(True), 2)
                message = result.stdout + result.stderr
                self.assertGreater(result.returncode, 0, message)
                self.assertIn("$/layers/1", message)
                if field == "grading_mode":
                    self.assertIn("grading_mode", message)
                self.assertFalse((output / "out" / "step-0.vtkhdf").exists())


if __name__ == "__main__":
    SymmetricThermalWarpage.executable = sys.argv.pop(1)
    unittest.main()
