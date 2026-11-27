#!/usr/bin/env python3
"""fvm-elastic-api/1.0 fixture generator (I14). Standard library only.

Writes <case>/input.txt (whitespace format read by dump_actual.cpp) and
<case>/expected.json. Positive cases are stress-free thermal states whose exact
solution is a linear displacement field (U = diag(alpha*dT) (x - x0) [+ b]);
any consistent cell-centred FVM reproduces it up to the solve tolerance.
Negative cases carry the exact Error{path, reason} of main 8a182e1 validate()
(#207 5100515 + #221 e6b7238 cut-concave).
"""
import json, math, os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
WARP = "FVM top-face centroids; least-squares plane removal"
UMAG = "FVM cell centers"
PATH = "fvm.elastic"


def axis(n, length, ratio=1.0):
    s = sum(ratio ** i for i in range(n))
    x = [0.0]
    for i in range(n):
        x.append(x[-1] + length * ratio ** i / s)
    x[-1] = length
    return x


def grid(x, y, z):
    """Same numbering as #207 tests/elastic_test_mesh.hpp grid() (sides 0..5 = x-,x+,y-,y+,z-,z+)."""
    n = (len(x) - 1, len(y) - 1, len(z) - 1)
    axes = (x, y, z)
    idx = lambda i, j, k: (i * n[1] + j) * n[2] + k
    cells, faces = [], []
    for i in range(n[0]):
        for j in range(n[1]):
            for k in range(n[2]):
                ijk = (i, j, k)
                c = idx(i, j, k)
                cen = [(x[i] + x[i + 1]) / 2, (y[j] + y[j + 1]) / 2, (z[k] + z[k + 1]) / 2]
                vol = (x[i + 1] - x[i]) * (y[j + 1] - y[j]) * (z[k + 1] - z[k])
                cells.append(dict(volume=vol, centroid=cen, gid=1000003 - 17 * c, layer=k, rank=0))
                for d in range(3):
                    for sign in (-1, 1):
                        if sign < 0 and ijk[d] > 0:
                            continue
                        nxt = list(ijk); nxt[d] += sign
                        internal = 0 <= nxt[d] < n[d]
                        fc = list(cen); fc[d] = axes[d][ijk[d] + (1 if sign > 0 else 0)]
                        nrm = [0.0, 0.0, 0.0]; nrm[d] = float(sign)
                        area = 1.0
                        for q in range(3):
                            if q != d:
                                area *= axes[q][ijk[q] + 1] - axes[q][ijk[q]]
                        faces.append(dict(lo=c, hi=idx(*nxt) if internal else -1,
                                          side=-1 if internal else 2 * d + (1 if sign > 0 else 0),
                                          area=area, normal=nrm, centroid=fc, emb=0))
    return dict(cells=cells, faces=faces, z_top=z[-1])


def iso(E, nu):
    mu = E / (2 * (1 + nu)); lam = E * nu / ((1 + nu) * (1 - 2 * nu))
    c = [0.0] * 36
    for i in range(3):
        for j in range(3):
            c[6 * i + j] = lam + (2 * mu if i == j else 0)
    for i in range(3, 6):
        c[6 * i + i] = mu
    return c


def ortho():
    """Orthotropic C = inverse(S) (engineering constants as in #207 tests orthotropic())."""
    s = [0.0] * 36
    s[0] = 1 / 41e9; s[7] = 1 / 27e9; s[14] = 1 / 13e9
    s[1] = s[6] = -0.19 / 41e9; s[2] = s[12] = -0.13 / 41e9; s[8] = s[13] = -0.17 / 27e9
    s[21] = 1 / 3e9; s[28] = 1 / 5e9; s[35] = 1 / 7e9
    # 3x3 normal block inverse + diagonal shear
    a = [[s[6 * i + j] for j in range(3)] for i in range(3)]
    det = (a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0])
           + a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]))
    inv = [[(a[(j + 1) % 3][(i + 1) % 3] * a[(j + 2) % 3][(i + 2) % 3]
             - a[(j + 1) % 3][(i + 2) % 3] * a[(j + 2) % 3][(i + 1) % 3]) / det for j in range(3)] for i in range(3)]
    c = [0.0] * 36
    for i in range(3):
        for j in range(3):
            c[6 * i + j] = inv[i][j]
    for i in range(3, 6):
        c[6 * i + i] = 1 / s[6 * i + i]
    return c


