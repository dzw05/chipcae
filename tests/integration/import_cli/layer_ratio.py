"""Check deterministic grading in real IPC-2581 exports and assembly writeback."""
from contextlib import contextmanager
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest


HERE = Path(__file__).resolve().parent
SOURCE = HERE.parents[2]
BINARY = Path(sys.argv[1]).resolve() if __name__ == "__main__" else None


def uniform(count):
    return count, 1, None


def symmetric(count):
    return count, 1.8, "symmetric"


def close(actual, expected, absolute=1e-14):
    assert math.isfinite(actual) and abs(actual - expected) <= absolute + 1e-12 * abs(expected), (
        actual, expected)


def check_ratios(widths, where):
    for left, right in zip(widths, widths[1:]):
        assert max(left / right, right / left) <= 2, (where, left, right)


def expand(layers):
    """Independent power-sum oracle; check both widths and the snapped actual axis."""
    widths, axis, per_layer = [], [0.0], []
    assert layers, "empty stack"
    for layer in layers:
        thickness, count, q = layer["thickness"], layer["n_elem_min"], layer["grading"]
        mode = layer.get("grading_mode", "monotone")
        assert type(count) is int and count > 0, layer
        assert math.isfinite(thickness) and thickness > 0, layer
        assert math.isfinite(q) and q > 0, layer
        assert mode in ("monotone", "symmetric"), layer
        assert max(q, 1 / q) <= 2 and (mode != "symmetric" or q >= 1), layer
        # Powers and fsum are independent of the exporter's iterative half-sum search.
        weights = [q ** (min(k, count - 1 - k) if mode == "symmetric" else k)
                   for k in range(count)]
        total = math.fsum(weights)
        assert math.isfinite(total) and total > 0, layer
        dz = [thickness * weight / total for weight in weights]
        assert all(math.isfinite(value) and value > 0 for value in dz), layer
        close(math.fsum(dz), thickness)
        if mode == "symmetric":
            for left, right in zip(dz, reversed(dz)):
                close(left, right)
        check_ratios(dz, layer["name"])
        start = axis[-1]
        for value in dz:
            axis.append(axis[-1] + value)
        axis[-1] = start + thickness
        assert all(math.isfinite(z) and z > a for a, z in zip(axis, axis[1:])), layer
        close(axis[-1] - start, thickness)
        widths.extend(dz)
        per_layer.append(dz)
    check_ratios(widths, "all layer interfaces")
    check_ratios([b - a for a, b in zip(axis, axis[1:])], "snapped actual axis")
    close(axis[-1], math.fsum(layer["thickness"] for layer in layers))
    return per_layer, axis


def hand_layer(thickness=1.0, count=1, q=1.0, mode=None):
    layer = dict(name="hand", thickness=thickness, n_elem_min=count, grading=q)
    if mode is not None:
        layer["grading_mode"] = mode
    return layer


@contextmanager
def workspace():
    # Optional evidence retention; the normal CTest run cleans its generated fixtures.
    evidence = os.environ.get("CHIPCAE_K9_EVIDENCE_DIR")
    if evidence:
        Path(evidence).mkdir(parents=True, exist_ok=True)
        yield Path(tempfile.mkdtemp(prefix="layer-ratio-", dir=evidence))
    else:
        with tempfile.TemporaryDirectory(prefix="chipcae-layer-ratio-") as tmp:
            yield Path(tmp)


def invoke(args, root, tag):
    process = subprocess.run(list(map(str, args)), cwd=root, text=True,
                             capture_output=True, timeout=40)
    (root / f"{tag}.stdout").write_text(process.stdout)
    (root / f"{tag}.stderr").write_text(process.stderr)
    assert process.returncode == 0, (args, process.returncode, process.stdout, process.stderr)
    return process


def export(binary, board, root):
    output = root / "stack.json"
    invoke([binary, board, "-o", output, "--material-map", HERE / "material_map.json"],
           root, "import")
    raw = output.read_text()
    layers = json.loads(raw)["layers"]
    for layer in layers:
        if layer.get("grading_mode") == "symmetric":
            fragment = (f'"n_elem_min":{layer["n_elem_min"]},"grading":1.8,'
                        '"grading_mode":"symmetric","material":')
            assert fragment in raw, (fragment, raw)
    return layers


