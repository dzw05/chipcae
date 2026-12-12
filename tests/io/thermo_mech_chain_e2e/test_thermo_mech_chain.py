"""Catch lost FVM thermal loading, inaccurate publication, and rank-dependent results."""

import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import time

try:
    import h5py
    import numpy as np
except ImportError as exc:
    print(f"FAIL: required dependency unavailable: {exc}", file=sys.stderr)
    sys.exit(1)


R, D, G = 300.0, 3.0, 2.0
ALPHA, E, NU = 0.01, 2.0, 0.2
# Same displacement and volume doors as solve_product_cli. Gated fields lie
# in the discrete space, leaving only algebraic thermal/mechanical solve error.
K_U_DOOR = 2e-8
K_VOLUME_DOOR = 2e-11
# thermal.hpp rtol=1e-8 times the prescribed boundary temperature scale.
K_T_DOOR = 1e-8 * (R + D)
RUN_TIMEOUT = 60
POLYGONS = {
    "A": [[0, 0], [1, 0], [1, .5], [.5, .5], [.5, 1], [0, 1]],
    "B": [[0, 0], [1, 0], [1, .6], [.6, 1], [0, 1]],
}
VOLUMES = {"A": .75, "B": .92}


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def near(name, actual, expected, door):
    error = float(np.max(np.abs(np.asarray(actual) - expected)))
    require(np.isfinite(error) and error <= door,
            f"{name}: max_abs_error={error:.17g}, expected={expected}, "
            f"actual={actual}, absolute_door={door:.17g}")
    return error


def table(columns):
    return {"temperatures": [R],
            "columns": {key: [value] for key, value in columns.items()},
            "interpolation": "constant", "extrapolation": "clamp"}


def write_inputs(directory, geometry, temperature, order, ranks):
    directory.mkdir()
    stack = {"id": "synthetic-chain", "unit": "m", "symmetry": "none",
             "package_type": "FCBGA",
             "outline": {"box": [0, 0, 1, 1], "polygon": POLYGONS[geometry]},
             "layers": [{"name": "solid", "kind": "Explicit", "material": "synthetic",
                         "thickness": 1, "n_elem_min": 2, "grading": 1}]}
    material = {"schema": "chipcae.material_library/1", "materials": [{
        "id": "synthetic", "schema_version": "1", "unit_system": "SI",
        "model": "thermo_elastic", "density": 1, "conductivity": 1,
        "elastic": {"symmetry": "isotropic", "table": table({"E": E, "nu": NU})},
        "thermal_expansion": {"symmetry": "isotropic", "cte_type": "tangent",
                              "stress_free_temperature": R,
                              "table": table({"alpha": ALPHA})},
        "provenance": {"source_type": "illustrative", "confidence": "illustrative"}}]}
    loads = ([{"type": "fixed_temperature", "target": "face:xmin", "T": R + D}]
             if temperature == "U" else
             [{"type": "fixed_temperature", "target": "face:zmin", "T": R},
              {"type": "fixed_temperature", "target": "face:zmax", "T": R + G}])
    case = {"schema": "chipcae.case/1.0", "stack": {"ref": "stack.json"},
            "materials": {"ref": "materials.json"},
            "mesh": {"type": "aligned_cartesian_cut", "nx": 4, "ny": 4, "levels": 1,
                     "min_elems_per_layer": 2, "max_ratio": 10},
            "physics": [{"id": "thermal", "solver": "fvm.conduction", "mode": "steady"},
                        {"id": "mech", "solver": "fem_vem.solid", "temp_from": "thermal",
                         "T_ref": R}],
            "loads": loads, "constraints": {"rigid": "3-2-1"},
            "solver": {"linear": {"preconditioner": "gamg"}},
            "output": {"format": "vtkhdf"}, "x-vem-order": order}
    profile = {"schema": "chipcae.run_profile/1.0", "ranks": ranks,
               "backend": "cpu", "gpus": 0}
    for name, data in (("stack", stack), ("materials", material),
                       ("case", case), ("profile", profile)):
        (directory / f"{name}.json").write_text(json.dumps(data), encoding="utf-8")


