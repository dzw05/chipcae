"""Three-cell hand solution, including a passive neighbour and a moving peak."""
import csv
import math
from pathlib import Path
import subprocess
import sys
import tempfile


def run(*args, ok=True, diagnostics=()):
    r = subprocess.run([sys.argv[1], *args], capture_output=True, text=True, timeout=8)
    for item in diagnostics:
        assert item in r.stderr, r
    if ok:
        assert r.returncode == 0, r.stderr
        return list(csv.DictReader(r.stdout.splitlines()))
    assert r.returncode > 0 and r.stderr and not r.stdout, r


def near(row, key, value):
    assert math.isclose(float(row[key]), value, abs_tol=1e-10, rel_tol=1e-12), row


grid = "3 1 1  0 1 2 3  0 1  0 1"
mapped = "scalar 1  1 1 1  0 0 0  0 0 0 0"
dies = "2 A 0 0 0 2 1 1 1  B 2 0 0 3 1 1 2"
case = f"{grid} {mapped} 300 300 2  1 0 0 0 1 1 1 18 {dies}"
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "input"
    old, new = path.with_suffix(".old"), path.with_suffix(".new")
    path.write_text(case)
    # Gbottom=2, Gtop=1, adjacent G=1, diagonal (4,5,4).
    rows = run("solve", path, old, "sparse")
    assert [r["die_id"] for r in rows] == ["A", "B"]
    near(rows[0], "peak_K", 304.75)
    near(rows[0], "report_K", 301)
    near(rows[1], "peak_K", 300.25)
    path.write_text(case.replace("scalar", "diag3").replace("0 0 0 1 1 1 18", "1 0 0 2 1 1 22.5"))
    run("solve", path, new, "matrix-free")
    rows = run("compare", old, new, "A")
    near(rows[0], "old_hot_delta_K", -3.5)
    near(rows[0], "new_peak_K", 305)
    near(rows[0], "new_x_m", 1.5)
    near(rows[0], "peak_delta_K", .25)
    near(rows[0], "report_delta_K", 4)
    near(rows[1], "peak_delta_K", 1)
    assert rows[1]["affected_neighbor"] == "1"

    near(rows[1], "old_power_W", 18)
    near(rows[1], "new_power_W", 22.5)
    near(rows[1], "threshold_K", 1e-6)
    quiet = run("compare", old, new, "A", "--threshold-K", "1.5")
    near(quiet[1], "threshold_K", 1.5)
    assert quiet[1]["affected_neighbor"] == "0"
    for bad in ["-1", "nan", "inf", "1K"]:
        run("compare", old, new, "A", "--threshold-K", bad, ok=False)

    # Shift the mesh so the original peak leaves die A, retaining its report.
    path.write_text(case.replace("0 1 2 3", "0.6 1 2 3").replace(
        "0 0 0 1 1 1 18", "1 0 0 2 1 1 0"))
    run("solve", path, new)
    moved = run("compare", old, new, "A")
    assert moved[0]["old_hot_now_K"] == "POINT_MISSING"
    near(moved[0], "report_now_K", 300)
    # Projection flags are bytes. Every nonzero flag must be surfaced.
    path.write_text(case.replace(mapped, "diag3 1 1 5 1 0 0 0 1 0 2 0"))
    flagged = subprocess.run([sys.argv[1], "solve", path, new], capture_output=True,
                             text=True, check=True, timeout=8)
    assert "direction_count=1" in flagged.stderr
    near(next(csv.DictReader(flagged.stdout.splitlines())), "peak_K", 304.75)
    for key in ("iterations=", "residual=", "global_W=", "max_cell_W="):
        assert key in flagged.stderr, flagged
    for a, b, version in [(old, new, "new"), (new, old, "old")]:
        rows = run("compare", a, b, "A", diagnostics=("方向性未表达", version + "_direction_count=1"))
        assert [r[version + "_direction_count"] for r in rows] == ["1", "0"]
    # A flag outside both dies still requires the global warning.
    outside = case.replace(mapped, "diag3 1 1 5 1 0 0 0 1 1 0 0")
    path.write_text(outside.replace("A 0 0 0", "A 1 0 0"))
    run("solve", path, new)
    rows = run("compare", old, new, "A", diagnostics=("方向性未表达", "new_direction_count=1"))
    assert [r["new_direction_count"] for r in rows] == ["0", "0"]
    # Reject inconsistent metadata even when both field payloads are complete.
    lines = new.read_text().splitlines()
    lines[6] = "18 2"
    new.write_text("\n".join(lines))
    run("compare", old, new, "A", ok=False, diagnostics=("direction counts",))
    for bc in ["301 300 2", "300 301 2", "300 300 3"]:
        path.write_text(case.replace("300 300 2", bc))
        run("solve", path, new, "--max-cells", "10000000")
        run("compare", old, new, "A", ok=False, diagnostics=("boundary mismatch",))
        run("compare", old, new, "A", "--allow-boundary-mismatch",
            diagnostics=("WARNING", "boundary mismatch"))
    run("solve", path, new, "--max-cells", "2", ok=False)
    run("compare", old, new, "A", "--max-cells", "2", ok=False,
        diagnostics=("storage limit",))
    # Both probes on B move outside the new domain with no peak change.
    cold = case.replace(" 18 ", " 0 ")
    other = path.with_suffix(".cold")
    path.write_text(cold)
    run("solve", path, other)
    path.write_text(cold.replace("0 1 2 3", "0 1 1.5 2"))
    run("solve", path, new)
    absent = run("compare", other, new, "A")[1]
    assert absent["old_hot_now_K"] == absent["report_now_K"] == "POINT_MISSING"
    assert absent["affected_neighbor"] == "UNKNOWN"
    run("solve", path, new, "unsupported", ok=False)
    run("solve", path, path, ok=False)

    for bad in ["-1", "2147483647 2 3", "50000 50000 50000", "9" * 1000000,
                grid + " scalar 4294967295", case + " junk", case[:-1],
                case.replace("scalar", "inplane2_kz"), case.replace("1 1 1 18", "1 1 1 nan"),
                case.replace(mapped, "scalar 1 1 2 1 0 0 0 0 0 0 0"),
                case.replace(mapped, "scalar 1 1 1 1 0 1 0 0 0 0 0"),
                case.replace(mapped, mapped[:-1] + "1"),
                case.replace(" B ", " A "), case.replace("1 1 2", "1 1 3"),
                case.replace("B 2 0 0", "B 1 0 0"),
                case.replace(dies, "4294967295"),
                case.replace("300 300 2  1", "300 300 2  999999999")]:
        path.write_text(bad)
        run("solve", path, new, "matrix-free", ok=False)
    run("compare", old, new, "missing", ok=False)
    new.write_text("cc_struct_tpfa/1-K 999999999 100 100")
    run("compare", old, new, "A", ok=False)