def synthetic_board(root, thickness_mm):
    layers = "".join(
        f'<Layer name="L{i}" layerFunction="DIELECTRIC" side="INTERNAL" polarity="POSITIVE"/>'
        for i in range(len(thickness_mm))
    )
    stack = "".join(
        f'<StackupLayer layerOrGroupRef="L{i}" thickness="{value}" sequence="{i}" matDes="FR4"/>'
        for i, value in enumerate(thickness_mm))
    board = root / "board.xml"
    board.write_text(f"""<IPC-2581 revision="C"><Ecad><CadData>{layers}
<Stackup><StackupGroup name="S">{stack}</StackupGroup></Stackup>
<Step name="board"><Profile><Polygon><PolyBegin x="0" y="0"/>
<PolyStepSegment x="10" y="0"/><PolyStepSegment x="10" y="5"/>
<PolyStepSegment x="0" y="5"/></Polygon></Profile></Step></CadData></Ecad></IPC-2581>""")
    return board


def check_export(layers, names, thickness_mm, expected):
    assert len(layers) == len(names) == len(thickness_mm) == len(expected), layers
    assert [layer["name"] for layer in layers] == names, layers
    for layer, thickness, (count, grading, mode) in zip(layers, thickness_mm, expected):
        assert type(layer["n_elem_min"]) is int and layer["n_elem_min"] > 0, layer
        assert math.isfinite(layer["thickness"]) and layer["thickness"] > 0, layer
        assert math.isclose(layer["thickness"], thickness * 1e-3, rel_tol=1e-12), layer
        actual = layer["n_elem_min"], layer["grading"], layer.get("grading_mode")
        assert actual[0] == count and actual[2] == mode, (
            f"{names}: got {actual}, expected {(count, grading, mode)}")
        assert ("grading_mode" in layer) == (mode is not None), layer
        close(layer["grading"], grading, absolute=1e-12)
    return expand(layers)


def build_root():
    return next(parent for parent in BINARY.parents if (parent / "CMakeCache.txt").is_file())


def require_options(*options):
    cache = (build_root() / "CMakeCache.txt").read_text().splitlines()
    missing = [option for option in options if f"{option}:BOOL=ON" not in cache]
    if missing:
        raise AssertionError(f"Required CMake options are missing or disabled: {', '.join(missing)}")


def preview(root, stack, assembled=False):
    import h5py
    import numpy as np

    exe = build_root() / "preview" / ("chipcae-preview" + BINARY.suffix)
    # max_ratio=100 is the existing assembly E2E setting, needed for 35 -> 200 um.
    process = invoke([exe, stack, "-o", root / "preview", "--nx", 4, "--ny", 4,
                      "--levels", 0, "--max-ratio", 100 if assembled else 2], root, "preview")
    events = [json.loads(line) for line in process.stdout.splitlines()]
    assert [event["stage"] for event in events] == ["load", "mesh", "write", "success"], events
    success = events[-1]
    for key, value in dict(nz=12 if assembled else 10, L=3 if assembled else 0,
                           padded_cells=0, cell_budget=50000,
                           max_ratio=100 if assembled else 2).items():
        assert success[key] == value, (key, success)
        assert json.loads(success["message"])[key] == value, (key, success)
    with h5py.File(root / success["grid"]) as grid:
        points = grid["VTKHDF/Points"][...].reshape(-1, 3)
        axes = [np.unique(points[:, i]) for i in range(3)]
    intervals = [len(axis) - 1 for axis in axes]
    assert intervals == ([80, 40, 12] if assembled else [4, 4, 10]), intervals
    dense = math.prod(intervals)
    assert dense == (38400 if assembled else 160), dense
    assert 50000 - dense == (11600 if assembled else 49840), dense
    print(f"preview axis intervals={intervals}, dense={dense}, budget=50000, margin={50000-dense}")
    layers = json.loads(stack.read_text())["layers"]
    _, expected_z = expand(layers[:3])
    if assembled:
        for layer in layers[3:]:
            expected_z.append(expected_z[-1] + layer["thickness"])
    assert len(axes[2]) == len(expected_z), (axes[2], expected_z)
    for actual, expected in zip(axes[2], expected_z):
        close(float(actual), expected)
    if assembled:
        rejected = subprocess.run([str(exe), str(stack), "-o", str(root / "strict"),
                                   "--nx", "4", "--ny", "4", "--levels", "0",
                                   "--max-ratio", "2"], cwd=root, capture_output=True, text=True,
                                  timeout=40)
        (root / "strict.stdout").write_text(rejected.stdout)
        (root / "strict.stderr").write_text(rejected.stderr)
        assert rejected.returncode == 14, rejected
        assert "interface adjacent size ratio exceeds max_ratio" in rejected.stdout + rejected.stderr, rejected
        assert not (root / "strict.vtkhdf").exists()


