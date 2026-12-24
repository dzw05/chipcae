"""Synthetic TPFA replay. The checker never uses the native stencil or RHS."""
import hashlib
import itertools
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
LOCK = "e292039461aa6486f32a36b78d9c9d2b8e5b7f3b1ee93cf75c7b50638eabde5c"
VECTOR = struct.Struct("<756d")


def digest(data):
    return hashlib.sha256(data).hexdigest()


def inputs(directory):
    data = (directory / "scan.json").read_bytes()
    if (digest(data) != LOCK or
            (directory / "SHA256SUMS").read_text() != f"{LOCK}  scan.json\n"):
        raise ValueError("missing or changed lock")
    doc = json.loads(data)
    if len(doc["cases"]) != 128 or len({c["id"] for c in doc["cases"]}) != 128:
        raise ValueError("incomplete matrix")
    return doc


def axes(doc, case):
    xy = doc["layouts"][case["layout"]]
    return xy["x_m"], xy["y_m"], doc["z_m"][str(case["aspect"])]


def equation(doc, case, power):
    xyz = axes(doc, case)
    widths = [[b-a for a, b in zip(v, v[1:])] for v in xyz]
    source = doc["sources"][0]
    lo, hi = ([v[-1]*f for v, f in zip(xyz, source[key])]
              for key in ("lo_fraction", "hi_fraction"))
    density = power / math.prod(b-a for a, b in zip(lo, hi))
    material = [case["materials"][key] for key in doc["layers"]]
    rhs, faces = [], []
    for cell in itertools.product(*(range(n) for n in doc["shape"])):
        q = len(rhs)
        k = cell[2]
        overlap = [max(0., min(v[i+1], b) - max(v[i], a))
                   for v, i, a, b in zip(xyz, cell, lo, hi)]
        rhs.append(density * math.prod(overlap))
        for d, stride in enumerate((84, 12, 1)):
            i = cell[d]
            w = widths[d]
            area = math.prod(widths[t][cell[t]] for t in range(3) if t != d)
            half = .5*w[i]/material[k][d]
            if d == 2 and i == 0:
                faces.append((q, -1, area/half))
            if i+1 < len(w):
                other = .5*w[i+1]/material[k+(d == 2)][d]
                faces.append((q, q+stride, area/(half+other)))
            elif d == 2:
                faces.append((q, -1, area/(half+1/doc["boundary"]["top_W_m2K"])))
    return rhs, faces


def residual(rhs, faces, x):
    r = rhs.copy()
    for i, j, g in faces:
        f = g * (x[i] - (x[j] if j >= 0 else 0))
        r[i] -= f
        if j >= 0:
            r[j] += f
    return r


def norm(v):
    return math.sqrt(math.fsum(x*x for x in v))


def run(exe, doc, case, path, trace=False, power=.03, limit=120):
    path.mkdir()
    values = [x for v in axes(doc, case) for x in v]
    values.extend([case["kx_kz"], case["jump"], power, limit])
    raw = " ".join(map(str, values)) + "\n"
    (path / "input.txt").write_text(raw)
    proc = subprocess.run([exe, "diagnostic" if trace else "scan"], cwd=path, input=raw,
                          capture_output=True, text=True)
    (path / "native.log").write_text(proc.stdout + proc.stderr)
    if proc.returncode not in (0, 1):
        raise RuntimeError((case["id"], proc.returncode, proc.stderr))
    rows, steps = [], []
    for line in proc.stdout.splitlines():
        key, i, v = line.split()
        if key == "step":
            steps.append([int(i), int(v)])
        elif key == "result":
            count, native = int(i), float(v)
        else:
            if key == "rr":
                rows.append(dict(iteration=int(i)))
            rows[int(i)][key] = float(v)
    if steps != doc["steps_xy"][str(case["kx_kz"])] or len(rows) != count+1:
        raise ValueError("schedule or trace mismatch")
    rhs, faces = equation(doc, case, power)
    scale = norm(rhs) or 1
    data = (path / "fields.bin").read_bytes()
    if len(data) != VECTOR.size*(1+2*len(rows)*trace):
        raise ValueError("missing field")
    x = VECTOR.unpack(data[-VECTOR.size:])
    actual = norm(residual(rhs, faces, x))/scale
    for n, row in enumerate(rows):
        row["recursive"] = math.sqrt(row["rr"])/scale
        if n < count and not (row["rho"] > 0 and row["pAp"] > 0):
            raise ValueError("nonpositive PCG product")
        row["restart"] = "check" in row and n < count
        if trace:
            field = VECTOR.unpack_from(data, 2*n*VECTOR.size)
            rec = VECTOR.unpack_from(data, (2*n+1)*VECTOR.size)
            true = residual(rhs, faces, field)
            row["true"] = norm(true)/scale
            row["gap"] = norm(a-b for a, b in zip(true, rec))/scale
            if n:
                for key in ("true", "recursive"):
                    row[key+"_ratio"] = row[key]/rows[n-1][key]
    (path / "history.json").write_text(json.dumps(rows, allow_nan=False, indent=2))
    # Ruling: handoff/rulings/zline-residual-floor-1221-2144.md (2026-12-21).
    relative_gate = (1.2e-9 if case["id"] in
                     ("uniform-a1-j1-t1", "segmented-a1-j1-t1") else doc["original_relative"])
    ok = (proc.returncode == 0 and count <= case["budget"] and
          0 <= actual <= relative_gate and 0 <= native <= relative_gate)
    return dict(id=case["id"], exit=proc.returncode, iterations=count, native=native,
                independent=actual, recursive=rows[-1]["recursive"], budget=case["budget"],
                peak=max(map(abs, x)), field_sha256=digest(data), passed=ok)