def problem(mesh, C_of_layer, alpha, dT, support="Rigid321", rtol=1e-12, max_iter=20000, pc="jacobi"):
    for c in mesh["cells"]:
        c["C"] = list(C_of_layer(c["layer"])); c["alpha"] = list(alpha); c["dT"] = dT
    mesh.update(support=support, preconditioner=pc, rtol=rtol, max_iter=max_iter,
                fixed_side=[], fixed_layer=[], prescribed=[])
    return mesh


def linear_expected(case, x0, b=(0.0, 0.0, 0.0), rigid=True):
    """Exact: U(x) = diag(alpha*dT)(x - x0) + b. Valid because eps = eps_th everywhere (sigma = 0)."""
    a = case["cells"][0]["alpha"]; dT = case["cells"][0]["dT"]
    U = lambda p: [a[i] * dT * (p[i] - x0[i]) + b[i] for i in range(3)]
    pres = {p["face"] for p in case["prescribed"]}
    for s in case["fixed_side"]:
        pres |= {k for k, f in enumerate(case["faces"]) if f["hi"] < 0 and f["side"] == s}
    U_cell = [U(c["centroid"]) for c in case["cells"]]
    U_face = [U(f["centroid"]) for f in case["faces"]]
    top = [[f["centroid"][0], f["centroid"][1], U(f["centroid"])[2]]
           for f in case["faces"] if is_top(f, case["z_top"])]
    return dict(ok=True, U_cell=U_cell, U_face=U_face,
                face_prescribed=[1 if k in pres else 0 for k in range(len(case["faces"]))],
                top_samples=top, warpage_pv=0.0,
                U_mag_max=max(math.sqrt(sum(v * v for v in u)) for u in U_cell),
                warpage_method=WARP, U_mag_method=UMAG,
                derivation="sigma=0 linear field; " + ("Rigid321: x0 = arithmetic mean of cell centroids (tensor grid => rotation projection 0)" if rigid else "Fixed: prescribed faces carry the exact field, no rigid removal"))


def is_top(f, z_top):
    """main 8a182e1 elastic.cpp:1248-1251: hi<0 and ((!emb and side==5) or (emb and n_z>0.99 and c_z>=z_top-1e-13))."""
    return f["hi"] < 0 and ((not f["emb"] and f["side"] == 5) or
                            (f["emb"] and f["normal"][2] > 0.99 and f["centroid"][2] >= z_top - 1e-13))


