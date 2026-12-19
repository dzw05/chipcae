"""Three-cell hand solution, including a passive neighbour and a moving peak."""
import csv
import math
from pathlib import Path
import subprocess
import sys
import tempfile


def run(*args, ok=True):
    r = subprocess.run([sys.argv[1], *args], capture_output=True, text=True, timeout=8)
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
