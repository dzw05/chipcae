#!/usr/bin/env python3
"""fvm-elastic-api/1.0 (I14) fixture checker. Standard library only. Baseline main 8a182e1.

  python3 check.py                    # self-check: expected.json re-derived from input.txt
  python3 check.py --actual a.json    # compare an implementation dump (format of dump_actual.cpp)

Tolerances (contract §7; top-sample rule §5 = gen.is_top):
  linear stress-free patches: |U - U_exact| <= 1e-9 * U_mag_max (cell, face, top_samples z);
  warpage_pv <= 1e-9 * U_mag_max; top_samples x,y == face centroid exactly;
  prescribed faces: U_face == prescribed value bitwise; face_prescribed exact;
  U_mag_max == max|U_cell| (rel 1e-13); method strings exact;
  Timoshenko strip: |kappa_fit - kappa_ref| <= kappa_rel_tol*|kappa_ref| and same sign;
  errors: path exact, reason exact (or prefix + required tokens for solver failure).
Exit 0 and print OK only if every check passes; otherwise print FAIL lines, exit 1.
"""
import json, math, os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gen  # noqa: E402

fails = []


def fail(msg):
    fails.append(msg)
    print("FAIL", msg)


def load(name):
    with open(os.path.join(HERE, name)) as fh:
        return json.load(fh)


def read_input(path):
    tok = open(path).read().split()
    it = iter(tok)
    nxt = lambda: next(it)
    nc, nf = int(nxt()), int(nxt())
    cells, faces = [], []
    for _ in range(nc):
        v = float(nxt()); cen = [float(nxt()) for _ in range(3)]
        gid, layer, rank = int(nxt()), int(nxt()), int(nxt())
        C = [float(nxt()) for _ in range(36)]; a = [float(nxt()) for _ in range(3)]; dT = float(nxt())
        cells.append(dict(volume=v, centroid=cen, gid=gid, layer=layer, rank=rank, C=C, alpha=a, dT=dT))
    for _ in range(nf):
        lo, hi, side = int(nxt()), int(nxt()), int(nxt()); area = float(nxt())
        nrm = [float(nxt()) for _ in range(3)]; fc = [float(nxt()) for _ in range(3)]; emb = int(nxt())
        faces.append(dict(lo=lo, hi=hi, side=side, area=area, normal=nrm, centroid=fc, emb=emb))
    z_top = float(nxt()); support = nxt(); pc = nxt(); rtol = float(nxt()); max_iter = int(nxt())
    fs = [int(nxt()) for _ in range(int(nxt()))]
    fl = [int(nxt()) for _ in range(int(nxt()))]
    pres = []
    for _ in range(int(nxt())):
        pres.append(dict(face=int(nxt()), U=[float(nxt()) for _ in range(3)]))
    rest = list(it)  # optional is_cut trailer: count then flags (absent = empty)
    is_cut = [int(v) for v in rest[1:1 + int(rest[0])]] if rest else None
    return dict(cells=cells, faces=faces, z_top=z_top, support=support, preconditioner=pc, rtol=rtol,
                max_iter=max_iter, fixed_side=fs, fixed_layer=fl, prescribed=pres, is_cut=is_cut)


def fit_curvature(samples, length):
    """Port of #207 test_fvm_bimetal.cpp fit_curvature (MGS QR on 1, x, x^2, y over |x|<=1/4)."""
    rows, vals = [], []
    for s in samples:
        x = (s[0] - length / 2) / length
        if abs(x) <= 0.25:
            rows.append([1.0, x, x * x, s[1] / length]); vals.append(s[2])
    if len(rows) < 12:
        raise ValueError("fewer than 12 central samples")
    q, r, rhs, active = [], [[0.0] * 4 for _ in range(4)], [0.0] * 4, 4
    for j in range(4):
        v = [row[j] for row in rows]
        for k in range(j):
            r[k][j] = sum(a * b for a, b in zip(q[k], v))
            v = [vi - r[k][j] * qk for vi, qk in zip(v, q[k])]
        n = math.sqrt(sum(a * a for a in v))
        if j == 3 and n <= 1e-13:
            active = 3; break
        r[j][j] = n; v = [a / n for a in v]; q.append(v)
        rhs[j] = sum(a * b for a, b in zip(v, vals))
    c = [0.0] * 4
    for i in range(active - 1, -1, -1):
        c[i] = (rhs[i] - sum(r[i][j] * c[j] for j in range(i + 1, active))) / r[i][i]
    return -2 * c[2] / (length * length)


