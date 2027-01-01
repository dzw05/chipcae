"""Black-box acceptance for trace_gap_compare --fixtures DIR --output DIR."""

import csv
import json
import math
import shutil
import subprocess
import sys
import tempfile
import unittest
from itertools import product
from pathlib import Path

from test_fixtures import CONTACTS, FIXTURES, GAPS, REVISIONS, FixtureTests, area2, generate

METHODS = ("v1_diag3", "fraction", "network", "local_field")
LEVELS = ("initial", "mid", "fine")
METRICS = ("drop_K", "specimen_K_W", "total_K_W")
CASES = list(product(FIXTURES, REVISIONS))
RUNS = [(m, "coarse") for m in METHODS] + [("local_field", "wide")]
RUNS += [("reference", level) for level in LEVELS]
KEY = "fixture revision method resolution"
KEYS = [(f, r, m, level) for f, r in CASES for m, level in RUNS]
SOLVER_RTOL = 3e-10


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def near(actual, expected, label, *, absolute=1e-10, relative=1e-10):
    # Arithmetic/serialization tolerance only. The physical comparison has its own budget.
    require(math.isclose(actual, expected, abs_tol=absolute, rel_tol=relative),
            f"{label}: got {actual}, expected {expected}")


def table(path, key_fields, expected, numbers, fields=""):
    require(path.is_file(), f"missing {path.name}")
    rows = {}
    with path.open(encoding="utf-8", newline="") as stream:
        reader = csv.DictReader(stream)
        header = reader.fieldnames or []
        require(len(header) == len(set(header)), f"{path.name}: duplicate column")
        required = set(key_fields.split() + numbers.split() + fields.split())
        require(required <= set(header), f"{path.name}: missing {required - set(header)}")
        for row in reader:
            where = f"{path.name}:{reader.line_num}"
            require(None not in row, f"{where}: extra values")
            for name in required:
                require(row[name] and row[name].strip(), f"{where}: missing {name}")
            key = tuple(row[k] for k in key_fields.split())
            require(key not in rows, f"{where}: duplicate {key}")
            for name in numbers.split():
                row[name] = number(row, name, key)
            rows[key] = row
    missing = set(expected) - rows.keys()
    require(not missing, f"{path.name}: missing rows {sorted(missing)[:3]}")
    require(list(rows) == sorted(expected), f"{path.name}: unexpected or unsorted keys")
    return rows


def number(row, name, key):
    try:
        value = float(row.get(name))
    except (ValueError, TypeError) as error:
        raise AssertionError(f"{key}: missing or invalid {name}") from error
    require(math.isfinite(value), f"{key}: nonfinite {name}")
    return value


def check_metadata(row, case, key):
    for field in ("normal", "sides"):
        require(row[field] == case[field], f"{key}: changed {field}")
    for field in ("sections_dbu", "branch_y_dbu", "coarse_pitch_dbu", "extraction_pitch_dbu",
                  "reference_pitches_dbu", "extent_dbu", "sources"):
        require(json.loads(row[field]) == case[field], f"{key}: changed {field}")
    for field in ("tile_origin_x_dbu", "tile_width_dbu", "bottom_K", "ambient_K", "h_W_m2K",
                  "dbu_m", "k_base_W_mK", "k_cu_W_mK"):
        near(number(row, field, key), case[field], (key, field))
    cells = row["temperature_cells"]
    require(int(cells) == cells and cells > 0, f"{key}: temperature cell count")
    if key[2] != "reference":
        require(int(cells) == 7 * 3 * 3, f"{key}: changed coarse mesh")


def check_balance(row, key):
    q = row["bottom_W"]
    require(q > 0 and row["top_W"] < 0, f"{key}: expected positive hot-to-cold flow")
    # Signed outward face fluxes, no sources. Normalize by the cold boundary flow.
    near(row["global_W"], q + row["top_W"], (key, "global_W"), absolute=1e-13)
    near(row["normalized_global"], abs(row["global_W"]) / q, (key, "normalized_global"))
    require(abs(row["global_W"]) < 1e-9, f"{key}: global balance")
    require(0 <= row["max_cell_W"] < 1e-8, f"{key}: cell balance")
    require(0 <= row["face_mismatch_W"] < 1e-8, f"{key}: face mismatch")
    require(0 <= row["true_relative_residual"] <= SOLVER_RTOL, f"{key}: true residual")


