"""Product bilayer bending: analytic accuracy, convergence, MPI and two PCs."""
import json
import math
from pathlib import Path
import resource
import shutil
import subprocess
import sys
import tempfile
import time

START = time.perf_counter()
BUDGET = 600
try:
    import h5py
    import numpy as np
except ImportError as error:
    print(f"SKIP: h5py and numpy must be importable: {error}", flush=True)
    sys.exit(77)

exe, launcher, source_argument = sys.argv[1:]
source = Path(source_argument).resolve()
sys.path.insert(0, str(source / "tools/vv"))
sys.path.insert(0, str(source))
from tools.vv.derive_cards import timoshenko
from tools.vv.real_case_e2e import decode_events

# Frozen producer contract: apps/chipcae-solve/fem-vem-output-1.0.md.
OUTPUT_CONTRACT = "chipcae.solve.fem_vem-output/1.0"


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def write(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def positive_finite(value):
    return type(value) in (int, float) and math.isfinite(value) and value > 0


def reference():
    W_ref = abs(timoshenko(100e9, .02, 5e-6, 200e9, .02, 15e-6, -100)) / 4
    m, n, h = 1, .5, .04
    W_closed = (6 * abs(15e-6 - 5e-6) * abs(-100) * (1 + m)**2
                / (h * (3 * (1 + m)**2 + (1 + m*n) * (m*m + 1 / (m*n)))) / 4)
    values = (W_ref, W_closed, 1 / 110)
    assert all(positive_finite(value) for value in values), ("G0", values)
    for left, right in ((W_ref, W_closed), (W_ref, 1 / 110), (W_closed, 1 / 110)):
        difference = abs(left - right) / right
        assert difference <= 1e-12, f"G0 reference mismatch: {values!r}, relative={difference:.17g}"
    print(f"G0 W_ref={W_ref:.17g} W_closed={W_closed:.17g} hand=1/110 m", flush=True)
    return W_ref


def fixture(work):
    """Validate the existing synthetic fixture before changing any inputs."""
    case = read(work / "case.json")
    assert case["stack"] == {"ref": "stack.json"}
    assert case["materials"] == {"ref": "materials.json"}
    stack = read(work / case["stack"]["ref"])
    assert stack["unit"] == "m"
    assert stack["outline"] == {"box": [0, 0, 1, 1],
                                "polygon": [[0, 0], [1, 0], [1, 1], [0, 1]]}
    assert stack["symmetry"] == "none"
    assert stack["layers"] == [
        {"name": name, "kind": "Explicit", "material": name, "thickness": .02,
         "n_elem_min": 1, "grading": 1} for name in ("base", "top")]
    materials = read(work / case["materials"]["ref"])["materials"]
    assert [material["id"] for material in materials] == ["base", "top"]
    for material, E, alpha in zip(materials, (100e9, 200e9), (5e-6, 15e-6)):
        assert material["unit_system"] == "SI"
        assert material["model"] == "thermo_elastic"
        assert material["elastic"] == {
            "symmetry": "isotropic", "table": {
                "temperatures": [300], "columns": {"E": [E], "nu": [0]},
                "interpolation": "constant", "extrapolation": "clamp"}}
        assert material["thermal_expansion"] == {
            "symmetry": "isotropic", "cte_type": "tangent",
            "stress_free_temperature": 400, "table": {
                "temperatures": [300], "columns": {"alpha": [alpha]},
                "interpolation": "constant", "extrapolation": "clamp"}}
    assert case["constraints"] == {"rigid": "3-2-1"}
    assert case["loads"] == [{"type": "uniform_temperature", "T_ref": 400, "T_target": 300}]
    assert case["output"]["warpage"]["remove_rigid"] == "best_fit_plane"
    return case


def child_rss_mib():
    peak = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss
    if sys.platform == "darwin":
        return peak / (1024 * 1024)
    if sys.platform.startswith("linux"):
        return peak / 1024
    raise AssertionError(f"unsupported ru_maxrss units on platform {sys.platform!r}")


def text_output(value):
    if isinstance(value, bytes):
        return value.decode("utf-8", errors="replace")
    return value or ""


def execute(command, work):
    remaining = BUDGET - (time.perf_counter() - START)
    assert remaining > 0, "cost: 600 s total budget exhausted before launch"
    print(f"command={command!r}", flush=True)
    try:
        result = subprocess.run(command, cwd=work, capture_output=True, text=True,
                                timeout=remaining)
    except subprocess.TimeoutExpired as error:
        print(f"returncode=unavailable (timeout {remaining:.6g} s)\n"
              f"stdout:\n{text_output(error.stdout)}\nstderr:\n{text_output(error.stderr)}",
              flush=True)
        raise AssertionError("cost: CLI exceeded remaining total budget") from error
    except OSError as error:
        print(f"returncode=unavailable (launcher failure)\nstdout:\n\nstderr:\n{error}",
              flush=True)
        raise AssertionError(f"CLI launch failed: {command!r}") from error
    print(f"returncode={result.returncode}\nstdout:\n{result.stdout}\nstderr:\n{result.stderr}",
          flush=True)
    return result


def displacements(path):
    # Output contract 1.0, "Vertex displacement subset" (including MPI rows).
    with h5py.File(path, "r") as fields:
        assert np.array_equal(fields["VTKHDF"].attrs["Version"], [2, 8])
        points = fields["VTKHDF/hex/Points"][:]
        displacement = fields["VTKHDF/hex/PointData/U"][:]
    assert points.dtype.kind == displacement.dtype.kind == "f", (points.dtype, displacement.dtype)
    assert points.dtype.itemsize == displacement.dtype.itemsize == 8, (points.dtype, displacement.dtype)
    assert points.ndim == 2 and points.shape[0] > 0 and points.shape[1] == 3, points.shape
    assert displacement.shape == points.shape, (points.shape, displacement.shape)
    assert np.all(np.isfinite(points)), "G5 non-finite coordinates"
    assert np.all(np.isfinite(displacement)), "G5 non-finite displacement"
    for point, first_component in (((0, 0, 0), 0), ((1, 0, 0), 1), ((0, 1, 0), 2)):
        selected = np.all(np.isclose(points, point, rtol=0, atol=1e-14), axis=1)
        assert np.any(selected), f"G5 missing anchor vertex {point}"
        constrained = displacement[selected, first_component:]
        assert np.all(np.abs(constrained) <= 1e-12), ("G5", point, constrained)
    # Every duplicate is checked above; deduplicate coordinates for uniqueness.
    zero = np.abs(displacement) <= 1e-12
    candidates = np.unique(points[np.all(zero, axis=1)], axis=0)
    assert candidates.shape == (1, 3), ("G5 ambiguous A", candidates)
    anchor = candidates[0]
    assert np.allclose(anchor, (0, 0, 0), rtol=0, atol=1e-14), anchor
    for axis, first_component, expected in ((0, 1, (1, 0, 0)), (1, 2, (0, 1, 0))):
        other_axes = [component for component in range(3) if component != axis]
        on_axis = np.all(np.isclose(points[:, other_axes], anchor[other_axes],
                                   rtol=0, atol=1e-14), axis=1)
        eligible = (on_axis & (points[:, axis] > anchor[axis] + 1e-14)
                    & np.all(zero[:, first_component:], axis=1))
        candidates = np.unique(points[eligible], axis=0)
        assert candidates.shape == (1, 3), ("G5 ambiguous B/C", axis, candidates)
        assert np.allclose(candidates[0], expected, rtol=0, atol=1e-14), candidates
    print("G5 unique anchors A=(0,0,0):xyz B=(1,0,0):yz C=(0,1,0):z", flush=True)


def artifacts(output, nx, nz, pc):
    # Output contract 1.0 covers this whole bundle, not only the JSON payload.
    evidence = [event for event in decode_events(output / "events.bin")
                if event["kind"] == 20 and event["message"].startswith("VEM_LINEAR ")]
    assert len(evidence) == 1, f"G1 expected one VEM_LINEAR LogLine: {evidence!r}"
    event = evidence[0]
    assert (event["level"], event["rank"], event["code"], event["error_code"]) == (1, 0, "", 0), event
    linear = json.loads(event["message"].removeprefix("VEM_LINEAR "))
    assert linear.get("output_contract") == OUTPUT_CONTRACT, ("G1 output contract", linear)
    assert type(linear["order"]) is int and linear["order"] == 2, linear
    manifest = read(output / "manifest.json")
    assert manifest["schema_version"] == "chipcae.results/1.0", manifest
    assert manifest["units"] == "SI", manifest
    mesh = manifest.get("mesh")
    assert isinstance(mesh, dict), f"G1 missing/invalid mesh summary: {mesh!r}"
    counts = tuple(mesh.get(key) for key in ("nx0", "ny0", "nz"))
    assert all(type(value) is int for value in counts) and counts == (nx, nx, nz), counts
    summary = manifest["summary"]
    assert isinstance(summary, list), summary
    warpages = [item for item in summary if item.get("name") == "warpage_pv"]
    assert len(warpages) == 1, f"expected one warpage_pv summary: {warpages!r}"
    warpage = warpages[0]
    assert warpage["unit"] == "m", warpage
    assert positive_finite(warpage["value"]), warpage
    assert type(warpage["step"]) is int and warpage["step"] == 0, warpage
    assert warpage["method"] == ("Hex27 Q2 + prism VEM k=2 top point DOFs; "
                                  "least-squares plane removal"), warpage
    assert type(linear["reason"]) is int and linear["reason"] > 0, linear
    assert positive_finite(linear["rhs_norm"]), linear
    residual = linear["residual_norm"]
    assert type(residual) in (int, float) and math.isfinite(residual) and residual >= 0, linear
    ratio = residual / linear["rhs_norm"]
    assert ratio <= 1e-7, ("G1 true residual ratio", ratio, linear)
    assert linear["pc_requested"] == pc and linear["pc_used"] == pc, linear
    displacements(output / "out/step-0.vtkhdf")
    return warpage["value"], counts, linear["reason"], ratio


def run(name, nx, nz, ranks, pc, W_ref):
    started = time.perf_counter()
    with tempfile.TemporaryDirectory(prefix=f"bimetal-fem-vem-{name}-") as tmp:
        work = Path(tmp) / "data"
        shutil.copytree(source / "tests/integration/bimetal/data", work)
        case = fixture(work)
        case["physics"] = [{"id": "mech", "solver": "fem_vem.solid"}]
        case["solver"]["linear"] = {"preconditioner": pc}
        case["mesh"].update(nx=nx, ny=nx, min_elems_per_layer=nz // 2)
        write(work / "case.json", case)
        profile = work / f"profile-ranks{ranks}.json"
        assert read(profile)["ranks"] == ranks
        output = work / "solve"
        command = [exe, "--case", str(work / "case.json"), "--profile", str(profile),
                   "--out", str(output)]
        if ranks == 2:
            command = [launcher, "-n", "2", *command]
        print(f"run={name} mesh={(nx, nx, nz)} ranks={ranks} pc={pc}", flush=True)
        result = execute(command, work)
        peak = child_rss_mib()
        print(f"{name} cumulative child high-water RSS={peak:.6f} MiB", flush=True)
        assert peak <= 1024, f"cost: cumulative child high-water RSS={peak} MiB >1024"
        assert result.returncode == 0, f"G1 {name}: CLI returncode={result.returncode} (see output above)"
        measured, counts, reason, ratio = artifacts(output, nx, nz, pc)
        error = abs(measured - W_ref) / W_ref
        elapsed = time.perf_counter() - started
        print(f"实测 {name}: mesh={counts} ranks={ranks} pc={pc} reason={reason} "
              f"residual_ratio={ratio:.17g} W_h={measured:.17g} e_h={error:.17g} "
              f"wall_s={elapsed:.6f} cumulative_child_high_water_MiB={peak:.6f}", flush=True)
        return measured, error


def main():
    W_ref = reference()  # G0 must precede every solve, including mutation checks.
    child_rss_mib()  # Fail explicitly if platform RSS units are unsupported.
    runs = {name: run(name, nx, nz, ranks, pc, W_ref) for name, nx, nz, ranks, pc in (
        ("A", 4, 2, 1, "boomeramg"), ("B", 8, 4, 1, "boomeramg"),
        ("C", 4, 2, 2, "boomeramg"), ("D", 4, 2, 1, "gamg"))}
    W_A, e_A = runs["A"]
    W_B, e_B = runs["B"]
    W_C, _ = runs["C"]
    W_D, e_D = runs["D"]
    mpi_difference = abs(W_C - W_A) / W_A
    pc_difference = abs(W_D - W_A) / W_A
    print(f"G2 e_A={e_A:.17g} e_B={e_B:.17g}; G3 plateau=0.001; "
          f"G4 MPI_relative={mpi_difference:.17g}; "
          f"G6 e_D={e_D:.17g} PC_relative={pc_difference:.17g}", flush=True)
    if e_A > 0 and e_B > 0:
        print(f"diagnostic log2(e_A/e_B)={math.log2(e_A/e_B):.17g}", flush=True)
    assert e_A <= .03 and e_B <= .03, ("G2 3% accuracy", runs)
    assert e_B <= e_A + .001, ("G3 mesh monotonicity", runs)
    assert mpi_difference <= 1e-8, ("G4 MPI agreement", mpi_difference)
    assert e_D <= .03 and pc_difference <= 1e-6, ("G6 second preconditioner", runs, pc_difference)
    elapsed = time.perf_counter() - START
    print(f"total_wall_s={elapsed:.6f} budget_s={BUDGET}", flush=True)
    assert elapsed <= BUDGET, f"cost: total elapsed {elapsed} s >{BUDGET}"


if __name__ == "__main__":
    main()