def dataset(block, name, columns=None, integer=False):
    path = f"{block.name}/{name}"
    require(name in block and isinstance(block[name], h5py.Dataset),
            f"missing required dataset {path}")
    values = np.asarray(block[name])
    shape_ok = (values.ndim == 1 if columns is None else
                values.ndim == 2 and values.shape[1] == columns)
    require(shape_ok, f"{path}: actual shape={values.shape}, expected columns={columns}")
    require(np.all(np.isfinite(values)), f"{path}: expected finite values, actual={values}")
    if integer:
        require(np.issubdtype(values.dtype, np.integer),
                f"{path}: expected integer data, actual dtype={values.dtype}")
    return values


def read_results(path, ranks):
    points, temperatures, displacements, volumes = [], [], [], []
    cells, hex_centroid_z = {}, []
    with h5py.File(path, "r") as h5:
        for name in ("hex", "cut"):
            path = f"VTKHDF/{name}"
            require(path in h5 and isinstance(h5[path], h5py.Group),
                    f"missing required block {path}")
            block = h5[path]
            p = dataset(block, "Points", columns=3)
            t = dataset(block, "PointData/T")
            u = dataset(block, "PointData/U", columns=3)
            v = dataset(block, "CellData/volume")
            npoints = dataset(block, "NumberOfPoints", integer=True)
            ncells = dataset(block, "NumberOfCells", integer=True)
            nconn = dataset(block, "NumberOfConnectivityIds", integer=True)
            conn = dataset(block, "Connectivity", integer=True)
            offsets = dataset(block, "Offsets", integer=True)
            for label, counts in (("points", npoints), ("cells", ncells), ("ids", nconn)):
                require(len(counts) == ranks and np.all(counts >= 0),
                        f"{path} {label}: counts={counts}, expected {ranks} nonnegative counts")
            require(len(p) == len(t) == len(u) == int(sum(npoints)),
                    f"{path}: point/T/U lengths={len(p)}/{len(t)}/{len(u)}, counts={npoints}")
            require(len(v) == int(sum(ncells)) and len(conn) == int(sum(nconn)),
                    f"{path}: volume/connectivity lengths={len(v)}/{len(conn)}, "
                    f"cell/id counts={ncells}/{nconn}")
            require(len(offsets) == int(sum(ncells)) + ranks,
                    f"{path}: offsets length={len(offsets)}, expected cells+partitions")
            # Concatenated partitions each restart Offsets and Connectivity at zero.
            # Slicing at global cell/point indices would corrupt np=2 centroids.
            pbase = cbase = obase = 0
            for npart, ncell, nids in zip(npoints, ncells, nconn):
                npart, ncell, nids = int(npart), int(ncell), int(nids)
                local_p = p[pbase:pbase + npart]
                local_conn = conn[cbase:cbase + nids]
                local_off = offsets[obase:obase + ncell + 1]
                require(local_off[0] == 0 and local_off[-1] == nids
                        and np.all(np.diff(local_off) > 0),
                        f"{path}: invalid partition offsets={local_off}, expected end={nids}")
                require(np.all((local_conn >= 0) & (local_conn < npart)),
                        f"{path}: connectivity={local_conn}, expected local indices < {npart}")
                if name == "hex":
                    for cell in range(ncell):
                        ids = local_conn[local_off[cell]:local_off[cell + 1]]
                        require(len(ids) == 8, f"{path}: hex has {len(ids)} vertices, expected 8")
                        hex_centroid_z.append(float(np.mean(local_p[ids, 2])))
                pbase += npart
                cbase += nids
                obase += ncell + 1
            cells[name] = int(sum(ncells))
            points.append(p)
            temperatures.append(t)
            displacements.append(u)
            volumes.append(v)
    require(sum(map(len, points)) > 0, "all blocks empty: expected at least one point")
    require(hex_centroid_z, "no hex cell centroids for independent T_max expectation")
    return (np.concatenate(points), np.concatenate(temperatures),
            np.concatenate(displacements), float(sum(np.sum(v) for v in volumes)),
            cells, max(hex_centroid_z))


