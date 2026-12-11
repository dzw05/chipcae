"""Require the coupled product route to solve off-grid nonconvex prisms.

Uniform heating gives the independent patch solution u = .03 * (x, y, z),
up to six rigid modes. No FEM comparison binary or captured baseline is needed.
"""

import argparse
from contextlib import nullcontext
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile
import traceback

import h5py
import numpy as np


REFERENCE = 300.0
TEMPERATURE = 303.0
ALPHA = .01
THICKNESS = 1.0
DISPLACEMENT_TOLERANCE = 2e-8  # m, after one global rigid-motion fit.
VOLUME_RELATIVE_TOLERANCE = 1e-10
RUN_TIMEOUT = 45  # Six small runs fit within the unchanged 300 s CTest budget.
OUTLINES = (
    ("L-offgrid", [[0, 0], [1, 0], [1, .6], [.6, .6], [.6, 1], [0, 1]], True),
    ("slanted-nonconvex", [[0, 0], [1, 0], [1, .6], [.5, .5], [.4, 1], [0, 1]], True),
    ("L-aligned", [[0, 0], [1, 0], [1, .5], [.5, .5], [.5, 1], [0, 1]], False),
)


def table(columns):
    return {"temperatures": [REFERENCE],
            "columns": {key: [value] for key, value in columns.items()},
            "interpolation": "constant", "extrapolation": "clamp"}


def write_inputs(root, polygon, order):
    material = {"schema": "chipcae.material_library/1", "materials": [{
        "id": "synthetic", "schema_version": "1", "unit_system": "SI",
        "model": "thermo_elastic", "density": 1, "conductivity": 1,
        "elastic": {"symmetry": "isotropic", "table": table({"E": 2, "nu": .2})},
        "thermal_expansion": {"symmetry": "isotropic", "cte_type": "tangent",
                              "stress_free_temperature": REFERENCE,
                              "table": table({"alpha": ALPHA})},
        "provenance": {"source_type": "illustrative", "confidence": "illustrative"}}]}
    stack = {"id": "synthetic-nonconvex", "unit": "m", "symmetry": "none",
             "package_type": "FCBGA", "outline": {"box": [0, 0, 1, 1], "polygon": polygon},
             "layers": [{"name": "solid", "kind": "Explicit", "material": "synthetic",
                         "thickness": THICKNESS, "n_elem_min": 2, "grading": 1}]}
    profile = {"schema": "chipcae.run_profile/1.0", "ranks": 1, "backend": "cpu", "gpus": 0}
    case = {"schema": "chipcae.case/1.0", "stack": {"ref": "stack.json"},
            "materials": {"ref": "materials.json"},
            "mesh": {"type": "aligned_cartesian_cut", "nx": 4, "ny": 4,
                     "levels": 1, "min_elems_per_layer": 2, "max_ratio": 10},
            "physics": [{"id": "thermal", "solver": "fvm.conduction", "mode": "steady"},
                        {"id": "mech", "solver": "fem_vem.solid", "temp_from": "thermal",
                         "T_ref": REFERENCE}],
            "loads": [{"type": "fixed_temperature", "target": "face:xmin", "T": TEMPERATURE}],
            "constraints": {"rigid": "3-2-1"},
            "solver": {"linear": {"preconditioner": "gamg"}},
            "output": {"format": "vtkhdf"}, "x-vem-order": order}
    for name, data in (("materials", material), ("stack", stack),
                       ("profile", profile), ("case", case)):
        (root / f"{name}.json").write_text(json.dumps(data, indent=2), encoding="utf-8")


def polygon_volume(polygon):
    # Shoelace area from the input ring, independent of mesh/exported volumes.
    twice_area = math.fsum(a[0] * b[1] - b[0] * a[1]
                          for a, b in zip(polygon, polygon[1:] + polygon[:1]))
    return .5 * abs(twice_area) * THICKNESS


