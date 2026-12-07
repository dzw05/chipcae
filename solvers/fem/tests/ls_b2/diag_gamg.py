#!/usr/bin/env python3
"""Inspect GAMG's exported matrices; only Python's standard library is needed."""

import argparse
from array import array
from collections import Counter
import json
import math
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import time
import unittest

from run_ls_b2 import KEYS, TIMINGS, MIB, StopRound, available_memory, process_rss, table


CASES = (("E1", "t01"), ("E2J", "d2j"), ("E2S", "d2s"),
         ("E3A", "d3a"), ("E3M", "d3m"), ("E4", "t05"))
BASE = ["--group", "A", "--nx", "12", "--ny", "4", "--ar", "3.3",
        "--e-ratio", "1", "--method", "gamg_tuned"]


def require(condition, message):
    if not condition:
        raise ValueError(message)


class Sparse:
    def __init__(self, m, n, counts, columns, values):
        self.m, self.n = m, n
        self.offset = [0]
        for count in counts:
            self.offset.append(self.offset[-1] + count)
        self.columns, self.values = columns, values

    def row(self, i):
        lo, hi = self.offset[i:i + 2]
        return zip(self.columns[lo:hi], self.values[lo:hi])

    def dense(self):
        return [[dict(self.row(i)).get(j, 0.) for j in range(self.n)] for i in range(self.m)]


def read_matrices(path):
    """PETSc binary AIJ: big-endian 32/64-bit indices and real float64 values."""
    with path.open("rb") as stream:
        prefix = stream.read(8)
        if len(prefix) >= 4 and struct.unpack(">i", prefix[:4])[0] == 1211216:
            kind, width = "i", 4
        elif len(prefix) == 8 and struct.unpack(">q", prefix)[0] == 1211216:
            kind, width = "q", 8
        else:
            raise ValueError(f"{path.name}: unsupported PETSc binary header")
        stream.seek(0)

        def read_values(code, count, size):
            raw = stream.read(count * size)
            require(len(raw) == count * size, f"{path.name}: truncated matrix")
            values = array(code)
            values.frombytes(raw)
            if sys.byteorder == "little":
                values.byteswap()
            return values

        result = []
        while header := stream.read(width * 4):
            require(len(header) == width * 4, "truncated PETSc matrix header")
            ident, m, n, nz = struct.unpack(">" + kind * 4, header)
            require(ident == 1211216 and m >= 0 and n >= 0 and nz >= 0, "invalid AIJ header")
            counts = read_values(kind, m, width)
            require(all(c >= 0 for c in counts) and sum(counts) == nz, "invalid CSR row counts")
            columns = read_values(kind, nz, width)
            require(all(0 <= c < n for c in columns), "invalid CSR column")
            values = read_values("d", nz, 8)
            require(all(math.isfinite(v) for v in values), "nonfinite matrix entry")
            result.append(Sparse(m, n, counts, columns, values))
        return result


def eigenpairs(matrix):
    """Cyclic Jacobi for a real symmetric matrix, scaled before iteration."""
    n = len(matrix)
    require(n > 0 and all(len(r) == n for r in matrix), "eigensystem must be square")
    scale = max(abs(v) for row in matrix for v in row) or 1.
    a = [[(matrix[i][j] + matrix[j][i]) / (2 * scale) for j in range(n)] for i in range(n)]
    vectors = [[float(i == j) for j in range(n)] for i in range(n)]
    for _ in range(100):
        off = max((abs(a[i][j]) for i in range(n) for j in range(i)), default=0.)
        if off <= 2e-16 * max(1., max(abs(a[i][i]) for i in range(n))):
            break
        for p in range(n):
            for q in range(p + 1, n):
                if abs(a[p][q]) <= 1e-18:
                    continue
                tau = (a[q][q] - a[p][p]) / (2 * a[p][q])
                t = math.copysign(1., tau) / (abs(tau) + math.hypot(1., tau))
                c = 1 / math.sqrt(1 + t * t)
                s = t * c
                apq = a[p][q]
                a[p][p] -= t * apq
                a[q][q] += t * apq
                a[p][q] = a[q][p] = 0.
                for k in range(n):
                    if k not in (p, q):
                        oldp, oldq = a[k][p], a[k][q]
                        a[k][p] = a[p][k] = c * oldp - s * oldq
                        a[k][q] = a[q][k] = s * oldp + c * oldq
                    oldp, oldq = vectors[k][p], vectors[k][q]
                    vectors[k][p] = c * oldp - s * oldq
                    vectors[k][q] = s * oldp + c * oldq
    else:
        raise ValueError("Jacobi eigensolver did not converge")
    return sorted((a[j][j] * scale, [vectors[i][j] for i in range(n)]) for j in range(n))