def exact_temperature(points, temperature):
    return (np.full(len(points), R + D) if temperature == "U" else R + G * points[:, 2])


def exact_displacement(points, temperature):
    if temperature == "U":
        return ALPHA * D * points
    x, y, z = points.T
    return ALPHA * G * np.column_stack((x * z, y * z, (z*z - x*x - y*y) / 2))


def displacement_residual(points, displacement, temperature):
    # Three translations followed by omega cross p, with all published points
    # participating in an equal-weight fit (including partition duplicates).
    modes = np.zeros((len(points), 3, 6))
    modes[:, :, :3] = np.eye(3)
    x, y, z = points.T
    modes[:, 0, 4], modes[:, 0, 5] = z, -y
    modes[:, 1, 3], modes[:, 1, 5] = -z, x
    modes[:, 2, 3], modes[:, 2, 4] = y, -x
    matrix = modes.reshape(-1, 6)
    delta = (displacement - exact_displacement(points, temperature)).ravel()
    fit, _, rank, _ = np.linalg.lstsq(matrix, delta, rcond=None)
    require(rank == 6, f"rigid fit: rank={rank}, expected=6")
    residual = float(np.max(np.abs(delta - matrix @ fit)))
    require(np.isfinite(residual), f"rigid fit: expected finite residual, actual={residual}")
    return residual


def unique_points(points, temperatures, displacements):
    groups = {}
    for i, point in enumerate(points):
        key = tuple(round(float(value), 12) for value in point)
        groups.setdefault(key, []).append(i)
    unique = {}
    for key in sorted(groups):
        ids = groups[key]
        # Pairwise spread checks every duplicate, without averaging discrepancies.
        near(f"duplicate T at {key}", np.ptp(temperatures[ids]), 0.0, K_T_DOOR)
        near(f"duplicate U at {key}", np.ptp(displacements[ids], axis=0), 0.0, K_U_DOOR)
        first = ids[0]
        unique[key] = (points[first], temperatures[first], displacements[first])
    return unique


def exact_top_pv(unique):
    points = np.array([value[0] for value in unique.values()])
    top = points[np.abs(points[:, 2] - np.max(points[:, 2])) <= 1e-12]
    matrix = np.column_stack((np.ones(len(top)), top[:, 0], top[:, 1]))
    w = exact_displacement(top, "Z")[:, 2]
    plane, _, rank, _ = np.linalg.lstsq(matrix, w, rcond=None)
    require(rank == 3, f"top plane fit: rank={rank}, expected=3")
    return float(np.ptp(w - matrix @ plane))


def read_summary(manifest):
    # I6 i6-result-subset/1.2 inherits 1.0 §§2.1/3.1: required names,
    # compared by name without ordering. Additional summaries are allowed.
    required = {"T_max", "warpage_pv", "U_mag_max"}
    summary = {}
    for item in manifest["summary"]:
        name = item["name"]
        if name in required:
            require(name not in summary, f"duplicate required summary {name}")
            value = float(item["value"])
            require(np.isfinite(value), f"summary {name}: expected finite, actual={value}")
            summary[name] = value
    missing = required - summary.keys()
    require(not missing, f"summary: missing required names={sorted(missing)}")
    return summary


def check_artifacts(output):
    files, directories = set(), set()

    def walk_error(error):
        raise error

    for directory, _, _ in os.walk(output, followlinks=False, onerror=walk_error):
        with os.scandir(directory) as entries:
            for entry in entries:
                relative = Path(entry.path).relative_to(output).as_posix()
                require(not entry.is_symlink(), f"unexpected symlink: {relative}")
                if entry.is_file(follow_symlinks=False):
                    files.add(relative)
                elif entry.is_dir(follow_symlinks=False):
                    directories.add(relative)
                else:
                    raise AssertionError(f"unexpected non-file/directory: {relative}")
    expected_files = {"events.bin", "manifest.json", "stackup.json", "io_stats.json", "out/step-0.vtkhdf"}
    require(files == expected_files,
            f"artifact files: actual={sorted(files)}, expected={sorted(expected_files)}")
    require(directories == {"out"},
            f"artifact directories: actual={sorted(directories)}, expected=['out']")