def check_measurement(key, row, case, fine):
    name, _, method, _ = key
    check_metadata(row, case, key)
    check_balance(row, key)
    near(row["drop_K"], row["section_high_K"] - row["section_low_K"], (key, "drop_K"))
    require(abs(fine["drop_K"]) > 0, f"{key}: undefined retention")
    near(row["retention"], row["drop_K"] / fine["drop_K"], (key, "retention"))
    require(row["abs_transverse_W"] >= abs(row["transverse_W"]), f"{key}: transverse flow")
    require(row["specimen_K_W"] > 0, f"{key}: specimen resistance")
    near(row["specimen_K_W"], (row["surface_K"] - case["bottom_K"]) / row["bottom_W"],
         (key, "specimen_K_W"))
    near(row["total_K_W"], (case["ambient_K"] - case["bottom_K"]) / row["bottom_W"],
         (key, "total_K_W"))
    # Exact integer shoelace on the disjoint fixture rings, independent of mapping.
    volume = sum(abs(area2(p)) * layer["thickness_dbu"] for layer in case["layers"]
                 for p in layer["polygons_dbu"]) / 2
    near(number(row, "analytic_copper_dbu3", key), volume, (key, "analytic volume"))
    if method == "reference":
        if name in CONTACTS:
            number(row, "staircase_error_dbu3", key)
        else:
            near(number(row, "copper_dbu3", key), volume, (key, "fitted reference volume"))
        return

    near(number(row, "copper_dbu3", key), volume, (key, "transferred volume"))
    if name == "narrow":
        require(row.get("gap_status") in ("gap_resolved", "gap_missed"),
                f"{key}: missing narrow-gap diagnostic")
    if method == "v1_diag3" and name in CONTACTS:
        # Reduce only cells straddling the interface. Other cells can conduct along z.
        fraction = number(row, "max_interface_vertical_fraction", key)
        bits = int(row["interface_through_or"])
        if case["revision"] == "before":
            near(fraction, 0, (key, "shared edge"), absolute=1e-12)
            require(not bits & 4, f"{key}: false vertical contact")
        else:
            require(0 < fraction <= 1 and bits & 4, f"{key}: missed positive overlap")


def check_intact(case, references, methods):
    length, width, thickness = (d * case["dbu_m"] for d in case["extent_dbu"])
    area = width * thickness
    copper = area * (1 if case["revision"] == "before" else 2) / 3
    exact = length / (case["k_cu_W_mK"] * copper + case["k_base_W_mK"] * (area - copper))
    # Fixed before measurement. On the finest intact grid (6 DBU pitch), the
    # end half-cell conductance scales as 2*nx. Allow L2 to L1 accumulation
    # along nx cells with at least 1/3 copper, plus the finite Robin film.
    nx = case["extent_dbu"][0] // case["reference_pitches_dbu"][-1][0]
    epsilon = exact * (2 * nx * math.sqrt(3 * nx) * SOLVER_RTOL
                       + case["k_cu_W_mK"] / (length * case["h_W_m2K"]))
    for value in references:
        near(value, exact, "intact reference", absolute=epsilon, relative=0)
    _, mid, fine = references
    for method, value in methods.items():
        near(value, fine, ("intact", case["revision"], method),
             absolute=abs(fine - mid) + epsilon, relative=0)


def order(delta):
    if math.isclose(delta, 0, abs_tol=1e-10):
        return "tie"
    return "higher" if delta > 0 else "lower"