def rbm_rows(nodes, pinned):
    rows = {}
    for node in nodes:
        x, y, z = node["xyz"]
        block = ((1., 0., 0., 0., z, -y), (0., 1., 0., -z, 0., x),
                 (0., 0., 1., y, -x, 0.))
        rows.update({dof: [0.] * 6 if dof in pinned else list(row)
                     for dof, row in zip(node["dofs"], block)})
    return rows


def mode_rank(modes):
    gram = [[sum(row[i] * row[j] for row in modes) for j in range(6)] for i in range(6)]
    values = [v for v, _ in eigenpairs(gram)]
    # Gram arithmetic resolves eigenvalues only to O(u); disclose the 1e-14
    # eigenvalue cutoff. This rank listing never sets an acceptance gate.
    cutoff = max(values[-1], 1e-300) * 1e-14
    rank = sum(v > cutoff for v in values)
    zeros = [j for j in range(6) if all(row[j] == 0. for row in modes)]
    return rank, zeros, values


def local_rbm(nodes, pinned):
    return mode_rank(list(rbm_rows(nodes, pinned).values()))


def orthonormal_rbm(nodes, pinned):
    # attach_rbm's two-pass Gram-Schmidt on all DOFs before restricting to B_a.
    raw = rbm_rows(nodes, pinned)
    n = len(raw)
    require(set(raw) == set(range(n)), "geometry DOFs must cover the full displacement space")
    columns = []
    for j in range(6):
        v = [raw[i][j] for i in range(n)]
        for _ in range(2):
            for q in columns:
                dot = math.fsum(a * b for a, b in zip(v, q))
                v = [a - dot * b for a, b in zip(v, q)]
        length = math.sqrt(math.fsum(a * a for a in v))
        require(length > 0, "zero global rigid mode")
        columns.append([a / length for a in v])
    return [[q[i] for q in columns] for i in range(n)]


def coarse_weights(transfers, fine_mask):
    """Propagate squared interpolation weights to identify coarse provenance."""
    masks = {}
    mask = fine_mask
    for level, p in transfers:
        require(p.m == len(mask), "interpolation provenance dimension mismatch")
        coarse = [0.] * p.n
        total = [0.] * p.n
        for i in range(p.m):
            for j, value in p.row(i):
                total[j] += value * value
                coarse[j] += value * value * mask[i]
        mask = [a / b if b else 0. for a, b in zip(coarse, total)]
        masks[level - 1] = mask
    return masks