def validate_run(output, geometry, temperature, order, ranks):
    points, t, u, volume, cells, centroid_z = read_results(output / "out/step-0.vtkhdf", ranks)
    t_error = near("point T", t, exact_temperature(points, temperature), K_T_DOOR)
    u_error = displacement_residual(points, u, temperature)
    gated = not (geometry == "B" and temperature == "Z" and order == 1)
    if gated:
        near("point U after rigid removal", u_error, 0.0, K_U_DOOR)
    unique = unique_points(points, t, u)
    manifest = json.loads((output / "manifest.json").read_text(encoding="utf-8"))
    # I6 i6-result-subset/1.2 retains the manifest schema from 1.0.
    require(manifest.get("schema_version") == "chipcae.results/1.0",
            f"manifest schema: actual={manifest.get('schema_version')!r}, "
            "expected='chipcae.results/1.0' (I6 i6-result-subset/1.2)")
    summary = read_summary(manifest)
    near("summary T_max", summary["T_max"],
         R + D if temperature == "U" else R + G * centroid_z, K_T_DOOR)
    require(summary["warpage_pv"] >= 0,
            f"warpage_pv: actual={summary['warpage_pv']}, expected >= 0")
    if temperature == "U" or gated:
        near("summary warpage_pv", summary["warpage_pv"],
             0.0 if temperature == "U" else exact_top_pv(unique), K_U_DOOR)
    require(summary["U_mag_max"] > 0,
            f"U_mag_max: actual={summary['U_mag_max']}, expected > 0")
    near("total volume", volume, VOLUMES[geometry], K_VOLUME_DOOR)
    if geometry == "A":
        require(cells["cut"] == 0 and cells["hex"] > 0,
                f"geometry A cells={cells}, expected cut=0 and hex>0")
    else:
        require(cells["cut"] > 0, f"geometry B cells={cells}, expected cut>0")
    events = (output / "events.bin").read_bytes()
    for token in (b"fvm.conduction", b"fem_vem.solid", b"FVM_ENERGY", b"VEM_LINEAR", b"end_reached"):
        require(token in events, f"events.bin: missing required token {token!r}")
    check_artifacts(output)
    if ranks == 2:
        # I6 i6-result-subset/1.2 inherits 1.0 §4.1: one communicator size
        # per step. This fixture publishes one step on MPI_COMM_WORLD.
        require(manifest["partitions"]["per_step"] == [2],
                f"partitions.per_step: actual={manifest['partitions']['per_step']}, expected=[2]")
    return {"unique": unique, "summary": summary, "t_error": t_error, "u_error": u_error,
            "gated": gated, "cells": cells}


def compare_ranks(serial, parallel):
    a, b = serial["unique"], parallel["unique"]
    require(a.keys() == b.keys(),
            f"np point sets differ: serial_only={sorted(a.keys() - b.keys())}, "
            f"parallel_only={sorted(b.keys() - a.keys())}")
    keys = sorted(a)
    near("np point T", np.array([b[k][1] for k in keys]),
         np.array([a[k][1] for k in keys]), K_T_DOOR)
    diff = near("np point U (no rigid removal)", np.array([b[k][2] for k in keys]),
                np.array([a[k][2] for k in keys]), K_U_DOOR)
    for name, door in (("T_max", K_T_DOOR), ("warpage_pv", K_U_DOOR)):
        near(f"np summary {name}", parallel["summary"][name], serial["summary"][name], door)
    return diff