def selfcheck(names):
    # Reference formula sanity (same hand values as #207 reference_sanity).
    if abs(gen.timoshenko(25e9, 0.001, 1e-5, 25e9, 0.001, 2e-5, 80) - 0.6) > 1e-14:
        fail("timoshenko equal-layer hand value 0.6")
    pts = [[(i + .5) / 20, j * .1, 3 + .2 * ((i + .5) / 20) + .4 * j * .1 - .6 * ((i + .5) / 20) ** 2 / 2]
           for i in range(20) for j in range(3)]
    if abs(fit_curvature(pts, 1) - 0.6) > 1e-11:
        fail("fit_curvature recovers 0.6")
    for name in names:
        exp = load(f"{name}/expected.json")
        case = read_input(os.path.join(HERE, name, "input.txt"))
        if not exp["ok"]:
            if exp.get("path") != gen.PATH or not exp.get("reason"):
                fail(f"{name}: negative case needs path {gen.PATH} and reason")
            continue
        if exp["warpage_method"] != gen.WARP or exp["U_mag_method"] != gen.UMAG:
            fail(f"{name}: method strings")
        if exp.get("kind") == "timoshenko":
            k = gen.timoshenko(25e9, 0.001, 1e-5, 110e9, 0.001, 17e-6, 80.0)
            if abs(k - exp["kappa_ref"]) > 1e-12 * abs(k):
                fail(f"{name}: kappa_ref {exp['kappa_ref']} != closed form {k}")
            continue
        if case["is_cut"]:
            # Cut cells: face-moment identity sum A n (x_f-x_c)^T / V = I and closure sum A n = 0 (elastic.cpp:133-149).
            nc = len(case["cells"])
            if len(case["is_cut"]) != nc:
                fail(f"{name}: is_cut length")
            mom = [[[0.0] * 3 for _ in range(3)] for _ in range(nc)]; clo = [[0.0] * 3 for _ in range(nc)]
            for f in case["faces"]:
                for c, sg in ((f["lo"], 1), (f["hi"], -1)):
                    if c < 0:
                        continue
                    for i in range(3):
                        sf = sg * f["area"] * f["normal"][i]; clo[c][i] += sf
                        for j in range(3):
                            mom[c][i][j] += sf * (f["centroid"][j] - case["cells"][c]["centroid"][j])
            for c in range(nc):
                if case["is_cut"][c]:
                    v = case["cells"][c]["volume"]
                    e = max(abs(mom[c][i][j] / v - (i == j)) for i in range(3) for j in range(3))
                    if e > 1e-12 or max(abs(t) for t in clo[c]) > 1e-12 * sum(f["area"] for f in case["faces"]):
                        fail(f"{name}: cut cell {c} moment/closure defect {e}")
        # Re-derive the linear field from input.txt and compare with expected.json.
        rigid = case["support"] == "Rigid321"
        if rigid:
            x0, b = gen.mean_centroid(case), (0.0, 0.0, 0.0)
        else:
            # Fixed: recover A=alpha*dT and b from the first prescribed face, then check all faces agree.
            a = case["cells"][0]["alpha"]; dT = case["cells"][0]["dT"]; p = case["prescribed"][0]
            x0 = (0.0, 0.0, 0.0)
            b = tuple(p["U"][i] - a[i] * dT * case["faces"][p["face"]]["centroid"][i] for i in range(3))
        ref = gen.linear_expected(case, x0, b, rigid)
        if len({tuple(c["alpha"]) for c in case["cells"]}) != 1 or len({c["dT"] for c in case["cells"]}) != 1:
            fail(f"{name}: linear patch requires uniform alpha*dT")
        scale = ref["U_mag_max"]
        for f in ("U_cell", "U_face", "top_samples"):
            if len(ref[f]) != len(exp[f]):
                fail(f"{name}: {f} length"); continue
            d = max(abs(x - y) for A, B in zip(ref[f], exp[f]) for x, y in zip(A, B))
            if d > 1e-12 * scale:
                fail(f"{name}: expected {f} deviates from closed form by {d}")
        if ref["face_prescribed"] != exp["face_prescribed"]:
            fail(f"{name}: face_prescribed")
        if abs(ref["U_mag_max"] - exp["U_mag_max"]) > 1e-13 * scale or exp["warpage_pv"] != 0.0:
            fail(f"{name}: U_mag_max / warpage_pv")
        for p in case["prescribed"]:
            fc = case["faces"][p["face"]]
            if fc["hi"] >= 0 or fc["emb"]:
                fail(f"{name}: prescribed face {p['face']} not exterior")