def analyze(directory, code, conditions, observed):
    data = json.loads((directory / "result.json").read_text())
    require(set(data) == KEYS and all(data[k] is None for k in TIMINGS)
            and data["level_stats"] is None, "diagnostic JSON keys/timing nullability mismatch")
    geometry = json.loads((directory / "geom.json").read_text())
    tentative = read_matrices(directory / "P0.bin")
    smoothed = read_matrices(directory / "P.bin")
    p0 = tentative[0]
    require(p0.n % 6 == 0, "P0 must have six columns per aggregate")
    nodes = geometry["nodes"]
    pinned = set(geometry["essential"])
    orthonormal = orthonormal_rbm(nodes, pinned)
    owner = {dof: i for i, node in enumerate(nodes) for dof in node["dofs"]}
    members = [set() for _ in range(p0.n // 6)]
    nonzero_columns = set()
    for i in range(p0.m):
        for j, value in p0.row(i):
            members[j // 6].add(owner[i])
            if value != 0.:
                nonzero_columns.add(j)
    zero_columns = sorted(set(range(p0.n)) - nonzero_columns)
    levels = {int(p.stem.removeprefix("A_level")): read_matrices(p)[0]
              for p in directory.glob("A_level*.bin")}
    fine_level = max(levels)
    require(len(tentative) == len(smoothed) == fine_level, "incomplete interpolation exports")
    require(all((p.m, p.n) == (q.m, q.n) for p, q in zip(tentative, smoothed)),
            "tentative/smoothed interpolation dimensions disagree")
    primary = read_matrices(directory / "A.bin")
    require(len(primary) == 1 and primary[0].m == levels[fine_level].m,
            "missing or invalid fine Pmat export")
    ac = levels[fine_level - 1]
    require(ac.m == p0.n, "first coarse matrix and P0 dimensions disagree")
    aggregates = []
    for block, ids in enumerate(members):
        require(ids, "empty GAMG aggregate")
        selected = [nodes[i] for i in sorted(ids)]
        rank, zero_modes, gram_eigenvalues = mode_rank([orthonormal[d] for node in selected for d in node["dofs"]])
        _, raw_zero_modes, _ = local_rbm(selected, pinned)
        dense = [[0.] * 6 for _ in range(6)]
        for i in range(6):
            for j, value in ac.row(6 * block + i):
                if j // 6 == block:
                    dense[i][j % 6] = value
        values = [v for v, _ in eigenpairs(dense)]
        zero_rows = [i for i, row in enumerate(dense) if all(v == 0. for v in row)]
        aggregates.append({"block": block, "asz": len(ids), "nodes": sorted(ids),
                           "pinned": any(d in pinned for node in selected for d in node["dofs"]),
                           "ba_rank": rank, "ba_zero_columns": zero_modes,
                           "raw_rigid_field_zero_columns": raw_zero_modes,
                           "ba_gram_eigenvalues": gram_eigenvalues,
                           "zero_rows": zero_rows, "lambda_min": values[0], "lambda_max": values[-1],
                           "numerically_singular_without_zero_rows": not zero_rows and values[0] <= 1e-14 * values[-1]})
    histogram = dict(sorted(Counter(a["asz"] for a in aggregates).items()))
    summaries = []
    for asz in histogram:
        selected = [a for a in aggregates if a["asz"] == asz]
        summaries.append({"asz": asz, "count": len(selected),
                          "ba_has_zero_column": sum(bool(a["ba_zero_columns"]) for a in selected),
                          "ba_rank_below_6": sum(a["ba_rank"] < 6 for a in selected),
                          "pinned": sum(a["pinned"] for a in selected)})
    ordered_transfers = [(fine_level - i, p) for i, p in enumerate(smoothed)]
    single_dofs = {d for a in aggregates if a["asz"] == 1 for i in a["nodes"] for d in nodes[i]["dofs"]}
    pinned_aggregate_dofs = {d for a in aggregates if a["pinned"] for i in a["nodes"] for d in nodes[i]["dofs"]}
    masks = [coarse_weights(ordered_transfers, [float(i in ds) for i in range(p0.m)])
             for ds in (single_dofs, pinned_aggregate_dofs)]
    spectra = {}
    for level in (1, 0):
        if level not in levels or level >= fine_level:
            continue
        pairs = eigenpairs(levels[level].dense())
        maximum = pairs[-1][0]
        spectra[level] = [{"eigenvalue": value,
                           "singleton_weight": sum(v * v * w for v, w in zip(vector, masks[0][level])),
                           "pinned_aggregate_weight": sum(v * v * w for v, w in zip(vector, masks[1][level]))}
                          for value, vector in pairs if value <= 1e-14 * maximum]
        # Keep every eigenvalue, including positive directions.
        spectra[level] = {"eigenvalues": [v for v, _ in pairs], "small_directions": spectra[level]}
    logs = sorted(directory.glob("info.log*"))
    info = "\n".join(p.read_text(errors="replace") for p in logs)
    pivots = [line for line in info.splitlines() if "Zero pivot" in line]
    pivot_rows = dict(Counter(re.findall(r"(?:row|in row)\s+(\d+)", "\n".join(pivots))))
    shifts = [int(v) for v in re.findall(r"number of shift_inblocks applied (\d+)", info)]
    singleton_blocks = {a["block"] for a in aggregates if a["asz"] == 1}
    zero_blocks = {a["block"] for a in aggregates if a["zero_rows"]}
    interpretations = [bool(singleton_blocks), len(zero_columns) == 3 * len(singleton_blocks),
                       bool(pivots) and "level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT" in (data["error"] or "")
                       and any("inverse_A_6" in line for line in pivots), zero_blocks == singleton_blocks]
    return {"returncode": code, "result": data, "conditions": conditions,
            "observed_rss_mib": observed, "aggregate_histogram": histogram,
            "zero_columns": zero_columns, "aggregates": aggregates, "ba_summary": summaries,
            "coarse_spectra": spectra, "zero_pivot_lines": pivots,
            "zero_pivot_row_distribution": pivot_rows,
            "shift_inblocks_counts": shifts, "layer_rows": [levels[l].m for l in sorted(levels, reverse=True)],
            "e1_interpretations": interpretations,
            "provenance_definition": "squared interpolation weights, normalized per coarse column; singleton and pinned classes may overlap",
            "rank_resolution": "two-pass global rigid-mode orthonormalization, then B_a^T B_a symmetric Jacobi; eigenvalue cutoff 1e-14*lambda_max (singular-value resolution 1e-7); raw rigid-field zero columns retained separately"}


def check_pair(original, measurement):
    singletons = {a["block"] for a in original["aggregates"] if a["asz"] == 1}
    require(len(original["zero_columns"]) == 3 * len(singletons), "P0 zero-column identity failed")
    zero_columns = set(original["zero_columns"])
    require(all(sum(6 * b + j in zero_columns for j in range(6)) == 3 for b in singletons),
            "singleton zero-column identity failed (including pinned aggregates)")
    require({a["block"] for a in original["aggregates"] if a["zero_rows"]} == singletons,
            "zero-row blocks do not correspond to singleton aggregates")
    if singletons:
        require(original["returncode"] == 6 and original["result"]["converged"] is False
                and "FACTOR_NUMERIC_ZEROPIVOT" in (original["result"]["error"] or ""),
                "singleton t01 must report FACTOR_NUMERIC_ZEROPIVOT and exit 6")
    else:
        print("No singleton aggregate: t01 exit is observational only", flush=True)
    require(original["layer_rows"] == measurement["layer_rows"], "MUST-4: layer dimensions changed")
    require(original["result"]["operator_complexity"] == measurement["result"]["operator_complexity"],
            "MUST-4: operator complexity changed")


def wait_conditions(history):
    deadline = time.monotonic() + 1800
    while True:
        available, load = available_memory(), list(os.getloadavg())
        history.append({"time": time.time(), "available_bytes": available, "load_average": load})
        if available >= 2048 * MIB and load[0] <= 6:
            return
        if time.monotonic() >= deadline:
            raise StopRound("diagnostic load/memory wait exceeded 30 minutes; report M3-LS", 2)
        print(f"Waiting: load={load[0]:.2f}, available={available / MIB:.0f} MiB", flush=True)
        time.sleep(60)


def launch(command, directory):
    start, peak = time.monotonic(), 0
    with (directory / "stdout").open("w") as stdout, (directory / "stderr").open("w") as stderr:
        child = subprocess.Popen(command, env=dict(os.environ, OMP_NUM_THREADS="1"), stdout=stdout, stderr=stderr)
        try:
            while child.poll() is None:
                peak = max(peak, process_rss(child.pid))
                if peak > 1024 * MIB or time.monotonic() - start > 600:
                    raise StopRound("diagnostic 1024-MiB/600-second limit exceeded; report M3-LS")
                time.sleep(.05)
            return child.returncode, peak / MIB
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()


def markdown(results, failures):
    lines = ["# GAMG 零主元诊断", "", "实测；t01l1/t05l1：测量变体（l1-Jacobi，不修复单结点聚合零列）；实测，根因待确认。",
             "PETSc 3.26.1 GAMG 单结点聚合零列缺陷未修复。", "", *failures]
    table(lines, ["case", "exit", "layer rows fine→coarse", "OC", "reason", "iterations", "peak MiB", "histogram", "zero columns", "E1 interpretations", "error"],
          [[name, r["returncode"], r["layer_rows"], r["result"]["operator_complexity"], r["result"]["ksp_reason"],
            r["result"]["iterations"], r["result"]["peak_rss_mib"], r["aggregate_histogram"], len(r["zero_columns"]),
            r["e1_interpretations"], r["result"]["error"]] for name, r in results.items()])
    for name, r in results.items():
        lines += ["", f"## {name}", "", r["provenance_definition"], r["rank_resolution"]]
        table(lines, ["asz", "aggregates", "B_a zero column", "B_a rank<6", "pinned"],
              [[s[k] for k in ("asz", "count", "ba_has_zero_column", "ba_rank_below_6", "pinned")] for s in r["ba_summary"]])
        lines += ["", "Local B_a zero-column/rank cases and all pinned aggregates (larger rank-deficient aggregates remain separate from singleton zero-row blocks):"]
        table(lines, ["block", "asz", "pinned", "B_a rank", "B_a zero columns", "raw rigid-field zero columns"],
              [[a[k] for k in ("block", "asz", "pinned", "ba_rank", "ba_zero_columns", "raw_rigid_field_zero_columns")]
               for a in r["aggregates"] if a["pinned"] or a["ba_rank"] < 6 or a["ba_zero_columns"]])
        for title, select in (("Zero-row blocks", lambda a: a["zero_rows"]),
                              ("Numerically singular without zero rows", lambda a: a["numerically_singular_without_zero_rows"])):
            lines += ["", title]
            table(lines, ["block", "asz", "pinned", "zero rows", "lambda min", "lambda max"],
                  [[a[k] for k in ("block", "asz", "pinned", "zero_rows", "lambda_min", "lambda_max")]
                   for a in r["aggregates"] if select(a)])
        for level, spectrum in r["coarse_spectra"].items():
            lines += ["", f"Level {level} eigenvalues: `{json.dumps(spectrum['eigenvalues'])}`"]
            table(lines, ["small eigenvalue", "singleton weight", "pinned-aggregate weight"],
                  [[d[k] for k in ("eigenvalue", "singleton_weight", "pinned_aggregate_weight")] for d in spectrum["small_directions"]])
        lines += ["", f"shift_inblocks counts: {r['shift_inblocks_counts']}; Zero pivot row distribution: {r['zero_pivot_row_distribution']}; Zero pivot lines ({len(r['zero_pivot_lines'])}):", "```text", *r["zero_pivot_lines"], "```",
                  "", f"Conditions: `{json.dumps(r['conditions'])}`"]
    return "\n".join(lines) + "\n"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--check", action="store_true", help="run t01/t01l1 and assert the prescribed identities")
    args = parser.parse_args(argv)
    args.out.mkdir(parents=True, exist_ok=True)
    results, failures, code = {}, [], 0
    cases = (("E1", "t01"), ("L1", "t01l1")) if args.check else (*CASES, ("L1", "t01l1"), ("L5", "t05l1"))
    try:
        for name, variant in cases:
            directory = args.out / name
            directory.mkdir(exist_ok=True)
            # Remove only this script's prior generated outputs.
            for pattern in ("*.bin", "*.bin.info", "info.log*", "geom.json", "result.json"):
                for path in directory.glob(pattern):
                    path.unlink()
            conditions = []
            wait_conditions(conditions)
            command = [str(args.executable.resolve()), *BASE, "--variant", variant,
                       "--diag-gamg", str(directory.resolve()), "--json", str((directory / "result.json").resolve())]
            print(f"{name}: {' '.join(command)}", flush=True)
            rc, observed = launch(command, directory)
            require(rc in (0, 5, 6), f"{name}: driver exit {rc}; missing/invalid diagnostic")
            r = analyze(directory, rc, conditions, observed)
            require(r["result"]["peak_rss_mib"] <= 1024, "diagnostic peak RSS exceeds 1024 MiB")
            results[name] = r
            (directory / "diag.json").write_text(json.dumps(r, indent=2, allow_nan=False) + "\n")
        check_pair(results["E1"], results["L1"])
        if not args.check:
            check_pair(results["E4"], results["L5"])
            require(all(results["E1"]["e1_interpretations"]), "E1 interpretation failed; root cause remains hypothetical; report M3-LS")
            require(results["E2J"]["result"]["ksp_reason"] != -11, "E2J setup failed")
            require("ZEROPIVOT" in (results["E2S"]["result"]["error"] or ""), "E2S zero-pivot prediction failed")
            require(not any(a["numerically_singular_without_zero_rows"] for r in results.values() for a in r["aggregates"]),
                    "numerically singular block without zero rows; report architect")
        for variant in ("d2j", "d2s", "d3a", "d3m"):
            output = args.out / f"invalid-{variant}.json"
            output.unlink(missing_ok=True)
            child = subprocess.run([str(args.executable.resolve()), *BASE, "--variant", variant, "--json", str(output.resolve())],
                                   env=dict(os.environ, OMP_NUM_THREADS="1"), capture_output=True, text=True, timeout=30)
            require(child.returncode == 2 and not output.exists(), f"{variant}: diagnostic-only enforcement failed")
    except StopRound as error:
        failures.append(str(error))
        code = error.code
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        failures.append(str(error))
        code = 1
    finally:
        (args.out / "diag.json").write_text(json.dumps({"runs": results, "errors": failures}, indent=2, allow_nan=False) + "\n")
        (args.out / "table.md").write_text(markdown(results, failures))
    return code


class AnalysisTests(unittest.TestCase):
    def test_zero_column_identity_includes_pinned_singletons_and_exact_hierarchy(self):
        original = {"aggregates": [{"block": 0, "asz": 1, "pinned": True, "zero_rows": [3, 4, 5]},
                                    {"block": 1, "asz": 2, "pinned": False, "zero_rows": []}],
                    "zero_columns": [3, 4, 5], "returncode": 6, "layer_rows": [9, 12],
                    "result": {"converged": False, "error": "FACTOR_NUMERIC_ZEROPIVOT",
                               "operator_complexity": 1.5}}
        measurement = {"layer_rows": [9, 12], "result": {"operator_complexity": 1.5}}
        check_pair(original, measurement)
        malformed = json.loads(json.dumps(original))
        malformed["zero_columns"] = [4, 5]
        with self.assertRaisesRegex(ValueError, "zero-column"):
            check_pair(malformed, measurement)
        malformed = json.loads(json.dumps(original))
        malformed["aggregates"][1]["zero_rows"] = [0]
        with self.assertRaisesRegex(ValueError, "zero-row"):
            check_pair(malformed, measurement)
        with self.assertRaisesRegex(ValueError, "dimensions"):
            check_pair(original, dict(measurement, layer_rows=[9, 6]))
        with self.assertRaisesRegex(ValueError, "complexity"):
            check_pair(original, {"layer_rows": [9, 12],
                                  "result": {"operator_complexity": math.nextafter(1.5, 2.)}})

    def test_binary_reader_handles_concatenated_32_and_64_bit_csr(self):
        for kind in ("i", "q"):
            with self.subTest(kind=kind), tempfile.TemporaryDirectory() as tmp:
                path = Path(tmp) / "matrix.bin"
                encoded = (struct.pack(">" + kind * 4, 1211216, 2, 3, 3)
                           + struct.pack(">" + kind * 2, 2, 1)
                           + struct.pack(">" + kind * 3, 0, 2, 1)
                           + struct.pack(">ddd", 1.5, 0., -2.))
                path.write_bytes(encoded * 2)
                matrices = read_matrices(path)
                self.assertEqual(len(matrices), 2)
                self.assertEqual(matrices[0].dense(), [[1.5, 0., 0.], [0., -2., 0.]])
                self.assertEqual(list(matrices[1].row(0)), [(0, 1.5), (2, 0.)])
                path.write_bytes(encoded[:-1])
                with self.assertRaisesRegex(ValueError, "truncated"):
                    read_matrices(path)

    def test_jacobi_known_spectrum_and_residuals(self):
        matrix = [[2., 1., 0.], [1., 2., 0.], [0., 0., 0.]]
        pairs = eigenpairs(matrix)
        for (value, vector), expected in zip(pairs, (0., 1., 3.)):
            self.assertAlmostEqual(value, expected, places=13)
            self.assertLess(max(abs(sum(row[j] * vector[j] for j in range(3)) - value * vector[i])
                                for i, row in enumerate(matrix)), 1e-13)
        tridiagonal = [[2. if i == j else -1. if abs(i - j) == 1 else 0.
                        for j in range(6)] for i in range(6)]
        for k, (value, vector) in enumerate(eigenpairs(tridiagonal), start=1):
            self.assertAlmostEqual(value, 2 - 2 * math.cos(k * math.pi / 7), places=13)
            self.assertLess(max(abs(sum(row[j] * vector[j] for j in range(6)) - value * vector[i])
                                for i, row in enumerate(tridiagonal)), 1e-13)

    def test_singleton_and_collinear_rigid_ranks_include_pinned_rows(self):
        nodes = [{"xyz": [0., 0., 0.], "dofs": [0, 1, 2]}, {"xyz": [0., 0., 1.], "dofs": [3, 4, 5]}]
        self.assertEqual(local_rbm(nodes[:1], set())[0], 3)
        self.assertEqual(local_rbm(nodes, set())[0], 5)
        self.assertEqual(local_rbm(nodes[:1], {0, 1, 2})[0], 0)


if __name__ == "__main__":
    if sys.argv[1:] == ["--test-analysis"]:
        unittest.main(argv=[sys.argv[0]])
    else:
        sys.exit(main())
