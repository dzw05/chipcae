"""Catch missing product I/O statistics, rank-summed bytes, and duplicate warnings."""

import hashlib
import json
import os
from pathlib import Path
import shlex
import stat
import subprocess
import sys
import tempfile
import time


CHECKER_SHA256 = "ddfc51ab349dd304cd716dba5b620dc44aa384accce2a86c9620423008e538a8"
FAILURE_PREFIX = "chipcae-solve: warning: io_stats.json export failed: "
RUN_TIMEOUT = 60
R, ALPHA, E, NU = 300.0, 0.01, 2.0, 0.2
POLYGON = [[0, 0], [1, 0], [1, .5], [.5, .5], [.5, 1], [0, 1]]


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def table(columns):
    return {"temperatures": [R],
            "columns": {key: [value] for key, value in columns.items()},
            "interpolation": "constant", "extrapolation": "clamp"}


def write_inputs(directory, family, ranks):
    directory.mkdir()
    stack = {"id": "synthetic-chain", "unit": "m", "symmetry": "none",
             "package_type": "FCBGA",
             "outline": {"box": [0, 0, 1, 1], "polygon": POLYGON},
             "layers": [{"name": "solid", "kind": "Explicit", "material": "synthetic",
                         "thickness": 1, "n_elem_min": 2, "grading": 1}]}
    material = {"schema": "chipcae.material_library/1", "materials": [{
        "id": "synthetic", "schema_version": "1", "unit_system": "SI",
        "model": "thermo_elastic", "density": 1, "conductivity": 1,
        "elastic": {"symmetry": "isotropic", "table": table({"E": E, "nu": NU})},
        "thermal_expansion": {"symmetry": "isotropic", "cte_type": "tangent",
                              "stress_free_temperature": R,
                              "table": table({"alpha": ALPHA})},
        "provenance": {"source_type": "illustrative", "confidence": "illustrative"}}]}
    thermal, solid = {"fem_vem": ("fvm.conduction", "fem_vem.solid"),
                      "fvm": ("fvm.conduction", "fvm.solid"),
                      "fem": ("fem.conduction", "fem.solid")}[family]
    loads = [{"type": "fixed_temperature", "target": "face:zmin", "T": R},
             {"type": "fixed_temperature", "target": "face:zmax", "T": R + 2}]
    case = {"schema": "chipcae.case/1.0", "stack": {"ref": "stack.json"},
            "materials": {"ref": "materials.json"},
            "mesh": {"type": "aligned_cartesian_cut", "nx": 4, "ny": 4, "levels": 1,
                     "min_elems_per_layer": 2, "max_ratio": 10},
            "physics": [{"id": "thermal", "solver": thermal, "mode": "steady"},
                        {"id": "mech", "solver": solid, "temp_from": "thermal",
                         "T_ref": R}],
            "loads": loads, "constraints": {"rigid": "3-2-1"},
            "output": {"format": "vtkhdf"}}
    if family != "fem":
        case["solver"] = {"linear": {"preconditioner": "gamg"}}
    if family == "fem_vem":
        case["x-vem-order"] = 2
    profile = {"schema": "chipcae.run_profile/1.0", "ranks": ranks,
               "backend": "cpu", "gpus": 0}
    for name, data in (("stack", stack), ("materials", material),
                       ("case", case), ("profile", profile)):
        (directory / f"{name}.json").write_text(json.dumps(data), encoding="utf-8")


def check_manifest_strings(value):
    if isinstance(value, dict):
        for key, item in value.items():
            check_manifest_strings(key)
            check_manifest_strings(item)
    elif isinstance(value, list):
        for item in value:
            check_manifest_strings(item)
    elif isinstance(value, str):
        for token in ("io_stats", "write_step_seconds", "peak_rss_bytes"):
            require(token not in value, f"manifest contains {token!r}: {value!r}")


def check_artifacts(output):
    files, directories = set(), set()

    def walk_error(error):
        raise error

    for directory, _, _ in os.walk(output, followlinks=False, onerror=walk_error):
        with os.scandir(directory) as entries:
            for entry in entries:
                relative = Path(entry.path).relative_to(output).as_posix()
                require(not entry.is_symlink(), f"unexpected symlink: {relative}")
                if entry.is_file(follow_symlinks=False):
                    files.add(relative)
                elif entry.is_dir(follow_symlinks=False):
                    directories.add(relative)
                else:
                    raise AssertionError(f"unexpected special entry: {relative}")
    expected = {"events.bin", "manifest.json", "stackup.json", "io_stats.json",
                "out/step-0.vtkhdf"}
    require(files == expected,
            f"artifact files: actual={sorted(files)}, expected={sorted(expected)}")
    require(directories == {"out"},
            f"artifact directories: actual={sorted(directories)}, expected=['out']")