def check_fields(path, exact_volume, needs_cut):
    points, displacement, temperature, volume, kinds = [], [], [], [], []

    def visit(name, node):
        # Surface and particle blocks have no solid volume field, even when empty.
        if name not in ("VTKHDF/hex", "VTKHDF/cut") or not isinstance(node, h5py.Group):
            return
        p = np.asarray(node["Points"]).reshape(-1, 3)
        u = np.asarray(node["PointData/U"]).reshape(-1, 3)
        t = np.asarray(node["PointData/T"]).ravel()
        v = np.asarray(node["CellData/volume"]).ravel()
        k = np.asarray(node["CellData/cell_kind"]).ravel()
        assert p.shape == u.shape and len(t) == len(p), f"{name}: inconsistent T/U/Points"
        assert len(v) == len(k), f"{name}: inconsistent cell volume/kind counts"
        for label, values in (("Points", p), ("U", u), ("T", t), ("volume", v), ("cell_kind", k)):
            assert np.isfinite(values).all(), f"{name}: nonfinite {label}"
        assert np.all(v > 0), f"{name}: nonpositive cell volume"
        if p.size:
            assert v.size, f"{name}: points without cell volumes"
            points.append(p)
            displacement.append(u)
            temperature.append(t)
        else:
            assert not v.size, f"{name}: cells without points"
        volume.extend(v.tolist())
        kinds.extend(k.tolist())

    with h5py.File(path, "r") as h5:
        h5.visititems(visit)
    assert points and displacement and temperature and volume, "missing or empty T/U/volume fields"
    if needs_cut:
        assert 1 in kinds, "off-grid outline must exercise cut cells (cell_kind=1)"
    relative_volume_error = abs(math.fsum(volume) - exact_volume) / exact_volume
    assert relative_volume_error <= VOLUME_RELATIVE_TOLERANCE, (
        f"volume relative error {relative_volume_error:.17g} > {VOLUME_RELATIVE_TOLERANCE}; "
        f"got {math.fsum(volume):.17g}, exact polygon area * thickness {exact_volume:.17g}")

    p = np.vstack(points)
    u = np.vstack(displacement)
    error = (u - ALPHA * (TEMPERATURE - REFERENCE) * p).ravel()
    # Fit all exported blocks together: separate fits could hide a jump at a cut interface.
    centered = p - np.mean(p, axis=0)
    modes = np.zeros((len(p), 3, 6))
    modes[:, :, :3] = np.eye(3)
    x, y, z = centered.T
    modes[:, 1, 3], modes[:, 2, 3] = -z, y
    modes[:, 0, 4], modes[:, 2, 4] = z, -x
    modes[:, 0, 5], modes[:, 1, 5] = -y, x
    modes = modes.reshape(-1, 6)
    coefficients, _, rank, _ = np.linalg.lstsq(modes, error, rcond=None)
    assert rank == 6, f"degenerate geometry: only {rank} independent rigid modes"
    residual = error - modes @ coefficients
    assert np.isfinite(residual).all(), "nonfinite displacement error after rigid fit"
    maximum_error = float(np.max(np.abs(residual)))
    assert maximum_error <= DISPLACEMENT_TOLERANCE, (
        f"maximum displacement component error {maximum_error:.17g} m > "
        f"{DISPLACEMENT_TOLERANCE} m after removing six rigid modes")
    return relative_volume_error, maximum_error, sum(kind == 1 for kind in kinds)


def run_case(executable, root, polygon, order, needs_cut):
    root.mkdir()
    write_inputs(root, polygon, order)
    command = [executable, "--case", str(root / "case.json"),
               "--profile", str(root / "profile.json"), "--out", str(root / "out")]
    (root / "command.json").write_text(json.dumps(command), encoding="utf-8")
    print(f"{root.name}: polygon={json.dumps(polygon)} command={json.dumps(command)}", flush=True)
    try:
        result = subprocess.run(command, cwd=root, capture_output=True, text=True, timeout=RUN_TIMEOUT)
    except subprocess.TimeoutExpired as error:
        for name, value in (("stdout", error.stdout), ("stderr", error.stderr)):
            text = value.decode(errors="replace") if isinstance(value, bytes) else value or ""
            (root / f"{name}.txt").write_text(text, encoding="utf-8")
        raise AssertionError(f"{root.name}: solver timed out after {RUN_TIMEOUT}s") from error
    for name, value in (("stdout", result.stdout), ("stderr", result.stderr)):
        (root / f"{name}.txt").write_text(value, encoding="utf-8")
    print(f"{root.name}: rc={result.returncode}\nstdout:\n{result.stdout}\nstderr:\n{result.stderr}",
          flush=True)
    assert result.returncode == 0, f"{root.name}: expected rc=0, got rc={result.returncode}"
    assert "vem/input:" not in result.stdout + result.stderr, "product rejected valid prism input"
    metrics = check_fields(root / "out/out/step-0.vtkhdf", polygon_volume(polygon), needs_cut)
    print(f"PASS {root.name}: volume_relative_error={metrics[0]:.17g} "
          f"displacement_error_m={metrics[1]:.17g} cut_cells={metrics[2]}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    executable = str(args.executable.resolve(strict=True))
    if args.evidence_dir is None:
        directory = tempfile.TemporaryDirectory(prefix="chipcae-nonconvex-")
    else:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        directory = nullcontext(tempfile.mkdtemp(prefix="run-", dir=args.evidence_dir.resolve()))
    failures = []
    with directory as temporary:
        root = Path(temporary)
        print(f"evidence: {root}", flush=True)
        for name, polygon, needs_cut in OUTLINES:
            for order in (1, 2):
                label = f"{name}-k{order}"
                try:
                    run_case(executable, root / label, polygon, order, needs_cut)
                except (AssertionError, OSError, KeyError, ValueError) as error:
                    failures.append(f"{label}: {error}")
                    traceback.print_exc()
    if failures:
        print("FAIL fem_vem nonconvex outline acceptance:\n" + "\n".join(failures), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
