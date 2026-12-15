"""Exercise the actual product loader, dispatch, kernels and VTKHDF publication."""
import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import h5py
import numpy as np

K_DISPLACEMENT_DOOR = 2e-8
K_VOLUME_DOOR = 2e-11
K_YOUNG = 2.0
K_ALPHA = 0.01
K_RISE = 3.0
K_REFERENCE = 300.0
K_TIMEOUT = 45


def table(columns):
    return {"temperatures": [K_REFERENCE],
            "columns": {key: [value] for key, value in columns.items()},
            "interpolation": "constant", "extrapolation": "clamp"}


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    stack = {"id": "synthetic-product", "unit": "m", "symmetry": "none",
             "package_type": "FCBGA", "outline": {"box": [0, 0, 1, 1]},
             "layers": [{"name": "solid", "kind": "Explicit", "material": "synthetic",
                         "thickness": 1, "n_elem_min": 2, "grading": 1}]}
    material = {"schema": "chipcae.material_library/1", "materials": [{
        "id": "synthetic", "schema_version": "1", "unit_system": "SI",
        "model": "thermo_elastic", "density": 1, "conductivity": 1,
        "elastic": {"symmetry": "isotropic", "table": table({"E": K_YOUNG, "nu": .2})},
        "thermal_expansion": {"symmetry": "isotropic", "cte_type": "tangent",
                              "stress_free_temperature": K_REFERENCE,
                              "table": table({"alpha": K_ALPHA})},
        "provenance": {"source_type": "illustrative", "confidence": "illustrative"}}]}
    profile = {"schema": "chipcae.run_profile/1.0", "ranks": 1, "backend": "cpu", "gpus": 0}
    case = {"schema": "chipcae.case/1.0", "stack": {"ref": "stack.json"},
            "materials": {"ref": "materials.json"},
            "mesh": {"type": "aligned_cartesian_cut", "nx": 2, "ny": 2,
                     "levels": 1, "min_elems_per_layer": 2, "max_ratio": 10},
            "physics": [{"id": "mech", "solver": "fem_vem.solid"}],
            "loads": [{"type": "uniform_temperature", "T_ref": K_REFERENCE,
                       "T_target": K_REFERENCE + K_RISE}],
            "constraints": {"rigid": "3-2-1"},
            "solver": {"linear": {"preconditioner": "gamg"}}, "output": {"format": "vtkhdf"}}
    for name, data in [("materials", material), ("profile", profile)]:
        (root / f"{name}.json").write_text(json.dumps(data))

    def run(c, s, name):
        (root / "case.json").write_text(json.dumps(c))
        (root / "stack.json").write_text(json.dumps(s))
        output = root / name
        result = subprocess.run([sys.argv[1], "--case", str(root / "case.json"),
                                 "--profile", str(root / "profile.json"), "--out", str(output)],
                                capture_output=True, text=True, timeout=K_TIMEOUT)
        return result, output

    for order in [1, 2]:
        c = copy.deepcopy(case)
        c["x-vem-order"] = order
        s = copy.deepcopy(stack)
        s["outline"]["polygon"] = [[0, 0], [.9, 0], [.9, 1], [0, 1]]
        result, output = run(c, s, f"cut-{order}")
        assert result.returncode == 0, result.stdout + result.stderr
        with h5py.File(output / "out" / "step-0.vtkhdf") as h5:
            displacement_errors = []
            volumes = []
            def visit(name, node):
                if isinstance(node, h5py.Group) and "Points" in node and "PointData" in node:
                    points = np.asarray(node["Points"]).reshape(-1, 3)
                    if "U" in node["PointData"]:
                        u = np.asarray(node["PointData/U"]).reshape(-1, 3)
                        if points.size:
                            displacement_errors.append(float(np.max(np.abs(u - K_ALPHA*K_RISE*points))))
                if isinstance(node, h5py.Dataset) and name.endswith("CellData/volume"):
                    volumes.extend(np.asarray(node).ravel().tolist())
            h5.visititems(visit)
            assert displacement_errors, "missing product point displacement (fail closed)"
            assert max(displacement_errors) <= K_DISPLACEMENT_DOOR, displacement_errors
            assert volumes and abs(sum(volumes)-.9) <= K_VOLUME_DOOR, volumes
        assert b'pc_requested' in (output / "events.bin").read_bytes()
        print(f"cut order={order}, max displacement error={max(displacement_errors):.17g}")

    # Thermal solve dispatch, with a constant analytic temperature and free
    # stress-free dilation, uses the identical product mechanics service.
    c = copy.deepcopy(case)
    c["physics"] = [{"id": "thermal", "solver": "fvm.conduction", "mode": "steady"},
                    {"id": "mech", "solver": "fem_vem.solid", "temp_from": "thermal",
                     "T_ref": K_REFERENCE}]
    c["loads"] = [{"type": "fixed_temperature", "target": target, "T": K_REFERENCE + K_RISE}
                  for target in ["face:xmin", "face:xmax"]]
    result, output = run(c, stack, "coupled")
    assert result.returncode == 0, result.stdout + result.stderr
    coupled = copy.deepcopy(c)
    for name, pc in [("missing", None), ("direct", "direct")]:
        c = copy.deepcopy(case)
        if pc is None:
            del c["solver"]["linear"]["preconditioner"]
        else:
            c["solver"]["linear"]["preconditioner"] = pc
        result, _ = run(c, stack, name)
        assert result.returncode != 0, f"{name} must fail closed"
        if pc is None:
            assert "missing preconditioner for fem_vem.solid" in result.stderr + result.stdout

    def colagg_displacement(output):
        errors = []
        with h5py.File(output / "out" / "step-0.vtkhdf") as h5:
            def check_field(name, node):
                if isinstance(node, h5py.Group) and "Points" in node and "PointData/U" in node:
                    points = np.asarray(node["Points"]).reshape(-1, 3)
                    u = np.asarray(node["PointData/U"]).reshape(-1, 3)
                    if points.size:
                        errors.append(float(np.max(np.abs(u - K_ALPHA*K_RISE*points))))
            h5.visititems(check_field)
        assert errors, "missing colagg product displacement"
        assert max(errors) <= K_DISPLACEMENT_DOOR, errors
        events = (output / "events.bin").read_bytes()
        assert b'pmg_colagg' in events
        compact = events.replace(b' ', b'')
        assert b'"pc_requested":"pmg_colagg"' in compact
        assert b'"pc_used":"pmg_colagg"' in compact
        for pc in [b'gamg', b'boomeramg', b'direct']:
            assert b'"pc_used":"' + pc + b'"' not in compact, "silent colagg substitution"
        return max(errors)

    c = copy.deepcopy(coupled)
    c["solver"]["linear"]["preconditioner"] = "pmg_colagg"
    result, output = run(c, stack, "colagg-coupled")
    assert result.returncode == 0, result.stdout + result.stderr
    print(f"colagg coupled max displacement error={colagg_displacement(output):.17g}")

    for order in [1, 2]:
        c = copy.deepcopy(case)
        c["x-vem-order"] = order
        c["solver"]["linear"]["preconditioner"] = "pmg_colagg"
        s = copy.deepcopy(stack)
        s["outline"]["polygon"] = [[0, 0], [.9, 0], [.9, 1], [0, 1]]
        result, output = run(c, s, f"colagg-cut-{order}")
        if result.returncode == 0:
            print(f"colagg cut order={order}, max displacement error="
                  f"{colagg_displacement(output):.17g}")
        else:
            message = result.stdout + result.stderr
            assert ("pmg_colagg unsupported: " in message or "pmg_colagg failed: " in message or
                    ("KSP/PC failed explicit product solver contract" in message and
                     "pc=pmg_colagg" in message)), message
            assert not (output / "out" / "step-0.vtkhdf").exists(), "failed colagg published displacement"
            if (output / "events.bin").exists():
                compact = (output / "events.bin").read_bytes().replace(b' ', b'')
                for pc in [b'gamg', b'boomeramg', b'direct']:
                    assert b'"pc_used":"' + pc + b'"' not in compact, "failed colagg fell back"
            print(f"colagg cut order={order}, fail-closed: {message.strip()}")