def cut_step():
    """Stepped (L-section) cut body on a 4x3x2 background grid, 4 x 3 x 0.8 mm box.

    The body top z_top = 0.7 mm does not lie on a grid plane, so the upper-layer cells of
    columns i=0..2 are cut to z in [0.4, 0.7] mm and closed by embedded +z faces at z_top
    (these must be top samples). Column i=3 keeps only its lower cells z in [0, 0.4] mm; their
    +z faces at 0.4 mm are embedded but lie below z_top (must not be sampled). The step wall
    x = x3, z in [0.4, 0.7] mm is embedded with normal +x. Every cell is an axis-aligned box,
    so volume, centroid and face moments are exact; cells owning an embedded face or a
    truncated volume carry is_cut = 1.
    """
    x, y, z = axis(4, 0.004, 1.2), axis(3, 0.003), axis(2, 0.0008)
    z_top = 0.0007
    nx, ny = 4, 3
    box = {}
    for i in range(nx):
        for j in range(ny):
            box[(i, j, 0)] = (z[0], z[1])
            if i < 3:
                box[(i, j, 1)] = (z[1], z_top)
    keys = sorted(box)
    index = {key: c for c, key in enumerate(keys)}
    cells, faces, is_cut = [], [], []
    for c, (i, j, k) in enumerate(keys):
        z0, z1 = box[(i, j, k)]
        cen = [(x[i] + x[i + 1]) / 2, (y[j] + y[j + 1]) / 2, (z0 + z1) / 2]
        vol = (x[i + 1] - x[i]) * (y[j + 1] - y[j]) * (z1 - z0)
        cells.append(dict(volume=vol, centroid=cen, gid=1000003 - 17 * c, layer=k, rank=0))
        is_cut.append(1 if (k == 1 or i == 3) else 0)
    def add(lo, hi, side, area, nrm, fc, emb):
        faces.append(dict(lo=lo, hi=hi, side=side, area=area, normal=nrm, centroid=fc, emb=emb))
    for c, (i, j, k) in enumerate(keys):
        z0, z1 = box[(i, j, k)]
        dx, dy, dz = x[i + 1] - x[i], y[j + 1] - y[j], z1 - z0
        cen = cells[c]["centroid"]
        zc = cen[2]
        # lateral x faces
        for sign in (-1, 1):
            ii = i + sign
            xf = x[i] if sign < 0 else x[i + 1]
            nb = (ii, j, k)
            if sign < 0 and nb in box:
                continue  # emitted once, from the lower-index owner
            if nb in box:
                add(c, index[nb], -1, dy * dz, [1.0, 0.0, 0.0], [xf, cen[1], zc], 0)
            elif 0 <= ii < nx:
                add(c, -1, -1, dy * dz, [float(sign), 0.0, 0.0], [xf, cen[1], zc], 1)
            else:
                add(c, -1, 0 if sign < 0 else 1, dy * dz, [float(sign), 0.0, 0.0], [xf, cen[1], zc], 0)
        for sign in (-1, 1):
            jj = j + sign
            yf = y[j] if sign < 0 else y[j + 1]
            nb = (i, jj, k)
            if sign < 0 and nb in box:
                continue
            if nb in box:
                add(c, index[nb], -1, dx * dz, [0.0, 1.0, 0.0], [cen[0], yf, zc], 0)
            else:
                add(c, -1, 2 if sign < 0 else 3, dx * dz, [0.0, float(sign), 0.0], [cen[0], yf, zc], 0)
        # bottom
        if k == 0:
            add(c, -1, 4, dx * dy, [0.0, 0.0, -1.0], [cen[0], cen[1], z0], 0)
        # top
        nb = (i, j, k + 1)
        if nb in box:
            add(c, index[nb], -1, dx * dy, [0.0, 0.0, 1.0], [cen[0], cen[1], z1], 0)
        else:
            add(c, -1, -1, dx * dy, [0.0, 0.0, 1.0], [cen[0], cen[1], z1], 1)
    return dict(cells=cells, faces=faces, z_top=z_top, is_cut=is_cut)


def mean_centroid(case):
    n = len(case["cells"])
    return [sum(c["centroid"][i] for c in case["cells"]) / n for i in range(3)]


def write_input(case, path):
    r = repr
    L = [f"{len(case['cells'])} {len(case['faces'])}"]
    for c in case["cells"]:
        L.append(" ".join([r(c["volume"])] + [r(v) for v in c["centroid"]] + [str(c["gid"]), str(c["layer"]), str(c["rank"])]
                          + [r(v) for v in c["C"]] + [r(v) for v in c["alpha"]] + [r(c["dT"])]))
    for f in case["faces"]:
        L.append(" ".join([str(f["lo"]), str(f["hi"]), str(f["side"]), r(f["area"])] + [r(v) for v in f["normal"]]
                          + [r(v) for v in f["centroid"]] + [str(f["emb"])]))
    L.append(r(case["z_top"]))
    L.append(f"{case['support']} {case['preconditioner']} {r(case['rtol'])} {case['max_iter']}")
    L.append(" ".join([str(len(case["fixed_side"]))] + [str(s) for s in case["fixed_side"]]))
    L.append(" ".join([str(len(case["fixed_layer"]))] + [str(s) for s in case["fixed_layer"]]))
    L.append(str(len(case["prescribed"])))
    for p in case["prescribed"]:
        L.append(" ".join([str(p["face"])] + [r(v) for v in p["U"]]))
    if case.get("is_cut") is not None:
        # Optional trailer (absent = empty is_cut): count followed by one 0/1 flag per entry.
        L.append(" ".join([str(len(case["is_cut"]))] + [str(v) for v in case["is_cut"]]))
    with open(path, "w") as fh:
        fh.write("\n".join(L) + "\n")