def boundaries(exe, doc, root):
    zero = run(exe, doc, doc["cases"][0], root/"zero", power=0.)
    if not zero["passed"] or zero["iterations"] or zero["peak"] or zero["independent"]:
        raise ValueError("zero load")
    probes = [zero]
    for case in doc["cases"]:
        if case["id"].endswith("-a1000-j10000-t1"):
            limited = run(exe, doc, case, root/("limit-"+case["layout"]), limit=1)
            if (limited["exit"] != 1 or limited["iterations"] != 1 or
                    not limited["peak"] > 0 or not limited["independent"] > doc["original_relative"]):
                raise ValueError("iteration cap")
            probes.append(limited)
    (root / "controls.json").write_text(json.dumps(probes, allow_nan=False))
    valid = (root / "zero/input.txt").read_text().split()
    for value in ("nan", "inf", "-1"):
        args = valid.copy()
        args[-2] = value
        rejected = subprocess.run([exe, "scan"], input=" ".join(args), cwd=root, text=True)
        if rejected.returncode != 2:
            raise ValueError("invalid input accepted")
    bad = root / "drift"
    bad.mkdir()
    (bad/"scan.json").write_bytes((root/"scan.json").read_bytes())
    for drift in (False, True):
        if drift:
            (bad/"SHA256SUMS").write_bytes((ROOT/"fixtures/SHA256SUMS").read_bytes())
            (bad/"scan.json").write_text(json.dumps(dict(doc, max_iterations=121)))
        try:
            inputs(bad)
        except (FileNotFoundError, ValueError):
            continue
        raise ValueError("lock failure went undetected")


def main(exe, sha, mode):
    root = Path(tempfile.mkdtemp(prefix="zline-", dir=".")).resolve()
    print(root, flush=True)
    if digest((ROOT.parent / "src/multigrid.cpp").read_bytes()) != sha:
        raise ValueError("source drift")
    doc = inputs(ROOT / "fixtures")
    (root / "scan.json").write_bytes((ROOT / "fixtures/scan.json").read_bytes())
    trace = mode == "diagnostic"
    cases = doc["cases"]
    if trace:
        cases = [c for c in cases if c["id"].endswith("-a1000-j10000-t1")]
    else:
        boundaries(exe, doc, root)
    results = []
    for case in cases:
        result = run(exe, doc, case, root/case["id"], trace)
        results.append(result)
        if not result["passed"]:
            print(result)
            first = root / "first_failure.json"
            if not first.exists():
                first.write_text(json.dumps(result, allow_nan=False))
    (root / "report.json").write_text(json.dumps(dict(config=LOCK, multigrid=sha, results=results),
                                                 allow_nan=False, indent=2))
    return int(len(results) != (2 if trace else 128) or not all(r["passed"] for r in results))


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
