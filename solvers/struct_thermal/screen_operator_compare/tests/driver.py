"""Exercise the real CLI as part of the one registered aggregate."""

import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "fixtures"))
from generate import compact, projected_case, zero_power_case


def require(test, message):
    if not test:
        raise AssertionError(message)


def check_zero_power(exe, root, powered):
    input_file = root / "zero.json"
    output = root / "zero-results"
    input_file.write_text(compact(zero_power_case()), encoding="utf-8")
    subprocess.run([exe, "--input", input_file, "--output", output, "--cells", "5000",
                    "--scenario", "cold"], check=True)
    for name in ("x_m.f8", "y_m.f8", "z_m.f8", "k_W_mK.f8"):
        require((output / name).read_bytes() == (powered / name).read_bytes(),
                f"zero power changed {name}")
    report = json.loads((output / "report.json").read_bytes())
    require([r["mode"] for r in report["matched"]] == ["sparse", "stencil", "matrix_free"],
            "missing zero-power CLI modes")
    for row in report["matched"]:
        solution, = row["solutions"]
        require(solution["zero_rhs"] and solution["residual"] == "ZERO_RHS"
                and solution["native_relative"] is None, f"wrong zero RHS in {row['mode']}")
    print("CLI zero power preserves geometry and produces zero RHS in all modes")


def check_driver(exe, root):
    input_file = root / "case.json"
    output = root / "results"
    case = projected_case()
    payload = compact(case).encode()
    input_file.write_bytes(payload)
    command = [exe, "--input", input_file, "--output", output, "--cells", "5000",
               "--scenario", "multi_rhs"]
    subprocess.run(command, check=True)
    manifest = output / "report.json"
    original = manifest.read_bytes()
    report = json.loads(original)
    require(report["input_sha256"] == hashlib.sha256(payload).hexdigest(), "stale case bytes")
    require(report["status"] == "UNVERIFIED" and report["eligible"] is False, "unsigned status")
    require(report["optimized"] == [] and not report["operator_diagnostic_only"], "PC or gate drift")
    require(report["operator_criterion"] == 1e-12, "missing operator criterion")
    require([r["mode"] for r in report["matched"]] == ["sparse", "stencil", "matrix_free"],
            "missing CLI modes")

    def field(name, size):
        raw = (output / name).read_bytes()
        require(len(raw) == 8 * size, f"truncated {name}")
        require(hashlib.sha256(raw).hexdigest() == report["sha256"][name], f"bad digest {name}")
        return struct.unpack(f"<{size}d", raw)

    k = field("k_W_mK.f8", 15000)
    require(k[:3] == (32., 16., 8.) and k[27:30] == (45., 45., 45.), "material projection")
    for row in report["matched"]:
        name = row["mode"]
        timing = row["measurements"]
        require(timing["solves"] == 2 and timing["preparations"] == 1, "wrong scenario")
        require(timing["pc_builds"] == 2 and timing["sparse_builds"] == (2 if name == "sparse" else 0),
                "unreported internal setup")
        gz = field(f"{name}.gz_W_K.f8", 5000)
        top = field(f"{name}.top_W_K.f8", 500)
        require(all(x == 0 for x in gz[9::10]) and min(top) > 0, "Robin alias")
        load = field(f"{name}.0.source_W.f8", 5000)
        half = field(f"{name}.1.source_W.f8", 5000)
        require(max(load) > 0 and tuple(2*x for x in half) == load, "stale second RHS")
        for i in range(2):
            field(f"{name}.{i}.temperature_K.f8", 5000)
            field(f"{name}.{i}.flux_W.f8", 30000)
            require(row["solutions"][i]["overall"] == "UNVERIFIED", "unsigned solve")
    require(subprocess.run(command).returncode != 0, "overwrote existing run")
    require(manifest.read_bytes() == original, "changed prior evidence")
    check_zero_power(exe, root, output)
    failed_output = root / "ax-failure"
    failed_command = [sys.argv[3], "--input", input_file, "--output", failed_output,
                      "--cells", "5000", "--scenario", "cold"]
    require(subprocess.run(failed_command).returncode != 0, "CLI accepted Ax hard-gate FAIL")
    failed = json.loads((failed_output / "report.json").read_bytes())
    require(failed["status"] == "FAIL", "missing CLI FAIL report")
    delta = failed["matched"][1]["versus_sparse"]["ax"][0]
    require(delta["relative_l2"] > 1e-12 and delta["status"] == "FAIL",
            "fault did not exceed Ax threshold or lost FAIL evidence")
    require(all(s["overall"] == "UNVERIFIED" for r in failed["matched"]
                for s in r["solutions"]), "Ax fault changed independent residual gates")
    case["materials"][1]["tensor"]["values_W_mK"][2] = 7
    input_file.write_text(compact(case), encoding="utf-8")
    command[4] = root / "drift"
    require(subprocess.run(command).returncode != 0, "accepted stale synthetic digest")
    print("CLI synthetic input, fields, evidence and conflict checks passed")


if __name__ == "__main__":
    subprocess.run([sys.argv[1]], check=True)
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
        check_driver(sys.argv[2], Path(directory))