def check_rank(row, before, after, method_before, method_after, key):
    delta = method_after - method_before
    ref_delta = after[-1] - before[-1]
    near(row["delta"], delta, (key, "delta"))
    near(row["reference_delta"], ref_delta, (key, "reference_delta"))
    ref, method = order(ref_delta), order(delta)
    uncertainty = abs(after[-1] - after[-2]) + abs(before[-1] - before[-2])
    if uncertainty > 0 and abs(ref_delta) <= uncertainty:
        ref = "unresolved"
    reversal = "unresolved"
    if ref in ("higher", "lower") and method != "tie":
        reversal = "yes" if ref != method else "no"
    for field, value in (("reference_order", ref), ("method_order", method),
                         ("reversal", reversal), ("conclusion", "UNVERIFIED")):
        require(row[field] == value, f"{key}: {field} must be {value}")


def check_geometry_and_flows(key, row, case):
    f, revision, method, level = key
    if f == "intact":
        # Hot-to-cold flow through the middle strip at the cold end.
        expected_share = 400 / (402 if revision == "before" else 801)
        near(row["branch_W"] / row["bottom_W"], expected_share, (key, "strip flow"),
             absolute=1e-7)
        require(row["path_status"] == "connected", f"{key}: false break")
    if f in GAPS:
        left, right = case["layers"][0]["polygons_dbu"]
        a, b = max(x for x, _ in left), min(x for x, _ in right)
        near(row["gap_width_dbu"], b - a, (key, "gap width"))
        if method in ("reference", "v1_diag3"):
            require(row["gap_status"] == "gap_resolved", f"{key}: lost gap")
        if f == "narrow" and method in ("fraction", "network", "local_field"):
            require(row["extraction_gap_status"] == "gap_missed",
                    f"{key}: no pure dielectric extraction cell in narrow slit")
    if method == "reference":
        dx, dy, dz = case["reference_pitches_dbu"][LEVELS.index(level)]
        x_faces = set(range(0, 841, dx))
        if f in GAPS:
            x_faces.update([a, b])
        require(row["temperature_cells"] == (len(x_faces)-1) * (360//dy) * (120//dz),
                f"{key}: reference must fit both gap faces")
        if f in CONTACTS:
            require(row["staircase_error_dbu3"] > 0, f"{key}: missing diagonal area error")
            near(row["overlap_dbu2"], 19488 if revision == "after" else 0, key)
        else:
            near(row["staircase_error_dbu3"], 0, key)
    if method == "v1_diag3":
        for field in ("signature", "layout_signature", "projection_signature",
                      "material_signature", "raw_sha256"):
            require(len(row[field]) == 64, f"{key}: missing mapping {field}")
    if method == "local_field":
        require(row["local_solves"] == 3 * 63, f"{key}: one solve per cell and axis")
        require(0 <= row["local_max_residual"] <= SOLVER_RTOL, f"{key}: local residual")


def check_reports(inputs, output):
    rows = table(output / "comparison.csv", KEY, KEYS,
                 "section_low_K section_high_K drop_K retention surface_K bottom_W top_W "
                 "specimen_K_W total_K_W branch_W transverse_W abs_transverse_W global_W "
                 "normalized_global max_cell_W face_mismatch_W true_relative_residual "
                 "temperature_cells staircase_error_dbu3 overlap_dbu2 gap_width_dbu "
                 "local_solves local_max_residual",
                 "path_status gap_status extraction_gap_status normal sides sections_dbu branch_y_dbu coarse_pitch_dbu extraction_pitch_dbu")
    performance = table(output / "performance.csv", KEY, KEYS, "wall_s peak_rss_kib peak_virtual_kib extraction_cells")
    convergence = table(output / "reference_convergence.csv", "fixture revision metric",
                        list(product(FIXTURES, REVISIONS, METRICS)), "mid_minus_initial fine_minus_mid")
    ranks = table(output / "rankings.csv", "fixture method metric",
                  list(product(FIXTURES, METHODS, METRICS)), "delta reference_delta",
                  "reference_order method_order reversal conclusion")

    def reference(f, r, field):
        return [rows[f, r, "reference", level][field] for level in LEVELS]

    for f, r in CASES:
        case = json.loads((inputs / f"{f}_{r}.json").read_bytes())
        for method, level in RUNS:
            key = f, r, method, level
            check_measurement(key, rows[key], case, rows[f, r, "reference", "fine"])
            check_geometry_and_flows(key, rows[key], case)
            if f == "shared_reversed":
                for field in METRICS:
                    near(rows[key][field], rows["shared", r, method, level][field], (key, field))
            perf = performance[key]
            require(perf["wall_s"] > 0 and perf["peak_rss_kib"] > 0, f"{key}: timing or RSS")
            # A peak from the launcher before exec can exceed the worker's entire
            # virtual address space. This check sets no machine-specific RSS limit.
            require(perf["peak_rss_kib"] <= perf["peak_virtual_kib"],
                    f"{key}: worker RSS exceeds virtual peak {perf}")
            count = perf["extraction_cells"]
            require(count.is_integer() and count >= 0, f"{key}: extraction count")
            if method in ("fraction", "network", "local_field"):
                require(int(count) == 35 * 15 * 6, f"{key}: extraction grid")
        n0, n1, n2 = reference(f, r, "temperature_cells")
        require(0 < n0 < n1 < n2, f"{f}/{r}: missing reference refinement")
        for metric in METRICS:
            initial, mid, fine = reference(f, r, metric)
            diff = convergence[f, r, metric]
            near(diff["mid_minus_initial"], mid - initial, (f, r, metric, "first refinement"))
            near(diff["fine_minus_mid"], fine - mid, (f, r, metric, "second refinement"))
        if f == "intact":
            check_intact(case, reference(f, r, "specimen_K_W"),
                         {(m, level): rows[f, r, m, level]["specimen_K_W"]
                          for m, level in RUNS if m != "reference"})

    for (f, method, metric), rank in ranks.items():
        check_rank(rank, reference(f, "before", metric), reference(f, "after", metric),
                   rows[f, "before", method, "coarse"][metric],
                   rows[f, "after", method, "coarse"][metric], (f, method, metric))

    wide = table(output / "window_rankings.csv", "fixture method metric",
                 list(product(FIXTURES, ["local_field"], METRICS)), "delta reference_delta",
                 "reference_order method_order reversal conclusion")
    for (f, method, metric), rank in wide.items():
        check_rank(rank, reference(f, "before", metric), reference(f, "after", metric),
                   rows[f, "before", method, "wide"][metric],
                   rows[f, "after", method, "wide"][metric], (f, method, metric, "wide"))

    for dataset in (rows, performance, convergence, ranks, wide):
        for key, row in dataset.items():
            require(row.get("evidence") == "实测", f"{key}: missing measurement label")

    manifest = json.loads((output / "manifest.json").read_bytes())
    expected_sha = sys.argv[3]
    require(len(expected_sha) == 40 and all(c in "0123456789abcdefABCDEF" for c in expected_sha),
            "unknown build source commit")
    for name in ("mapping", "solver"):
        require(manifest[name]["sha"] == expected_sha and manifest[name]["dirty"] is False, name)
    for name in ("compiler", "dependencies", "method_parameters"):
        require(manifest.get(name), f"missing {name} in run manifest")
    result = (output / "result.md").read_text(encoding="utf-8")
    require("实测" in result and "UNVERIFIED" in result, "missing evidence labels")


class Acceptance(unittest.TestCase):
    def test_scalar_revision_order_and_unresolved_reference(self):
        result = subprocess.run([REVISION_TEST], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_intact_and_gap_measurements(self):
        # A fresh directory prevents stale tables from satisfying any check.
        with tempfile.TemporaryDirectory(dir=Path.cwd()) as root:
            inputs, output = Path(root) / "inputs", Path(root) / "reports"
            generate(inputs)
            output.mkdir()
            self.assertTrue(DRIVER.is_file(),
                            f"{DRIVER.name} is missing. Expected intact resistance and "
                            "per-gap retention, ranking and balance from the comparison run.")
            result = subprocess.run([DRIVER, "--fixtures", inputs, "--output", output])
            self.assertEqual(result.returncode, 0, "comparison run failed")
            check_reports(inputs, output)
            # Publish only the tables just checked, outside the disposable run directory.
            shutil.copytree(output, Path.cwd() / "evidence", dirs_exist_ok=True)


class ReportValidation(unittest.TestCase):
    def test_incomplete_duplicate_and_nonfinite_rows(self):
        header = "fixture,retention,global_W,reversal\n"
        good = "face,0.75,-2e-12,no\n"
        with tempfile.TemporaryDirectory(dir=".") as root:
            path = Path(root) / "sample.csv"

            def read(data):
                path.write_text(data, encoding="utf-8")
                table(path, "fixture", [("face",)], "retention global_W", "reversal")

            read(header + good)
            for data, error in ((header, "missing rows"), (header + good * 2, "duplicate"),
                                ("fixture,global_W,reversal\nface,0,no\n", "missing.*retention"),
                                (header + "face,,0,no\n", "missing retention"),
                                (header + "face,1,,no\n", "missing global_W"),
                                (header + "face,1,0,\n", "missing reversal"),
                                (header + "face,nan,0,no\n", "nonfinite retention"),
                                (header + "face,1,inf,no\n", "nonfinite global_W")):
                with self.subTest(data=data), self.assertRaisesRegex(AssertionError, error):
                    read(data)

    def test_balance_limits(self):
        good = dict(bottom_W=1, top_W=-1, global_W=0, normalized_global=0, max_cell_W=0,
                    face_mismatch_W=0, true_relative_residual=SOLVER_RTOL)
        check_balance(good, "control")
        for change in (dict(global_W=-1e-9, top_W=-1-1e-9, normalized_global=1e-9),
                       dict(max_cell_W=1e-8), dict(true_relative_residual=3.1e-10),
                       dict(top_W=-0.99)):
            with self.subTest(change=change), self.assertRaises(AssertionError):
                check_balance(good | change, "control")

    def test_false_break_and_wrong_retention(self):
        with tempfile.TemporaryDirectory(dir=".") as root:
            generate(Path(root))
            case = json.loads((Path(root) / "intact_before.json").read_bytes())
        key = ("intact", "before", "fraction", "coarse")
        # 840 um / (400 * 120 * 120 + 1 * 240 * 120) um^2.
        resistance = 840e6 / 5788800
        check_intact(case, [resistance] * 3, {"fraction": resistance})
        with self.assertRaisesRegex(AssertionError, "fraction"):
            check_intact(case, [resistance] * 3, {"fraction": 2 * resistance})
        row = {k: json.dumps(v) if isinstance(v, list) else v for k, v in case.items()}
        row.update(temperature_cells=63, bottom_W=1, top_W=-1, global_W=0, normalized_global=0,
                   max_cell_W=0, face_mismatch_W=0, true_relative_residual=0, section_high_K=300.5,
                   section_low_K=300.25, drop_K=0.25, retention=2)
        with self.assertRaisesRegex(AssertionError, "retention"):
            check_measurement(key, row, case, {"drop_K": 0.5})
        for field in ("coarse_pitch_dbu", "sections_dbu", "h_W_m2K", "sources",
                      "extent_dbu", "reference_pitches_dbu", "k_cu_W_mK"):
            with self.subTest(field=field), self.assertRaisesRegex(AssertionError, field):
                check_metadata(row | {field: "0"}, case, key)

    def test_overclaimed_ranking(self):
        row = dict(delta=-1, reference_delta=0.125, method_order="lower",
                   reference_order="unresolved", reversal="unresolved", conclusion="UNVERIFIED")
        args = ([1, 1, 1], [2, 1.375, 1.125], 5, 4, "control")
        check_rank(row, *args)
        for field, value in (("conclusion", "VERIFIED"), ("reversal", "yes"),
                             ("reference_order", "higher")):
            with self.subTest(field=field), self.assertRaisesRegex(AssertionError, field):
                check_rank(row | {field: value}, *args)


if __name__ == "__main__":
    REVISION_TEST, DRIVER = map(Path, sys.argv[1:3])
    unittest.main(argv=sys.argv[:1], verbosity=2)