def run_one(executable, mpiexec, root, geometry, temperature, order, ranks):
    name = f"{geometry}/{temperature}/k{order}/np{ranks}"
    stem = name.replace("/", "-")
    inputs, output = root / f"{stem}-input", root / f"{stem}-run"
    command, stdout, stderr = [], "", ""
    started = time.monotonic()
    try:
        write_inputs(inputs, geometry, temperature, order, ranks)
        command = ([str(mpiexec), "-n", "2"] if ranks == 2 else []) + [
            str(executable), "--case", str(inputs / "case.json"),
            "--profile", str(inputs / "profile.json"), "--out", str(output)]
        result = subprocess.run(command, capture_output=True, text=True, timeout=RUN_TIMEOUT)
        stdout, stderr = result.stdout, result.stderr
        require(result.returncode == 0, f"CLI exit code: actual={result.returncode}, expected=0")
        checked = validate_run(output, geometry, temperature, order, ranks)
        checked["seconds"] = time.monotonic() - started
        checked["diagnostic"] = f"{name}: {shlex.join(command)}\nstdout:\n{stdout}\nstderr:\n{stderr}"
        print(f"PASS {name}: wall_seconds={checked['seconds']:.6f}, "
              f"max_T_err={checked['t_error']:.17g}, U_residual={checked['u_error']:.17g}",
              flush=True)
        return checked
    except subprocess.TimeoutExpired as exc:
        stdout, stderr = exc.stdout, exc.stderr
        raise AssertionError(f"{name}: 单次运行超时, timeout={RUN_TIMEOUT}s\n"
                             f"command: {shlex.join(command)}\nstdout:\n{stdout}\nstderr:\n{stderr}") from exc
    except Exception as exc:
        raise AssertionError(f"{name}: {exc}\ncommand: {shlex.join(command)}\n"
                             f"stdout:\n{stdout}\nstderr:\n{stderr}") from exc


def main():
    require(len(sys.argv) == 3, "expected arguments: <product-cli executable> <mpiexec executable>")
    executable, mpiexec = (Path(arg).resolve() for arg in sys.argv[1:])
    for path in (executable, mpiexec):
        require(path.is_file() and os.access(path, os.X_OK), f"not an executable file: {path}")
    started = time.monotonic()
    metrics = dict.fromkeys(("runs", "cut_cells_geomB", "hex_cells_geomA", "max_T_err",
                             "max_U_err_gated", "k1_cut_quadratic_residual", "max_np_diff_U",
                             "wall_seconds_total", "wall_seconds_per_run_max"), 0)
    with tempfile.TemporaryDirectory(prefix="chipcae-chain-") as temporary:
        for geometry in ("A", "B"):
            for temperature in ("U", "Z"):
                for order in (1, 2):
                    pair = []
                    for ranks in (1, 2):
                        run = run_one(executable, mpiexec, Path(temporary),
                                      geometry, temperature, order, ranks)
                        pair.append(run)
                        metrics["runs"] += 1
                        metric = "hex_cells_geomA" if geometry == "A" else "cut_cells_geomB"
                        metrics[metric] += run["cells"]["hex" if geometry == "A" else "cut"]
                        metrics["max_T_err"] = max(metrics["max_T_err"], run["t_error"])
                        metric = "max_U_err_gated" if run["gated"] else "k1_cut_quadratic_residual"
                        metrics[metric] = max(metrics[metric], run["u_error"])
                        metrics["wall_seconds_per_run_max"] = max(
                            metrics["wall_seconds_per_run_max"], run["seconds"])
                    try:
                        diff = compare_ranks(*pair)
                    except Exception as exc:
                        raise AssertionError(f"{geometry}/{temperature}/k{order} np comparison: {exc}\n"
                                             + "\n".join(run["diagnostic"] for run in pair)) from exc
                    metrics["max_np_diff_U"] = max(metrics["max_np_diff_U"], diff)
    require(metrics["runs"] == 16, f"runs: actual={metrics['runs']}, expected=16")
    metrics["wall_seconds_total"] = time.monotonic() - started
    print(json.dumps(metrics, allow_nan=False), flush=True)


if __name__ == "__main__":
    try:
        main()
    except Exception as error:
        print(f"FAIL: {error}", file=sys.stderr, flush=True)
        sys.exit(1)