def timoshenko(E1, h1, a1, E2, h2, a2, dT):
    m = h1 / h2; n = E1 / E2; h = h1 + h2
    return 6 * (a2 - a1) * dT * (1 + m) ** 2 / (h * (3 * (1 + m) ** 2 + (1 + m * n) * (m * m + 1 / (m * n))))


def bimetal():
    g = grid(axis(32, 0.08), axis(2, 0.002), axis(8, 0.002))
    for c in g["cells"]:
        c["layer"] = 0 if c["centroid"][2] < 0.001 else 1
    mats = {0: (iso(25e9, 0.0), 1e-5), 1: (iso(110e9, 0.0), 17e-6)}
    g = problem(g, lambda k: mats[k][0], [0, 0, 0], 80.0, rtol=1e-10, max_iter=20000)
    for c in g["cells"]:
        c["alpha"] = [mats[c["layer"]][1]] * 3
    return g


def build():
    cases = {}
    SI = iso(130e9, 0.28)          # silicon-like
    MOLD = iso(25e9, 0.3)          # mold-like
    # P1: homogeneous isotropic, graded x spacing, uniform temperature rise, Rigid321.
    m = grid(axis(4, 0.004, 1.3), axis(3, 0.003), axis(2, 0.0006))
    m = problem(m, lambda k: SI, [2.6e-6] * 3, 100.0)
    cases["P1_free_iso_rigid"] = (m, linear_expected(m, mean_centroid(m)))
    # P2: two layers with different C (orthotropic below, isotropic above), same anisotropic alpha, cooling.
    m = grid(axis(3, 0.002), axis(3, 0.002, 1.2), axis(2, 0.0008))
    m = problem(m, lambda k: ortho() if k == 0 else MOLD, [7e-6, 11e-6, 19e-6], -55.0)
    cases["P2_free_bilayer_aniso_rigid"] = (m, linear_expected(m, mean_centroid(m)))
    # P3: Fixed, exact field prescribed only on bottom (side 4) faces; x0 = 0, offset b.
    m = grid(axis(3, 0.003), axis(2, 0.002), axis(3, 0.0009, 1.5))
    m = problem(m, lambda k: SI, [2.6e-6, 2.6e-6, 2.6e-6], 150.0, support="Fixed")
    b = (1e-7, -2e-7, 5e-8); a = 2.6e-6 * 150.0
    for k, f in enumerate(m["faces"]):
        if f["hi"] < 0 and f["side"] == 4:
            m["prescribed"].append(dict(face=k, U=[a * f["centroid"][i] + b[i] for i in range(3)]))
    cases["P3_fixed_bottom_prescribed"] = (m, linear_expected(m, (0.0, 0.0, 0.0), b, rigid=False))

    # P4: Timoshenko bimetal strip (= #207 test_fvm_bimetal strip(0), nu=0). Reference curvature is
    # closed-form; the FVM value is a discretisation result (recorded from a real run, see check.py).
    cases["P4_bimetal_timoshenko"] = (bimetal(), dict(
        ok=True, kind="timoshenko", L=0.08,
        kappa_ref=timoshenko(25e9, 0.001, 1e-5, 110e9, 0.001, 17e-6, 80.0),
        kappa_rel_tol=0.05, warpage_method=WARP, U_mag_method=UMAG,
        derivation="Timoshenko 1925 bimetal: kappa = 6(a2-a1)dT(1+m)^2 / (h(3(1+m)^2+(1+mn)(m^2+1/(mn)))), m=h1/h2, n=E1/E2; fit = #207 fit_curvature (central half, quadratic + y)"))

    # P5: cut stepped body with embedded top faces at z_top (main 8a182e1 top-sample rule).
    m = cut_step()
    m = problem(m, lambda k: SI, [2.6e-6] * 3, 100.0)
    exp = linear_expected(m, mean_centroid(m))
    exp["derivation"] += "; cut L-step: embedded +z faces at z_top sampled, embedded +z step floor below z_top not sampled"
    exp["n_top_embedded"] = sum(1 for f in m["faces"] if f["emb"] and is_top(f, m["z_top"]))
    cases["P5_cut_step_embedded_top"] = (m, exp)

    def base():
        mm = grid(axis(2, 0.002), axis(2, 0.002), axis(2, 0.0005))
        return problem(mm, lambda k: SI, [2.6e-6] * 3, 100.0)

    def neg(name, mutate, reason, prefix=False):
        mm = base(); mutate(mm)
        cases[name] = (mm, dict(ok=False, path=PATH, reason=reason, reason_match="prefix" if prefix else "exact"))

    def emb_meta(mm):
        # Same cut body as P5; one embedded top face also claims exterior side 5 (elastic.cpp:201-203).
        g = cut_step(); g = problem(g, lambda k: SI, [2.6e-6] * 3, 100.0)
        k = next(k for k, f in enumerate(g["faces"]) if is_top(f, g["z_top"]))
        g["faces"][k]["side"] = 5
        mm.clear(); mm.update(g)
    neg("E_embedded_face_metadata", emb_meta, "INPUT_INVALID: embedded face metadata")
    neg("E_mixed_support", lambda mm: mm["fixed_side"].append(4), "INPUT_INVALID: mixed Fixed and Rigid321 supports")
    neg("E_duplicate_gid", lambda mm: mm["cells"][1].update(gid=mm["cells"][0]["gid"]), "INPUT_INVALID: duplicate gid")
    def nonspd(mm):
        mm["cells"][0]["C"] = list(mm["cells"][0]["C"]); mm["cells"][0]["C"][0] = -1.0
    neg("E_C_not_spd", nonspd, "INPUT_INVALID: C must be finite, symmetric positive definite")
    neg("E_fixed_no_bc", lambda mm: mm.update(support="Fixed"), "INPUT_INVALID: Fixed requires a displacement boundary")
    def conflict(mm):
        mm["support"] = "Fixed"; mm["fixed_side"].append(4)
        k = next(k for k, f in enumerate(mm["faces"]) if f["side"] == 4)
        mm["prescribed"].append(dict(face=k, U=[1e-9, 0.0, 0.0]))
    neg("E_conflicting_prescribed", conflict, "INPUT_INVALID: conflicting prescribed displacement")
    neg("E_preconditioner", lambda mm: mm.update(preconditioner="ilu"), "INPUT_INVALID: preconditioner must be jacobi or gamg")
    neg("E_unmatched_layer", lambda mm: (mm.update(support="Fixed"), mm["fixed_layer"].append(7)), "INPUT_INVALID: unmatched Fixed layer target")
    # Solver failure (not INPUT_INVALID): budget of one Krylov iteration on a bigger body.
    def nonconv(mm):
        g = bimetal(); g["max_iter"] = 1
        mm.clear(); mm.update(g)
    neg("E_not_converged", nonconv, "Krylov residual=", prefix=True)
    return cases


def main():
    cases = build()
    index = {}
    for name, (case, exp) in cases.items():
        d = os.path.join(HERE, name); os.makedirs(d, exist_ok=True)
        write_input(case, os.path.join(d, "input.txt"))
        with open(os.path.join(d, "expected.json"), "w") as fh:
            json.dump(exp, fh, indent=1)
        index[name] = "positive" if exp["ok"] else "negative"
    with open(os.path.join(HERE, "cases.json"), "w") as fh:
        json.dump(dict(contract="fvm-elastic-api/1.0", baseline_main="8a182e1", pr207_head="5100515017a47a5cccfa2d94597374d927b067db", cases=index), fh, indent=1)
    print(f"wrote {len(cases)} cases")


if __name__ == "__main__":
    main()