class LayerRatioTests(unittest.TestCase):
    def test_oracle_valid_modes_and_centers(self):
        for mode in (None, "monotone"):
            with self.subTest(mode=mode):
                dz, _ = expand([hand_layer(7, 3, .5, mode)])
                for actual, expected in zip(dz[0], [4, 2, 1]):
                    close(actual, expected)
        for n, thickness, expected in [(3, 3.8, [1, 1.8, 1]),
                                       (4, 5.6, [1, 1.8, 1.8, 1])]:
            with self.subTest(n=n):
                dz, _ = expand([hand_layer(thickness, n, 1.8, "symmetric")])
                for actual, wanted in zip(dz[0], expected):
                    close(actual, wanted)
        expand([hand_layer(1), hand_layer(2), hand_layer(1)])  # Exactly 2 is legal.
        # Hand-calculated minimality: n=7/3 fails, n=8/4 succeeds.
        self.assertGreater(1600 / 17.912, 70)
        self.assertLess(1600 / 23.744, 70)
        self.assertGreater(200 / 3.8, 36)
        self.assertLess(200 / 5.6, 36)

    def test_oracle_rejects_invalid_layers_and_interfaces(self):
        bad = [[], [hand_layer(mode="unknown")], [hand_layer(mode="")],
               [hand_layer(count=0)], [hand_layer(count=-1)], [hand_layer(count=1.5)],
               [hand_layer(count=True)], [hand_layer(q=.5, mode="symmetric")],
               [hand_layer(q=2.01, mode="symmetric", count=2)],
               [hand_layer(q=2.01, mode="symmetric", count=1)],
               [hand_layer(q=3, count=3)], [hand_layer(q=.49, count=3)],
               [hand_layer(1), hand_layer(math.nextafter(2, math.inf))],
               [hand_layer(3), hand_layer(1)],
               [hand_layer(1), hand_layer(3)],
               [hand_layer(3.8, 3, 1.8, "symmetric"), hand_layer(.4)]]
        for value in (0, -1, math.nan, math.inf, -math.inf):
            bad.extend(([hand_layer(thickness=value)], [hand_layer(q=value)]))
        for layers in bad:
            with self.subTest(layers=layers), self.assertRaises(AssertionError):
                expand(layers)

    def test_synthetic_exports(self):
        for thicknesses, expected, endpoints in [
            ([1], [uniform(1)], [1]),
            ([1, 1.5, 1], [uniform(1)] * 3, [1, 1.5, 1]),
            ([1, 2, 1], [uniform(1)] * 3, [1, 2, 1]),
            ([9, 1, 7, 1, 5], [symmetric(4), uniform(1), symmetric(3), uniform(1), uniform(3)],
             [45 / 28, 1, 35 / 19, 1, 5 / 3]),
            ([8, 8, 1], [uniform(2), uniform(4), uniform(1)], [4, 2, 1]),
            # Both sides violate. The smaller right endpoint sets the bound for L1.
            ([3, 9, 1], [uniform(1), symmetric(4), uniform(1)], [3, 45 / 28, 1]),
            # Only the inner interfaces violate initially. Each update exposes an outer one.
            ([5, 7, 1, 7, 5], [uniform(2), symmetric(3), uniform(1), symmetric(3), uniform(2)],
             [2.5, 35 / 19, 1, 35 / 19, 2.5]),
        ]:
            with self.subTest(thicknesses=thicknesses), workspace() as root:
                layers = export(BINARY, synthetic_board(root, thicknesses), root)
                dz, _ = check_export(layers, [f"L{i}" for i in range(len(thicknesses))],
                                     thicknesses, expected)
                for widths, endpoint in zip(dz, endpoints):
                    close(widths[0], endpoint * 1e-3)
                    close(widths[-1], endpoint * 1e-3)

    def test_real_board_exports(self):
        for board, names, thicknesses, expected, nz, ratio in [
            ("board_2layer", ["F.Cu", "Core", "B.Cu"], [.035, 1.6, .035],
             [uniform(1), symmetric(8), uniform(1)], 10, 5000 / 2597),
            ("board_4layer", ["F.Cu", "In1.Cu", "Core", "In2.Cu", "B.Cu"],
             [.035, .018, .2, .018, .035],
             [uniform(1), uniform(1), symmetric(4), uniform(1), uniform(1)], 8, 125 / 63),
        ]:
            with self.subTest(board=board), workspace() as root:
                layers = export(BINARY, SOURCE / f"tests/integration/ecad/data/{board}.xml", root)
                with self.subTest(check="grading"):
                    dz, axis = check_export(layers, names, thicknesses, expected)
                    self.assertEqual(len(axis) - 1, nz)
                    core = names.index("Core")
                    close(dz[core][0] / dz[core - 1][-1], ratio, absolute=1e-12)
                    close(dz[core][-1] / dz[core + 1][0], ratio, absolute=1e-12)
                    center = len(dz[core]) // 2
                    close(dz[core][center] / dz[core][center - 1], 1, absolute=1e-12)
                if board == "board_2layer":
                    with self.subTest(check="preview"):
                        require_options("CHIPCAE_ENABLE_HDF5", "CHIPCAE_ENABLE_JSONCONS")
                        preview(root, root / "stack.json")

    def test_real_assembly_preserves_core_mode_and_budget(self):
        require_options("CHIPCAE_ENABLE_OCCT", "CHIPCAE_ENABLE_HDF5", "CHIPCAE_ENABLE_JSONCONS",
                        "CHIPCAE_ASSEMBLY_GEOMETRY_AVAILABLE")
        generator = (build_root() / "sp4-step-fixtures"
                     / ("sp4_step_fixtures" + BINARY.suffix))
        with workspace() as root:
            invoke([generator, root, "normal"], root, "fixtures")
            shutil.copyfile(SOURCE / "tests/integration/ecad/data/board_2layer.xml", root / "board.xml")
            (root / "map.json").write_text(json.dumps({"FR4": "fr4_eq", "copper": "copper"}))
            shutil.copyfile(SOURCE / "schema/examples/fcbga_demo.materials.json", root / "materials.json")
            document = {"schema": "chipcae.assembly/0.1", "board": {
                "path": "board.xml", "format": "ipc2581", "material_map": "map.json"},
                "materials": "materials.json", "parts": [
                    {"id": part, "step": part + ".step", "material": "copper",
                     "placement": {"attach": "layer:B.Cu@top"}} for part in ("lid", "stiffener")]}
            (root / "assembly.json").write_text(json.dumps(document))
            inputs = root / "inputs"
            inputs.mkdir()
            stack = inputs / "stack.json"
            invoke([BINARY, "--assembly", root / "assembly.json", "-o", stack], root, "assembly")
            layers = json.loads(stack.read_text())["layers"]
            with self.subTest(check="grading"):
                self.assertEqual([layer["name"] for layer in layers],
                                 ["F.Cu", "Core", "B.Cu", "assembly#3", "assembly#4"])
                # Whole-stack ratio=2 must reject the 35 -> 200 um part interface.
                with self.assertRaises(AssertionError):
                    expand(layers)
                dz, _ = check_export(layers[:3], ["F.Cu", "Core", "B.Cu"], [.035, 1.6, .035],
                                     [uniform(1), symmetric(8), uniform(1)])
                self.assertEqual([layer["n_elem_min"] for layer in layers], [1, 8, 1, 1, 1])
                for layer, thickness in zip(layers[3:], [200e-6, 300e-6]):
                    close(layer["thickness"], thickness)
                    self.assertNotIn("grading_mode", layer)
                    close(layer["grading"], 1, absolute=1e-12)
                self.assertGreater(layers[3]["thickness"] / dz[-1][-1], 2)
            with self.subTest(check="preview"):
                preview(root, stack, assembled=True)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]], verbosity=2)
