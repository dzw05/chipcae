"""Exercise the first Kokkos View allocation in a fresh product CLI process."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile

import h5py
import numpy as np


def table(columns):
    return {"temperatures": [300],
            "columns": {key: [value] for key, value in columns.items()},
            "interpolation": "constant", "extrapolation": "clamp"}


def write_inputs(root):
    stack = {
        "id": "synthetic-product", "unit": "m", "symmetry": "none", "package_type": "FCBGA",
        "outline": {"box": [0, 0, 1, 1], "polygon": [[0, 0], [0.9, 0], [0.9, 1], [0, 1]]},
        "layers": [{"name": "solid", "kind": "Explicit", "material": "synthetic",
                    "thickness": 1, "n_elem_min": 2, "grading": 1}],
    }
    materials = {"schema": "chipcae.material_library/1", "materials": [{
        "id": "synthetic", "schema_version": "1", "unit_system": "SI",
        "model": "thermo_elastic", "density": 1, "conductivity": 1,
        "elastic": {"symmetry": "isotropic", "table": table({"E": 2.0, "nu": 0.2})},
        "thermal_expansion": {"symmetry": "isotropic", "cte_type": "tangent",
                              "stress_free_temperature": 300, "table": table({"alpha": 0.01})},
        "provenance": {"source_type": "illustrative", "confidence": "illustrative"},
    }]}
    case = {
        "schema": "chipcae.case/1.0", "stack": {"ref": "stack.json"},
        "materials": {"ref": "materials.json"},
        "mesh": {"type": "aligned_cartesian_cut", "nx": 2, "ny": 2,
                 "levels": 1, "min_elems_per_layer": 2, "max_ratio": 10},
        "physics": [{"id": "mech", "solver": "fem_vem.solid"}],
        "x-vem-order": 1,
        "loads": [{"type": "uniform_temperature", "T_ref": 300, "T_target": 303}],
        "constraints": {"rigid": "3-2-1"},
        "solver": {"linear": {"preconditioner": "gamg"}},
        "output": {"format": "vtkhdf"},
    }
    profile = {"schema": "chipcae.run_profile/1.0", "ranks": 1, "backend": "cpu", "gpus": 0}
    for name, data in [("stack", stack), ("materials", materials), ("case", case),
                       ("profile", profile)]:
        (root / f"{name}.json").write_text(json.dumps(data), encoding="utf-8")


def check_displacement(step):
    blocks = []

    def visit(name, node):
        if isinstance(node, h5py.Dataset) and name.endswith("/PointData/U"):
            blocks.append(np.asarray(node).ravel())

    with h5py.File(step, "r") as h5:
        h5.visititems(visit)
    assert blocks, "missing PointData/U"
    displacement = np.concatenate(blocks)
    assert displacement.size > 0, "empty displacement"
    assert np.isfinite(displacement).all(), "nonfinite displacement"


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        write_inputs(root)
        subprocess.run([Path(sys.argv[1]).resolve(), "--case", "case.json",
                        "--profile", "profile.json", "--out", "run"], cwd=root, check=True)
        output = root / "run"
        assert b"pc_requested" in (output / "events.bin").read_bytes(), "missing pc_requested"
        check_displacement(output / "out" / "step-0.vtkhdf")
