"""Rebuild the synthetic inputs without invoking the solver."""
import hashlib
import itertools
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent
RATIOS = (1, 10, 100, 1000)
# Historical synthetic input only. Both baseline IDs and the corrected 100:1
# coarsening schedule were fixed before the original scan.
SOURCE = "252bd291dfb45723a95b5090ece15d5c098fefc02bd69e60e4bb309a2f95160e"


def generate():
    layouts = {
        "uniform": (list(range(10)), list(range(8)), 12),
        "segmented": ([0, .5, 1, 2, 3, 4, 5, 6, 7.5, 9],
                      [0, 1.5, 3, 4, 5, 6, 6.5, 7], 17),
    }
    levels = {
        1: [(2, 2)] * 3 + [(2, 1)],
        10: [(2, 1)] + [(2, 2)] * 3,
        100: [(2, 1)] * 3 + [(2, 2)] + [(1, 2)] * 2,
        1000: [(2, 1)] * 4 + [(1, 2)] * 3,
    }
    cases = []
    for name, a, j, t in itertools.product(layouts, RATIOS, (1, 100, 1000, 10000), RATIOS):
        base = layouts[name][2]
        cases.append(dict(id=f"{name}-a{a}-j{j}-t{t}", layout=name, kx_kz=a,
                          jump=j, aspect=t, materials={"A": [1]*3, "a": [a*j, j, j]},
                          baseline_id=f"{name}-a1-j1-t1", baseline=base, budget=3*base//2))
    return dict(input_sha256=SOURCE, max_iterations=120, original_relative=3e-10,
                threads=1, operator="stencil", coarsening="auto", steps_xy=levels,
                shape=[9, 7, 12], blocks_xy=[3, 2], block_ids=[1, 3, 5, 11, 13, 17],
                layouts={name: dict(x_m=[v/1000 for v in x], y_m=[v/1000 for v in y])
                         for name, (x, y, _) in layouts.items()},
                z_m={t: [v/(1000*t) for v in [0, 1, 2, 3, 4, 4.8, 6, 7, 8, 9, 10, 11, 12]]
                     for t in RATIOS}, layers=list("AAAaaaAAAaaa"),
                boundary=dict(bottom_K=308.15, ambient_K=308.15, top_W_m2K=5000,
                              sides="adiabatic"),
                sources=[dict(lo_fraction=[.21, .33, .52], hi_fraction=[.61, .73, .86],
                              power_W=.03)], cases=cases, sizing_shape=[250, 200, 20],
                rss_limit_bytes=400_000_000)


if __name__ == "__main__":
    data = (json.dumps(generate(), sort_keys=True, separators=(",", ":")) + "\n").encode()
    (ROOT / "scan.json").write_bytes(data)
    (ROOT / "SHA256SUMS").write_text(hashlib.sha256(data).hexdigest() + "  scan.json\n")