def run_one(executable, mpiexec, checker, root, family, ranks, inject_failure=False):
    name = f"{family}/np{ranks}/{'export-failure' if inject_failure else 'normal'}"
    stem = name.replace("/", "-")
    inputs, output = root / f"{stem}-input", root / f"{stem}-run"
    command, stdout, stderr = [], "", ""
    record = {"family": family, "np": ranks, "rc": None, "wall_s": None,
              "bytes_written": None, "sum_files": None}
    started = time.monotonic()
    try:
        write_inputs(inputs, family, ranks)
        if inject_failure:
            sentinel = output / "io_stats.json.tmp" / "x"
            sentinel.parent.mkdir(parents=True)
            sentinel.write_bytes(b"synthetic user content\x00\xff\n")
            original = sentinel.read_bytes()
        command = ([str(mpiexec), "-n", "2"] if ranks == 2 else []) + [
            str(executable), "--case", str(inputs / "case.json"),
            "--profile", str(inputs / "profile.json"), "--out", str(output)]
        result = subprocess.run(command, capture_output=True, text=True, timeout=RUN_TIMEOUT)
        record["rc"] = result.returncode
        record["wall_s"] = time.monotonic() - started
        stdout, stderr = result.stdout, result.stderr
        require(result.returncode == 0,
                f"CLI exit code: actual={result.returncode}, expected=0")
        manifest_path = output / "manifest.json"
        require(manifest_path.is_file(), "missing manifest.json")
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        steps = manifest.get("steps")
        require(isinstance(steps, list) and steps,
                f"manifest steps must be a nonempty list: {manifest}")
        sum_files = manifest_path.stat().st_size + sum(
            (manifest_path.parent / step["file"]).stat().st_size for step in steps)
        record["sum_files"] = sum_files
        stats_path = output / "io_stats.json"
        if inject_failure:
            require(not stats_path.exists() and not stats_path.is_symlink(),
                    "io_stats.json must not be published on export failure")
            require((output / "out/step-0.vtkhdf").is_file(),
                    "export failure lost out/step-0.vtkhdf")
            require(stat.S_ISREG(sentinel.lstat().st_mode),
                    "export failure sentinel must remain a regular file")
            require(sentinel.read_bytes() == original, "export failure changed sentinel bytes")
            count = (stdout + stderr).count(FAILURE_PREFIX)
            require(count == 1, f"export failure warning count: actual={count}, expected=1")
        else:
            require(stats_path.is_file(), "missing required io_stats.json after successful solve")
            check_command = [sys.executable, str(checker), str(stats_path)]
            checked = subprocess.run(check_command, capture_output=True, text=True,
                                     timeout=RUN_TIMEOUT)
            require(checked.returncode == 0 and checked.stdout.split()[-1:] == ["OK"],
                    f"frozen checker failed: {shlex.join(check_command)}\n"
                    f"rc={checked.returncode}\nstdout:\n{checked.stdout}\n"
                    f"stderr:\n{checked.stderr}")
            stats = json.loads(stats_path.read_text(encoding="utf-8"))
            record["bytes_written"] = stats["bytes_written"]
            require(stats["ranks"] == ranks,
                    f"ranks: actual={stats['ranks']}, expected={ranks}")
            require(stats["write_step_count"] == len(steps),
                    f"write_step_count: actual={stats['write_step_count']}, expected={len(steps)}")
            require(stats["bytes_written"] == sum_files,
                    f"bytes_written: actual={stats['bytes_written']}, expected sum_files={sum_files}")
            if ranks == 2:
                require(stats["bytes_written"] != 2 * sum_files,
                        f"bytes_written incorrectly summed ranks: {stats['bytes_written']}")
            require(stats["peak_rss_bytes"] > 0,
                    f"peak_rss_bytes must be positive: {stats['peak_rss_bytes']}")
            require(stats["write_step_seconds"] > 0,
                    f"write_step_seconds must be positive: {stats['write_step_seconds']}")
            check_manifest_strings(manifest)
            check_artifacts(output)
    except subprocess.TimeoutExpired as exc:
        raise AssertionError(
            f"{name}: timeout={RUN_TIMEOUT}s; suspected asymmetric collective hang "
            f"(疑似集体调用不对称挂死)\ncommand: {shlex.join(command)}\n"
            f"timed-out command: {exc.cmd}\nstdout:\n{exc.stdout}\nstderr:\n{exc.stderr}\n"
            f"solve stdout:\n{stdout}\nsolve stderr:\n{stderr}") from exc
    except Exception as exc:
        raise AssertionError(f"{name}: {exc}\ncommand: {shlex.join(command)}\n"
                             f"stdout:\n{stdout}\nstderr:\n{stderr}") from exc
    finally:
        if record["wall_s"] is None:
            record["wall_s"] = time.monotonic() - started
        print(json.dumps(record), flush=True)


def main():
    require(len(sys.argv) == 4, "expected arguments: <product-cli> <mpiexec> <frozen-checker>")
    executable, mpiexec, checker = (Path(arg).resolve() for arg in sys.argv[1:])
    actual = hashlib.sha256(checker.read_bytes()).hexdigest()
    require(actual == CHECKER_SHA256,
            f"frozen checker SHA256: actual={actual}, expected={CHECKER_SHA256}")
    for path in (executable, mpiexec):
        require(path.is_file() and os.access(path, os.X_OK), f"not an executable file: {path}")
    failures = []
    with tempfile.TemporaryDirectory(prefix="chipcae-product-io-stats-") as temporary:
        matrix = [(family, ranks, False)
                  for family in ("fem_vem", "fvm", "fem") for ranks in (1, 2)]
        matrix += [("fem_vem", ranks, True) for ranks in (1, 2)]
        for family, ranks, inject_failure in matrix:
            try:
                run_one(executable, mpiexec, checker, Path(temporary),
                        family, ranks, inject_failure)
            except AssertionError as exc:
                failures.append(str(exc))
                print(f"FAIL: {exc}", file=sys.stderr, flush=True)
    require(not failures, f"{len(failures)} of 8 product I/O statistics invocations failed")


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        sys.exit(1)