def compare(names, actual):
    for name in names:
        exp = load(f"{name}/expected.json")
        if name not in actual:
            fail(f"{name}: missing in actual"); continue
        act = actual[name]
        if act.get("ok") != exp["ok"]:
            fail(f"{name}: ok={act.get('ok')} expected {exp['ok']} ({act.get('reason')})"); continue
        if not exp["ok"]:
            if act["path"] != exp["path"]:
                fail(f"{name}: path {act['path']!r} != {exp['path']!r}")
            if exp["reason_match"] == "exact":
                if act["reason"] != exp["reason"]:
                    fail(f"{name}: reason {act['reason']!r} != {exp['reason']!r}")
            else:
                r = act["reason"]
                if not r.startswith(exp["reason"]) or "INPUT_INVALID" in r or not all(
                        t in r for t in (" KSP failure reason=", " iterations=", " physical residual=")):
                    fail(f"{name}: solver-failure reason {r!r}")
            continue
        case = read_input(os.path.join(HERE, name, "input.txt"))
        if act["warpage_method"] != exp["warpage_method"] or act["U_mag_method"] != exp["U_mag_method"]:
            fail(f"{name}: method strings")
        if not (len(act["U_cell"]) == len(case["cells"]) and len(act["U_face"]) == len(case["faces"])
                and len(act["face_prescribed"]) == len(case["faces"])):
            fail(f"{name}: output lengths"); continue
        if not (0 <= act["iterations"] <= case["max_iter"]) or not (math.isfinite(act["residual"]) and act["residual"] >= 0):
            fail(f"{name}: iterations/residual")
        umax = max(math.sqrt(sum(v * v for v in u)) for u in act["U_cell"])
        if abs(act["U_mag_max"] - umax) > 1e-13 * umax + 1e-30:
            fail(f"{name}: U_mag_max != max|U_cell|")
        tops = [f for f in case["faces"] if gen.is_top(f, case["z_top"])]
        if len(act["top_samples"]) != len(tops) or any(
                s[0] != f["centroid"][0] or s[1] != f["centroid"][1] for s, f in zip(act["top_samples"], tops)):
            fail(f"{name}: top_samples selection/order")
        # #221 diagnostics (elastic.hpp:73-77): presence and range; uncut inputs have zero defect.
        gids = {c["gid"] for c in case["cells"]}
        cut = bool(case["is_cut"]) and any(case["is_cut"])
        if not (0 < act.get("min_dn_ratio", -1) <= 1 + 1e-15 and act.get("min_dn_gid") in gids
                and act.get("gradient_corrections", -1) >= 0
                and 0 <= act.get("max_identity_defect", -1) <= (1e-10 if cut else 0.0)):
            fail(f"{name}: diagnostics min_dn_ratio/min_dn_gid/gradient_corrections/max_identity_defect")
        if "n_top_embedded" in exp:
            ne = sum(1 for f in tops if f["emb"])
            if ne != exp["n_top_embedded"] or ne == 0:
                fail(f"{name}: embedded top samples {ne} != {exp['n_top_embedded']}")
        if exp.get("kind") == "timoshenko":
            k = fit_curvature(act["top_samples"], exp["L"])
            rel = abs(k - exp["kappa_ref"]) / abs(exp["kappa_ref"])
            print(f"  {name}: kappa_fit={k!r} kappa_ref={exp['kappa_ref']!r} rel_err={rel:.4g}")
            if k * exp["kappa_ref"] <= 0 or rel > exp["kappa_rel_tol"]:
                fail(f"{name}: Timoshenko curvature rel_err {rel} > {exp['kappa_rel_tol']}")
            continue
        scale = exp["U_mag_max"]
        for f in ("U_cell", "U_face", "top_samples"):
            d = max(abs(x - y) for A, B in zip(act[f], exp[f]) for x, y in zip(A, B))
            if d > 1e-9 * scale:
                fail(f"{name}: {f} max deviation {d} > 1e-9*U_mag_max")
        if act["face_prescribed"] != exp["face_prescribed"]:
            fail(f"{name}: face_prescribed")
        for p in case["prescribed"]:
            if act["U_face"][p["face"]] != p["U"]:
                fail(f"{name}: prescribed face {p['face']} not returned bitwise")
        if not (0 <= act["warpage_pv"] <= 1e-9 * scale):
            fail(f"{name}: warpage_pv {act['warpage_pv']} on a stress-free patch")
        if abs(act["U_mag_max"] - scale) > 1e-9 * scale:
            fail(f"{name}: U_mag_max {act['U_mag_max']} vs exact {scale}")


def main():
    names = sorted(load("cases.json")["cases"])
    selfcheck(names)
    if "--actual" in sys.argv:
        with open(sys.argv[sys.argv.index("--actual") + 1]) as fh:
            compare(names, json.load(fh))
    if fails:
        print(f"FAIL ({len(fails)})"); sys.exit(1)
    print(f"OK ({len(names)} cases{', actual compared' if '--actual' in sys.argv else ', self-check'})")


if __name__ == "__main__":
    main()
