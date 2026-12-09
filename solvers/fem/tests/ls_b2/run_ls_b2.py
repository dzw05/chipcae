#!/usr/bin/env python3
"""Acceptance and measurement runner for the synthetic LS-B2 Q2 benchmark."""

import argparse
from dataclasses import dataclass, replace
import json
import math
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys
import tempfile
import time
import unittest


MIB = 1024 * 1024
CONFIGS = (("lu", None), ("gamg", None), ("gamg_tuned", "t01"),
           ("gamg_tuned", "t05"), ("gamg_tuned", "t01l1"), ("gamg_tuned", "t05l1"),
           ("boomeramg", "s05"), ("boomeramg", "s08"),
           ("pmg_colagg", "pbj"), ("pmg_colagg", "sj"))
TIMINGS = "setup_seconds solve_seconds wu_seconds wu_per_digit setup_wu".split()
FLOORS = "floor_measured_min floor_last20_min floor_last20_max x_iterate_max_norm_inf floor_theory floor_kappa_bound kappa_inf_est".split()
COARSE = "coarse_n coarse_nnz coarse_columns coarse_factor_nnz coarse_factor_bytes coarse_factor_seconds".split()
COUNTERS = "outer_matmult_calls outer_matmult_seconds fine_matmult_calls fine_matmult_seconds".split()
LEVEL_KEYS = set("level n_rows nnz smooth_calls smooth_matmult_calls smooth_seconds residual_calls residual_seconds restrict_calls restrict_seconds interp_calls interp_seconds interp_restrict_calls interp_restrict_seconds coarse_solve_calls coarse_solve_seconds".split())
MEMORY_KEYS = set("mfem_sparse petsc_fine pc_levels pc_interp pc_coarse_factor krylov rss_checkpoints".split())
CHECKPOINTS = set("mesh_fes mfem_assembled petsc_copied mfem_released pc_setup solve".split())
KEYS = set("group method variant format floor_diagnostic nx ny kz ar e_ratio n_dof nnz iterations restarts converged ksp_reason true_rel_residual omega_inf a_norm_inf x_norm_inf b_norm_inf digits peak_rss_mib operator_complexity energy_err_exact energy_err_hs_estimate colagg_rank_deficient_aggregates level_stats_source level_stats memory r1_max_rel_err r2_max_rel_diff r2_pv_rel_diff correct gate_role gate_a1 gate_b gate_c error".split()) | set(TIMINGS + FLOORS + COARSE + COUNTERS) | set("pv_rel_err_exact kappa_u lu_ref_r1_max_rel_err lu_ref_pv_rel_err lu_ref_last_correction_rel record_only_reason true_rel_residual_dot2 ir_steps ir_log".split())


@dataclass(frozen=True)
class Run:
    suite: str
    group: str = "A"
    nx: int = 48
    ny: int = 16
    ar: float = 3.3
    ratio: float = 1
    kz: int = 2
    method: str = "gamg"
    variant: str | None = None
    fmt: str = "aij"
    diagnostic: bool = False
    repeat: int = 0

    def args(self, output):
        args = ["--group", self.group, "--nx", str(self.nx), "--ny", str(self.ny)]
        if self.group == "A":
            args += ["--ar", str(self.ar), "--e-ratio", str(self.ratio)]
        else:
            args += ["--kz", str(self.kz)]
        args += ["--method", self.method, "--format", self.fmt]
        if self.variant is not None:
            args += ["--variant", self.variant]
        if self.diagnostic:
            args += ["--floor-diagnostic"]
        return args + ["--json", str(output)]

    def dofs(self):
        nz = 4 if self.group == "A" else 15 * self.kz
        return 3 * (2 * self.nx + 1) * (2 * self.ny + 1) * (2 * nz + 1)


def repeated(run):
    return [replace(run, repeat=i) for i in range(3)] + [replace(run, diagnostic=True)]


def schedule(mode, previous):
    if mode == "small":
        configs = (("lu", None), ("gamg", None), ("gamg_tuned", "t01l1"),
                   ("boomeramg", "s08"), ("pmg_colagg", "pbj"), ("pmg_colagg", "sj"))
        runs = [Run("small", nx=12, ny=4, method=m, variant=v) for m, v in configs]
        return runs + [replace(runs[4], diagnostic=True),
                       Run("small", group="B", nx=4, ny=3, ar=167, ratio=47,
                           kz=1, method="pmg_colagg", variant="pbj"),
                       Run("small", group="B", nx=4, ny=3, ar=167, ratio=47,
                           kz=1, method="pmg_colagg", variant="colgmg_highar"),
                       Run("small", group="B", nx=4, ny=3, ar=167, ratio=47,
                           kz=1, method="lu"),
                       Run("small", group="B", nx=4, ny=3, ar=167, ratio=47,
                           kz=1, method="pmg_colagg", variant="colgmg_highar_ir")]
    if mode == "a":
        runs = [r for ar, ratio in ((3.3, 1), (33, 1), (167, 1), (33, 47000))
                for m, v in CONFIGS
                for r in repeated(Run("a", ar=ar, ratio=ratio, method=m, variant=v))]
        return runs + [Run("a", ar=33, method="pmg_colagg", variant="pbj", fmt="baij")]
    if mode == "c":
        return [Run("c", nx=nx, ny=ny, ar=33, method="pmg_colagg", variant="pbj")
                for nx, ny in ((12, 4), (24, 8), (48, 16))]
    chosen = [("gamg", None), ("pmg_colagg", "pbj")]
    aggregates = aggregate(previous)
    for row in aggregates:
        run = Run(**row["run"])
        config = (run.method, run.variant)
        if (run.suite == "a" and run.ar == 167 and run.ratio == 1 and run.fmt == "aij"
                and row.get("valid", False)
                and all(gates(row, aggregates)[k] is True for k in ("a1", "a2", "a3", "b", "c"))
                and config not in chosen and run.method != "lu"):
            chosen.append(config)
    runs = []
    for nx, ny, kz in ((16, 12, 1), (16, 12, 2), (32, 24, 1), (24, 18, 2)):
        for m, v in chosen:
            runs += repeated(Run("b", group="B", nx=nx, ny=ny, kz=kz,
                                 ar=167, ratio=47, method=m, variant=v))
        runs.append(Run("b", group="B", nx=nx, ny=ny, kz=kz, ar=167, ratio=47,
                        method="pmg_colagg", variant="pbj", fmt="baij"))
    references = []
    for nx, ny in ((8, 6), (16, 12)):
        for method, variant in (("lu", None), ("pmg_colagg", "colgmg_highar"),
                                ("pmg_colagg", "colgmg_highar_ir")):
            references.append(Run("b_reference", group="B", nx=nx, ny=ny, kz=1, ar=167,
                            ratio=47, method=method, variant=variant))
    return references + runs


def reject_diagnostic_variants(runs):
    require(not any(r.variant in ("d2j", "d2s", "d3a", "d3m") for r in runs),
            "diagnostic variant in benchmark schedule")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def number(value, name, *, positive=False, integer=False):
    require(type(value) in (int, float) and math.isfinite(value), f"{name}: finite number required")
    require(value > 0 if positive else value >= 0, f"{name}: invalid sign")
    if integer:
        require(type(value) is int, f"{name}: integer required")
    return value


def bounded(data, key, limit):
    return number(data[key], key) <= limit


def nulls(data, keys):
    for key in keys:
        require(data[key] is None, f"{key}: must be null")


def validate(data, run):
    """Reject missing fields, nonfinite metrics and violations of the acceptance contract."""
    require(isinstance(data, dict), "JSON record must be an object")
    require(set(data) == KEYS,
            f"JSON keys: missing={KEYS - set(data)}, extra={set(data) - KEYS}")
    highar = run.method == "pmg_colagg" and run.variant in ("colgmg_highar", "colgmg_highar_ir")
    ir = run.variant == "colgmg_highar_ir"
    b_ref = run.group == "B" and (highar or run.method == "lu")
    reason = None
    if run.group == "B" and not run.diagnostic:
        reason = ("m3ls-u-20261205-063-lu-b" if run.method == "lu" else
                  "m3ls-u-20261205-063-colgmg-highar-b" if run.variant == "colgmg_highar" else
                  "zhiwei-20261205-pbj-b" if run.variant == "pbj" else None)
    role = None if run.diagnostic else "record_only" if reason else "gate"
    expected = {"gate_role": role, "record_only_reason": reason, "group": run.group, "method": run.method, "variant": run.variant,
                "format": run.fmt, "floor_diagnostic": run.diagnostic,
                "nx": run.nx, "ny": run.ny, "kz": run.kz, "ar": run.ar, "e_ratio": run.ratio,
                "n_dof": run.dofs()}
    for key, value in expected.items():
        require(data[key] == value, f"{key}: expected {value!r}, got {data[key]!r}")
    require(type(data["floor_diagnostic"]) is bool, "floor_diagnostic: boolean required")
    for key in ("converged", "gate_a1", "gate_b"):
        require(type(data[key]) is bool, f"{key}: boolean required")
    if run.group == "B" and not highar:
        require(data["correct"] is None, "B without R2/PV reference: correct must be null")
    else:
        require(type(data["correct"]) is bool, "correct: boolean required")
    require(type(data["ksp_reason"]) is int, "ksp_reason: integer required")
    for key in ("nx", "ny", "kz", "n_dof", "nnz", "iterations", "restarts"):
        number(data[key], key, integer=True)
    require(data["iterations"] <= 1000, "total iteration budget exceeded")
    require(data["error"] is None or isinstance(data["error"], str), "error: string or null")
    if data["converged"]:
        require(data["ksp_reason"] > 0, "converged without positive KSP reason")
        require(bounded(data, "true_rel_residual", 1e-12), "true residual exceeds 1e-12")
        number(data["r1_max_rel_err"], "r1_max_rel_err")
        if data["correct"] and run.group != "B":
            require(bounded(data, "r1_max_rel_err", 1e-6), "correct:true but R1 exceeds 1e-6")
        number(data["energy_err_exact"], "energy_err_exact")
        if data["true_rel_residual"] > 0:
            require(math.isclose(data["digits"], -math.log10(data["true_rel_residual"]), rel_tol=1e-9),
                    "digits disagrees with true residual")
    else:
        require(data["correct"] is not True, "nonconverged result cannot claim correctness")
        if run.group != "B":
            nulls(data, ["r1_max_rel_err", "r2_max_rel_diff", "r2_pv_rel_diff"])
        if data["true_rel_residual"] is None:
            require(data["energy_err_exact"] is None, "nonfinite solution: energy error must be null")
    if (run.group == "B" and not highar) or run.method == "lu":
        nulls(data, ["r2_max_rel_diff", "r2_pv_rel_diff"])
    elif data["converged"] and data["correct"]:
        require(bounded(data, "r2_max_rel_diff", 1e-6), "R2 exceeds 1e-6")
        require(bounded(data, "r2_pv_rel_diff", 1e-6), "PV difference exceeds 1e-6")
    if data["converged"] or (run.group == "B" and data["true_rel_residual"] is not None):
        number(data["pv_rel_err_exact"], "pv_rel_err_exact")
        if run.group == "B":
            number(data["r1_max_rel_err"], "r1_max_rel_err")
    ref_keys = ["lu_ref_r1_max_rel_err", "lu_ref_pv_rel_err", "lu_ref_last_correction_rel"]
    kappa_keys = ["kappa_inf_est", "kappa_u"]
    if b_ref:
        require(run.dofs() <= 80000, "B LU reference exceeds 80000 DOFs")
        for key in ref_keys + kappa_keys:
            number(data[key], key)
        require(bounded(data, "lu_ref_last_correction_rel", 1e-8), "LU reference invalid")
    else:
        nulls(data, ref_keys)
        if not (run.group == "A" and run.nx == 48 and run.ny == 16 and run.diagnostic):
            nulls(data, kappa_keys)
    if data["kappa_inf_est"] is not None:
        require(math.isclose(data["kappa_u"], math.ldexp(data["kappa_inf_est"], -53), rel_tol=1e-12),
                "kappa_u disagrees with kappa estimate")
    ir_keys = ["step", "ksp_iterations", "iterations", "true_rel_residual", "true_rel_residual_dot2",
               "r1_max_rel_err", "pv_rel_err_exact", "r2_max_rel_diff", "r2_pv_rel_diff", "omega_inf"]
    if ir:
        steps = number(data["ir_steps"], "ir_steps", integer=True)
        require(steps <= 3, "IR exceeds three steps")
        number(data["true_rel_residual_dot2"], "true_rel_residual_dot2")
        log = data["ir_log"]
        require(isinstance(log, list) and len(log) == steps + 1, "IR log length mismatch")
        total = 0
        for step, entry in enumerate(log):
            require(isinstance(entry, dict) and set(entry) == set(ir_keys), "wrong IR log keys")
            for key in ir_keys:
                number(entry[key], key, integer=key in ("step", "ksp_iterations", "iterations"))
            require(entry["step"] == step, "IR steps must be contiguous")
            total += entry["ksp_iterations"]
            require(entry["iterations"] == total <= 1000, "IR cumulative iterations mismatch")
        for key in ir_keys[2:]:
            require(data[key] == log[-1][key], f"IR final {key} disagrees with last log")
        require(steps == 3 or data["iterations"] == 1000 or not data["converged"],
                "IR stopped early without exhausting budget or failing KSP")
    else:
        nulls(data, ["ir_steps", "ir_log", "true_rel_residual_dot2"])
    if highar:
        for key in ("r2_max_rel_diff", "r2_pv_rel_diff"):
            number(data[key], key)
        require(data["correct"] == (data["converged"] and data["r2_max_rel_diff"] <= 1e-6
                                    and data["r2_pv_rel_diff"] <= 1e-6),
                "B correctness disagrees with R2/PV")
    for key in ("true_rel_residual", "omega_inf", "a_norm_inf", "x_norm_inf", "b_norm_inf",
                "digits", "energy_err_exact", "energy_err_hs_estimate"):
        if data[key] is not None:
            number(data[key], key)
    for key in ("a_norm_inf", "b_norm_inf", "peak_rss_mib"):
        number(data[key], key, positive=True)
    require(data["gate_a1"] == data["converged"], "gate_a1 disagrees with guarded convergence")
    require(data["gate_b"] == (data["peak_rss_mib"] <= 15360), "gate_b disagrees with RSS")
    if run.diagnostic:
        nulls(data, TIMINGS)
        failed_setup = (not data["converged"] and data["iterations"] == 0
                        and data["ksp_reason"] == -11 and bool(data["error"]))
        if failed_setup:
            # No iterate exists after PC setup fails. Keep the negative result;
            # fabricated positive floors would misrepresent the measurement.
            nulls(data, FLOORS)
        else:
            for key in FLOORS[:5]:
                number(data[key], key, positive=True)
            require(data["floor_measured_min"] <= data["floor_last20_min"] <= data["floor_last20_max"],
                    "diagnostic minimum/last20 range is inconsistent")
            if run.group == "A" and run.nx == 48 and run.ny == 16:
                for key in FLOORS[5:] + ["kappa_u"]:
                    number(data[key], key, positive=True)
            else:
                nulls(data, FLOORS[5:])
        require(data["gate_c"] is None, "diagnostic gate_c must be null")
    else:
        nulls(data, [key for key in FLOORS if not (highar and key == "floor_theory") and not (b_ref and key == "kappa_inf_est")])
        if highar:
            number(data["floor_theory"], "floor_theory")
        for key in TIMINGS[:3]:
            number(data[key], key, positive=True)
        number(data["setup_wu"], "setup_wu", positive=True)
        require(math.isclose(data["setup_wu"], data["setup_seconds"] / data["wu_seconds"], rel_tol=1e-9),
                "setup_wu disagrees with measured WU")
        if data["converged"] and run.method != "lu":
            number(data["digits"], "digits", positive=True)
            number(data["wu_per_digit"], "wu_per_digit", positive=True)
            expected_wu = data["solve_seconds"] / (data["wu_seconds"] * data["digits"])
            require(math.isclose(data["wu_per_digit"], expected_wu, rel_tol=1e-9),
                    "wu_per_digit disagrees with measured times")
            require(data["gate_c"] == (expected_wu <= 15), "gate_c disagrees with WU")
        else:
            require(data["gate_c"] is None, "LU/nonconverged gate_c must be null")
    if run.method != "pmg_colagg":
        nulls(data, COARSE + ["colagg_rank_deficient_aggregates"])
    else:
        for key in COARSE:
            number(data[key], key, integer=key not in ("coarse_factor_bytes", "coarse_factor_seconds"))
        if highar:
            nulls(data, ["colagg_rank_deficient_aggregates"])
        else:
            number(data["colagg_rank_deficient_aggregates"], "colagg_rank_deficient_aggregates", integer=True)
        require(data["coarse_factor_nnz"] >= data["coarse_nnz"], "factor nnz below coarse nnz")
        columns = (2 * run.nx + 1) * (2 * run.ny + 1) if highar else (run.nx + 1) * (run.ny + 1)
        require(data["coarse_columns"] == columns, "wrong column count")
        if highar:
            require(data["coarse_n"] == 5 * columns + 6, "wrong whole-column coarse size")
            require(data["restarts"] <= 3, "component restart budget exceeded")
    source = "ksp_totalits" if highar else {
        "pmg_colagg": "wrapped", "gamg": "pc_mg_log", "gamg_tuned": "pc_mg_log"}.get(run.method)
    require(data["level_stats_source"] == source, "wrong level_stats_source")
    levels = data["level_stats"]
    if source is None or run.diagnostic:
        require(levels is None, "level_stats must be null")
    else:
        require(isinstance(levels, list) and len(levels) >= 1, "missing MG levels")
        if run.method == "pmg_colagg":
            if highar:
                require(len(levels) == 2, "colgmg_highar must have exactly two levels")
            else:
                require(len(levels) == 3, "p-MG must have exactly three levels")
        for index, level in enumerate(levels):
            require(isinstance(level, dict) and set(level) == LEVEL_KEYS, "wrong level keys")
            require(level["level"] == index, "MG levels must be ordered coarse to fine")
            number(level["n_rows"], "n_rows", positive=True, integer=True)
            number(level["nnz"], "nnz", positive=True, integer=True)
            for key, value in level.items():
                if value is not None:
                    number(value, key, integer=key.endswith("calls") or key in ("level", "n_rows", "nnz"))
            if index == 0:
                nulls(level, ["restrict_calls", "restrict_seconds", "interp_calls", "interp_seconds",
                              "interp_restrict_calls", "interp_restrict_seconds"])
            else:
                nulls(level, ["coarse_solve_calls", "coarse_solve_seconds"])
            if source == "ksp_totalits":
                nulls(level, LEVEL_KEYS - {"level", "n_rows", "nnz",
                      "coarse_solve_calls" if index == 0 else "smooth_calls"})
            elif source == "pc_mg_log":
                nulls(level, ["restrict_calls", "restrict_seconds", "interp_calls", "interp_seconds",
                              "smooth_matmult_calls"])
            else:
                nulls(level, ["interp_restrict_calls", "interp_restrict_seconds"])
                for key in ("smooth_calls", "smooth_matmult_calls", "smooth_seconds",
                            "residual_calls", "residual_seconds"):
                    number(level[key], key, integer=key.endswith("calls"))
                required = ("coarse_solve_calls", "coarse_solve_seconds") if index == 0 else (
                    "restrict_calls", "restrict_seconds", "interp_calls", "interp_seconds")
                for key in required:
                    number(level[key], key, integer=key.endswith("calls"))
        if source == "wrapped" or highar:
            require(number(levels[-1]["smooth_calls"], "fine smooth_calls", integer=True) >= 2 * data["iterations"],
                    "fine smoothing calls below 2*iterations")
            require(number(levels[0]["coarse_solve_calls"], "coarse_solve_calls", integer=True) >= data["iterations"],
                    "coarse solves below iterations")
    if run.method == "lu" or highar:
        nulls(data, COUNTERS)
    elif not run.diagnostic:
        for key in COUNTERS:
            number(data[key], key, integer=key.endswith("calls"))
        require(data["fine_matmult_calls"] >= data["outer_matmult_calls"], "fine calls omit outer calls")
        if source == "wrapped":
            fine = levels[-1]
            require(data["fine_matmult_calls"] >= data["outer_matmult_calls"]
                    + number(fine["smooth_matmult_calls"], "smooth_matmult_calls", integer=True)
                    + number(fine["residual_calls"], "residual_calls", integer=True),
                    "fine total omits smoothing/residual operations")
    if run.method in ("gamg", "gamg_tuned", "pmg_colagg"):
        number(data["operator_complexity"], "operator_complexity", positive=True)
    memory = data["memory"]
    require(isinstance(memory, dict) and set(memory) == MEMORY_KEYS, "wrong memory keys")
    for key in MEMORY_KEYS - {"rss_checkpoints"}:
        item = memory[key]
        if item is None:
            require(key in ("pc_levels", "pc_interp", "pc_coarse_factor")
                    and run.method in ("boomeramg", "lu"), f"missing memory.{key}")
            continue
        require(isinstance(item, dict) and {"bytes", "bytes_per_dof"} <= set(item), f"memory.{key}: missing byte metrics")
        number(item["bytes"], key)
        number(item["bytes_per_dof"], key)
        require(math.isclose(item["bytes_per_dof"], item["bytes"] / data["n_dof"], rel_tol=1e-9, abs_tol=1e-12),
                f"memory.{key}: wrong bytes/DOF")
        if key == "petsc_fine":
            number(item.get("formula_bytes"), "petsc_fine.formula_bytes", positive=True)
    checkpoints = memory["rss_checkpoints"]
    require(isinstance(checkpoints, dict) and set(checkpoints) == CHECKPOINTS, "six memory checkpoints required")
    for key, value in checkpoints.items():
        number(value, key)
    return data


def available_memory():
    if sys.platform == "darwin":
        raw = subprocess.check_output(["vm_stat"], text=True)
        page_size = int(re.search(r"page size of (\d+) bytes", raw).group(1))
        pages = sum(int(re.search(rf"{name}:\s+(\d+)", raw).group(1))
                    for name in ("Pages free", "Pages inactive", "Pages speculative"))
        return pages * page_size
    with open("/proc/meminfo", encoding="ascii") as stream:
        for line in stream:
            if line.startswith("MemAvailable:"):
                return int(line.split()[1]) * 1024
    raise RuntimeError("MemAvailable unavailable")


def process_rss(pid):
    if sys.platform == "darwin":
        raw = subprocess.run(["ps", "-o", "rss=", "-p", str(pid)],
                             text=True, capture_output=True, check=False).stdout
        return int(raw.strip() or "0") * 1024
    try:
        with open(f"/proc/{pid}/status", encoding="ascii") as stream:
            return max((int(line.split()[1]) * 1024 for line in stream
                        if line.startswith(("VmRSS:", "VmHWM:"))), default=0)
    except FileNotFoundError:
        return 0


class StopRound(RuntimeError):
    def __init__(self, message, code=1):
        super().__init__(message)
        self.code = code


def wait_memory(required, history):
    deadline = time.monotonic() + 1800
    while True:
        available = available_memory()
        history.append({"time": time.time(), "available_bytes": available,
                        "required_bytes": required, "load_average": list(os.getloadavg())})
        if available >= required:
            return
        if time.monotonic() >= deadline:
            raise StopRound("MemAvailable wait exceeded 30 minutes; report M3-LS", 2)
        print(f"Waiting for memory: {available / MIB:.0f} / {required / MIB:.0f} MiB", flush=True)
        time.sleep(60)


def launch(command, directory, stem):
    """Fresh serial child; stdout/stderr stay on disk, outside measurement summaries."""
    env = dict(os.environ, OMP_NUM_THREADS="1")
    started = time.monotonic()
    peak = 0
    with (directory / f"{stem}.stdout").open("w") as stdout, (directory / f"{stem}.stderr").open("w") as stderr:
        child = subprocess.Popen(command, env=env, stdout=stdout, stderr=stderr)
        try:
            while child.poll() is None:
                peak = max(peak, process_rss(child.pid))
                elapsed = time.monotonic() - started
                if elapsed > 600 or peak > 4096 * MIB:
                    raise StopRound("600-second/4096-MiB run limit exceeded: "
                                    f"elapsed={elapsed:.2f} s, observed_peak_rss={peak / MIB:.2f} MiB; report M3-LS")
                time.sleep(0.05)
            return child.returncode, peak / MIB
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()


def classify(code, data, run):
    if code == 2 and run.fmt == "baij":
        if isinstance(data, dict) and data.get("error") == "BAIJ block size is not 3":
            raise StopRound("BAIJ block size contract error; report M3-LS")
        error = data.get("error") if isinstance(data, dict) else None
        if isinstance(error, str) and error.startswith("PETSC_ERR_SUP: "):
            return "实测：PETSc 不支持"
    if code in (2, 3, 4):
        raise StopRound(f"driver returned {code}; implementation/build error; report M3-LS")
    if code not in (0, 5, 6) or data is None:
        return "缺失"
    validate(data, run)
    require(code != 5 or data["correct"] is False or data["gate_role"] == "record_only", "exit 5 must report correct:false")
    require(code != 6 or data["converged"] is False or (
        data["gate_role"] == "record_only" and not data["correct"]),
        "exit 6 must report converged:false (or record-only R1 failure)")
    require(code != 0 or (data["correct"] is not False and data["converged"]), "exit 0 contradicts correctness/convergence")
    return "实测"


def small_failed(code, data):
    if data["gate_role"] == "record_only":
        return code not in (0, 5, 6)
    return code != 0 or not data["correct"] or not data["converged"]


def identity(run, *, diagnostic=False):
    return (run.suite, run.group, run.nx, run.ny, run.kz, run.ar, run.ratio,
            run.method, run.variant, run.fmt, run.diagnostic if diagnostic else False)


def aggregate(records):
    groups = {}
    for record in records:
        run = Run(**record["run"])
        if run.diagnostic:
            continue
        groups.setdefault(identity(run), []).append(record)
    rows = []
    for records_for_run in groups.values():
        records_for_run.sort(key=lambda r: r["run"]["repeat"])
        first = records_for_run[0]
        row = {"run": first["run"], "data": None, "repeatability": None, "status": first["status"]}
        row["returncodes"] = [r.get("returncode") for r in records_for_run]
        if any(r["status"] != "实测" for r in records_for_run):
            row["status"] = next(r["status"] for r in records_for_run if r["status"] != "实测")
        else:
            row["data"] = dict(first["data"])
            for key in TIMINGS + ["peak_rss_mib"]:
                values = [r["data"][key] for r in records_for_run]
                row["data"][key] = statistics.median(values) if all(v is not None for v in values) else None
            row["valid"] = all(r["data"]["correct"] is not False and r["data"]["converged"] for r in records_for_run)
            iterations = [r["data"]["iterations"] for r in records_for_run]
            row["repeatability"] = {"iterations": iterations,
                                     "max_difference": max(iterations) - min(iterations)}
        rows.append(row)
    return rows


def gates(row, rows):
    data = row["data"]
    run = Run(**row["run"])
    result = {k: None for k in ("a1", "a2", "a3", "b", "c")}
    if run.method == "lu":
        return result
    if not data:
        result["a1"] = False
        return result
    result.update(a1=data["converged"] and data["true_rel_residual"] <= 1e-12,
                  b=data["peak_rss_mib"] <= 15360,
                  c=(data["wu_per_digit"] <= 15
                     if data["converged"] and data["wu_per_digit"] is not None else None))
    if run.suite != "a" or run.fmt != "aij":
        return result
    peers = {r["run"]["ar"]: r for r in rows if r["run"]["suite"] == "a"
             and r["run"]["method"] == run.method and r["run"]["variant"] == run.variant
             and r["run"]["ratio"] == 1 and r["run"]["fmt"] == "aij"}
    if run.ratio == 1:
        base = peers.get(3.3)
        if base and not base.get("valid", False):
            result["a2"] = False
        elif base:
            baseline = base["data"]["iterations"]
            measured = [peers[ar] for ar in (33, 167) if ar in peers]
            if any(not r.get("valid", False) or r["data"]["iterations"] > 1.5 * baseline
                   for r in measured):
                result["a2"] = False
            elif len(measured) == 2:
                result["a2"] = True
    high = next((r for r in rows if r["run"]["suite"] == "a" and r["run"]["ar"] == 33
                 and r["run"]["ratio"] == 47000 and r["run"]["fmt"] == "aij"
                 and r["run"]["method"] == run.method and r["run"]["variant"] == run.variant), None)
    base = peers.get(33)
    if (high and not high.get("valid", False)) or (base and not base.get("valid", False)):
        result["a3"] = False
    elif high and base:
        result["a3"] = high["data"]["iterations"] <= 1.5 * base["data"]["iterations"]
    return result


def linear_fit(xs, ys):
    xbar, ybar = statistics.mean(xs), statistics.mean(ys)
    denominator = sum((x - xbar) ** 2 for x in xs)
    require(denominator > 0, "fit needs distinct sizes")
    slope = sum((x - xbar) * (y - ybar) for x, y in zip(xs, ys)) / denominator
    return ybar - slope * xbar, slope


def cell(value):
    if value is None:
        return "N/A"
    if type(value) is bool:
        return "PASS" if value else "FAIL"
    if isinstance(value, float):
        return f"{value:.8g}"
    rendered = str(value).replace("|", "\\|").replace("\n", " ")
    if any(variant in rendered for variant in ("t01l1", "t05l1")):
        rendered += "（实测，根因待确认）"
    return rendered


def table(lines, headings, rows):
    lines += ["", "| " + " | ".join(headings) + " |", "| " + " | ".join("---" for _ in headings) + " |"]
    lines += ["| " + " | ".join(cell(v) for v in row) + " |" for row in rows]


def report(records, notes):
    rows = aggregate(records)
    lines = ["# LS-B2 synthetic benchmark", "", "实测: raw child results and timing medians; missing runs remain failures.",
             "", *notes, "", "## Runs"]
    metrics = "gate_role record_only_reason converged correct ksp_reason n_dof nnz iterations restarts true_rel_residual omega_inf digits setup_seconds solve_seconds wu_seconds wu_per_digit setup_wu peak_rss_mib operator_complexity energy_err_exact energy_err_hs_estimate r1_max_rel_err pv_rel_err_exact r2_max_rel_diff r2_pv_rel_diff error".split()
    table(lines, ["suite/case/config", "status", "exits", *metrics, "repeatability"],
          [[str(identity(Run(**r["run"]))), r["status"], r["returncodes"],
            *[(r["data"] or {}).get(k) for k in metrics], r["repeatability"]] for r in rows])
    lines += ["", "B pmg_colagg pbj: 只记录、不作门（small 中不作门）；研究三门照常列出。"]
    lines += ["", "B colgmg_highar: 只记录、不作门（M3-LS [U-20261205-063]：被测方法换成带精化的版本，不是放宽门）。",
              "B lu: 只记录、不作门（M3-LS [U-20261205-063]：对照，坐实 LU 是否同样过不了 R1）。",
              "B colgmg_highar_ir: 须过项，R2/PV 对同矩阵 LU 精化解 ≤1e-6（Zhiwei 2026-12-05 15:49）；R1/PV 对解析解只记录。",
              "", "## B 组组装舍入下限", "", "实测；组装舍入下限是组装与几何的属性，已转连续介质求解器（Zhiwei 2026-12-05 15:49）。不外推实板 κ。"]
    references = [r for r in rows if r["data"] and r["run"]["group"] == "B"
                  and (r["run"]["method"] == "lu" or r["run"]["variant"] in ("colgmg_highar", "colgmg_highar_ir"))]
    ref_metrics = ["lu_ref_r1_max_rel_err", "lu_ref_pv_rel_err", "kappa_inf_est", "kappa_u", "lu_ref_last_correction_rel"]
    table(lines, ["case/config", *ref_metrics],
          [[str(identity(Run(**r["run"]))), *[r["data"][k] for k in ref_metrics]] for r in references])
    lines += ["", "16×12 kz2、32×24 kz1、24×18 kz2：未跑：LU 内存超出运行安全上限 4096 MiB（16×12 kz2 已实测超限，其余推断）。",
              "", "## B 组 R2/PV 门"]
    b_metrics = ["gate_role", "r2_max_rel_diff", "r2_pv_rel_diff", "true_rel_residual", "iterations", "correct"]
    table(lines, ["case/config", *b_metrics],
          [[str(identity(Run(**r["run"]))), *[r["data"][k] for k in b_metrics]]
           for r in references if r["run"]["method"] != "lu"])
    lines += ["", "## IR log"]
    log_keys = ["step", "ksp_iterations", "iterations", "true_rel_residual", "true_rel_residual_dot2",
                "r1_max_rel_err", "pv_rel_err_exact", "r2_max_rel_diff", "r2_pv_rel_diff", "omega_inf"]
    table(lines, ["case/config", *log_keys],
          [[str(identity(Run(**r["run"]))), *[entry[k] for k in log_keys]]
           for r in references for entry in r["data"]["ir_log"] or []])
    e_counts = []
    for record in records:
        match = re.search(r"E_count=([0-9.eE+-]+)", record.get("stderr", ""))
        if match:
            e_counts.append([str(identity(Run(**record["run"]))), float(match[1])])
    table(lines, ["whole-column run", "component E_count (highar-alt gate; not an LS-B2 gate)"], e_counts)
    lines += ["", "## Three gates", "", "Correctness is required before gates; unavailable A robustness baselines are N/A.",
              "Memory PASS at these sizes: 过（本卡规模恒过；实板内存门以 K1/E8 为准）."]
    gate_rows = []
    for row in rows:
        values = gates(row, rows)
        total = (False if (row["run"]["method"] != "lu" and not row.get("valid", False))
                 or any(v is False for v in values.values()) else
                 True if all(v is True for v in values.values()) else None)
        gate_rows.append([str(identity(Run(**row["run"]))), *values.values(),
                          total])
    table(lines, ["case/config", "a①", "a②", "a③", "b", "c", "三门同过"], gate_rows)
    if not any(r[-1] is True for r in gate_rows):
        lines += ["", "无方法三门同过"]
    lines += ["", "## A iteration robustness ratios", "", "AR ratios use E ratio 1; contrast ratios use AR 33. High-contrast aspect-ratio sweeps were not prescribed."]
    ratios = []
    for method, variant in CONFIGS[1:]:
        peers = {(r["run"]["ar"], r["run"]["ratio"]): r for r in rows
                 if r["run"]["suite"] == "a" and r["run"]["fmt"] == "aij"
                 and r["run"]["method"] == method and r["run"]["variant"] == variant}
        for base, target in (((3.3, 1), (33, 1)), ((3.3, 1), (167, 1)), ((33, 1), (33, 47000))):
            low, high = peers.get(base), peers.get(target)
            ratio = None
            if low and high and low.get("valid", False) and high.get("valid", False) and low["data"]["iterations"]:
                ratio = high["data"]["iterations"] / low["data"]["iterations"]
            ratios.append([method, variant, base, target, ratio, ratio <= 1.5 if ratio is not None else None])
    table(lines, ["method", "variant", "baseline (AR,E)", "target (AR,E)", "N target/N base", "≤1.5"], ratios)
    lines += ["", "## Floors"]
    diagnostics = [r for r in records if r["run"]["diagnostic"]]
    table(lines, ["case/config", "status", *FLOORS],
          [[str(identity(Run(**r["run"]))), r["status"], *[(r.get("data") or {}).get(k) for k in FLOORS]]
           for r in diagnostics])
    high_floors = [r for r in diagnostics if r.get("data")
                   and r["data"].get("floor_measured_min") is not None
                   and r["data"]["floor_measured_min"] > 1e-12]
    if high_floors:
        lines += ["", "## 地板高于受保护门", "", "待首席整理选项、Zhiwei 裁定。受保护门仍为 1e-12。"]
        table(lines, ["case", "measured", "theory", "kappa bound", "omega_inf"],
              [[str(identity(Run(**r["run"]))), *[r["data"][k] for k in
                ("floor_measured_min", "floor_theory", "floor_kappa_bound", "omega_inf")]] for r in high_floors])
    lines += ["", "## Memory and AIJ/BAIJ", "", "Raw PETSc bytes and formula estimates are separate; peak RSS includes every allocation in the child, including reference LU."]
    memory_rows = []
    for row in rows:
        if row["data"]:
            d = row["data"]
            for key, value in d["memory"].items():
                memory_rows.append([str(identity(Run(**row["run"]))), key, json.dumps(value, sort_keys=True)])
            fine = d["memory"]["petsc_fine"]
            formula = fine["formula_bytes"]
            if abs(fine["bytes"] - formula) > 0.1 * formula:
                lines += ["", f"MatGetInfo/formula discrepancy >10%: {identity(Run(**row['run']))}; raw values retained."]
    table(lines, ["case/config", "memory component", "bytes / bytes_per_dof / formula / checkpoints"], memory_rows)
    table(lines, ["case/config", "matrix bytes/DOF (MatGetInfo)", "matrix formula bytes/DOF",
                  "PC bytes/DOF (MatGetInfo; null if unavailable)", "peak RSS bytes/DOF"],
          [[str(identity(Run(**r["run"]))), d["memory"]["petsc_fine"]["bytes_per_dof"],
            d["memory"]["petsc_fine"]["formula_bytes"] / d["n_dof"],
            sum(d["memory"][k]["bytes_per_dof"] for k in ("pc_levels", "pc_interp", "pc_coarse_factor"))
            if all(d["memory"][k] is not None for k in ("pc_levels", "pc_interp", "pc_coarse_factor")) else None,
            d["peak_rss_mib"] * MIB / d["n_dof"]] for r in rows if (d := r["data"])])
    lines += ["", "## Per-level operations"]
    table(lines, ["case/config", *sorted(LEVEL_KEYS)],
          [[str(identity(Run(**row["run"]))), *[level[k] for k in sorted(LEVEL_KEYS)]]
           for row in rows if row["data"] for level in row["data"]["level_stats"] or []])
    lines += ["", "## pbj/sj and WU per iteration", "", "The approximately 28-step budget is an estimate, not a gate. Scalar-diagonal sufficiency is determined only by the reported sj measurements."]
    table(lines, ["case/config", "iterations", "WU/iteration", "28-step estimate", "fine calls", "fine seconds", "outer calls", "outer seconds"],
          [[str(identity(Run(**row["run"]))), d["iterations"],
            d["solve_seconds"] / d["wu_seconds"] / d["iterations"] if d["iterations"] else None,
            d["iterations"] <= 28, d["fine_matmult_calls"], d["fine_matmult_seconds"],
            d["outer_matmult_calls"], d["outer_matmult_seconds"]]
           for row in rows if (d := row["data"]) and row["run"]["method"] == "pmg_colagg"])
    lines += ["", "inference (no WU′ substituted): `solve_seconds′ = solve_seconds − fine_matmult_seconds + fine_matmult_calls·WU′`; `E_solve′ = solve_seconds′/(WU′·digits)`."]
    lines += ["", "## B memory fits", "", "inference: intercept c0 and slope c1 in bytes/DOF; compare 3–5 KB/DOF and 7.7 KB/DOF estimates. Extrapolations require K1/E8 Mac measurement."]
    configs = sorted({(r["run"]["method"], r["run"]["variant"] or "", r["run"]["fmt"])
                      for r in rows if r["run"]["suite"] == "b"})
    fits = []
    for config in configs:
        selected = [r for r in rows if r["data"] and r["run"]["suite"] == "b"
                    and (r["run"]["method"], r["run"]["variant"] or "", r["run"]["fmt"]) == config]
        if len(selected) != 4:
            continue
        for component in ("rss", "matrix", "pc"):
            xs, ys = [], []
            for r in selected:
                d, mem = r["data"], r["data"]["memory"]
                if component == "rss":
                    value = d["peak_rss_mib"] * MIB
                elif component == "matrix":
                    value = mem["petsc_fine"]["bytes"]
                elif all(mem[k] is not None for k in ("pc_levels", "pc_interp", "pc_coarse_factor")):
                    value = sum(mem[k]["bytes"] for k in ("pc_levels", "pc_interp", "pc_coarse_factor"))
                else:
                    value = mem["rss_checkpoints"]["pc_setup"] - mem["rss_checkpoints"]["mfem_released"]
                xs.append(d["n_dof"])
                ys.append(value)
            c0, c1 = linear_fit(xs, ys)
            fits.append([config, component, c0, c1, c0 + c1 * 1163709, c0 + c1 * 2289879])
    table(lines, ["config", "component", "c0 bytes", "c1 bytes/DOF", "inference kz1 bytes", "inference kz2 bytes"], fits)
    lines += ["", "## C coarse LU fill"]
    coarse = [r["data"] for r in rows if r["run"]["suite"] == "c" and r["data"]]
    table(lines, COARSE, [[d[k] for k in COARSE] for d in coarse])
    if len(coarse) == 3 and all(d["coarse_factor_nnz"] > 0 for d in coarse):
        xs = [d["coarse_columns"] for d in coarse]
        ys = [d["coarse_factor_nnz"] for d in coarse]
        loga, p = linear_fit([math.log(x) for x in xs], [math.log(y) for y in ys])
        basis = [x * math.log2(x) for x in xs]
        a = sum(x * y for x, y in zip(basis, ys)) / sum(x * x for x in basis)
        lines += ["", f"inference: nnz(L)={math.exp(loga):.8g}·N_c^{p:.8g}; at 3,185 columns: {math.exp(loga) * 3185**p:.8g}.",
                  "", f"inference: nnz(L)={a:.8g}·N_c·log₂N_c; at 3,185 columns: {a * 3185 * math.log2(3185):.8g}; compare estimated 2.2–8.1e8."]
    lines += ["", "## Runtime conditions"]
    table(lines, ["case/config", "conditions", "child RSS observed MiB", "error"],
          [[str(identity(Run(**r["run"]))), r.get("conditions"), r.get("observed_rss_mib"),
            r.get("error") or (r.get("data") or {}).get("error") or r.get("stderr")]
           for r in records])
    return "\n".join(lines) + "\n"


def invalid_cli_checks(executable, out):
    """Boundary checks remain in this file; no extra repository fixtures are required."""
    good = Run("small", nx=12, ny=4).args(out / "invalid.json")
    variants = [[], ["--selftest", "unknown"], good + ["--nx", "12"],
                good + ["--variant", "s05"], good + ["--unknown", "1"]]
    for flag, value in (("--method", "GAMG"), ("--method", "unknown"), ("--method", "gamg_tuned"),
                        ("--method", "boomeramg"), ("--format", "AIJ"), ("--ar", "0"),
                        ("--ar", "-1"), ("--ar", "nan"), ("--ar", "inf"),
                        ("--e-ratio", "0.5"), ("--nx", "1"), ("--ny", "1")):
        args = good.copy()
        args[args.index(flag) + 1] = value
        variants.append(args)
    b = Run("small", group="B", nx=4, ny=3, kz=1, ar=167, ratio=47).args(out / "invalid.json")
    variants += [b + ["--ar", "33"], b + ["--e-ratio", "1"],
                 ["--group", "B", "--nx", "4", "--ny", "3", "--kz", "3", "--method", "gamg", "--json", str(out / "invalid.json")],
                 Run("small", group="B", method="lu", variant="pbj").args(out / "invalid.json"),
                 Run("small", method="pmg_colagg", variant="t01").args(out / "invalid.json"),
                 Run("small", method="gamg_tuned", variant="s05").args(out / "invalid.json"),
                 Run("small").args(out / "nonexistent-directory" / "invalid.json")]
    diag_dir = str(out / "invalid-diagnostic")
    tuned = Run("small", method="gamg_tuned", variant="t01").args(out / "invalid.json")
    variants += [good + ["--diag-gamg", diag_dir], b + ["--diag-gamg", diag_dir],
                 tuned + ["--diag-gamg", diag_dir, "--floor-diagnostic"],
                 ["--diag-gamg", diag_dir, *Run("small", method="gamg_tuned", variant="t01",
                      fmt="baij").args(out / "invalid.json")],
                 tuned + ["--diag-gamg", str(executable)]]
    variants += [Run("small", method="gamg_tuned", variant=v).args(out / "invalid.json")
                 for v in ("d2j", "d2s", "d3a", "d3m")]
    variants += [Run("small", method="pmg_colagg", variant="colgmg_highar").args(out / "invalid.json"),
                 Run("small", group="B", method="pmg_colagg", variant="colgmg_highar",
                     fmt="baij").args(out / "invalid.json"),
                 Run("small", group="B", method="pmg_colagg", variant="colgmg_highar",
                     diagnostic=True).args(out / "invalid.json")]
    variants += [Run("small", group="B", method="pmg_colagg", variant="c4").args(out / "invalid.json"),
                 Run("small", group="B", method="pmg_colagg", variant="colgmg_highar").args(out / "invalid.json")
                 + ["--diag-gamg", diag_dir]]
    variants += [Run("small", method="pmg_colagg", variant="colgmg_highar_ir").args(out / "invalid.json")]
    for variant in ("colgmg_highar", "colgmg_highar_ir"):
        for options in ({"fmt": "baij"}, {"diagnostic": True}, {"nx": 16, "ny": 12, "kz": 2}):
            variants.append(Run("small", group="B", method="pmg_colagg", variant=variant,
                                **options).args(out / "invalid.json"))
    variants.append(Run("small", group="B", nx=16, ny=12, kz=2, method="lu").args(out / "invalid.json"))
    for i, args in enumerate(variants):
        target = Path(args[args.index("--json") + 1]) if "--json" in args else out / "invalid.json"
        target.unlink(missing_ok=True)
        code, _ = launch([str(executable), *args], out, f"invalid-{i}")
        stderr = (out / f"invalid-{i}.stderr").read_text()
        require(code == 2 and stderr.strip() and not target.exists(),
                f"invalid CLI case {i}: expected exit 2, stderr and no JSON; got {code}: {stderr}")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    for name in ("small", "group-a", "group-b", "group-c"):
        mode.add_argument(f"--{name}", action="store_true")
    args = parser.parse_args(argv)
    selected = "small" if args.small else "a" if args.group_a else "b" if args.group_b else "c"
    args.out.mkdir(parents=True, exist_ok=True)
    raw = args.out / "raw"
    raw.mkdir(exist_ok=True)
    results_path = args.out / "results.jsonl"
    records = [json.loads(line) for line in results_path.read_text().splitlines()] if results_path.exists() else []
    notes = []
    if selected == "b" and not any(r["run"]["suite"] == "a" for r in records):
        notes.append("A results absent: B uses only mandatory gamg and pmg_colagg pbj.")
    runs = schedule(selected, records)
    try:
        reject_diagnostic_variants(runs)
    except ValueError as error:
        print(str(error), file=sys.stderr)
        return 1
    # Replace only the selected round; keep A results available to B and C.
    records = [r for r in records if r["run"]["suite"] not in (selected, "b_reference" if selected == "b" else selected)]

    def checkpoint():
        # A dropped session must not erase completed children or leave a
        # truncated journal. These writes are outside every child measurement.
        outputs = ((results_path, "".join(json.dumps(r, allow_nan=False) + "\n" for r in records)),
                   (args.out / "table.md", report(records, notes)))
        for path, content in outputs:
            pending = path.with_name(path.name + ".tmp")
            pending.write_text(content)
            pending.replace(path)

    failure = False
    code = 0
    last_peak, last_dofs = 0, 1
    try:
        for index, run in enumerate(runs):
            stem = f"{selected}-{index:03d}"
            output = raw / f"{stem}.json"
            output.unlink(missing_ok=True)
            conditions = []
            record = {"run": dict(run.__dict__), "status": "缺失", "data": None,
                      "conditions": conditions, "returncode": None, "error": None}
            records.append(record)
            checkpoint()
            wait_memory(1.2 * last_peak * MIB * run.dofs() / last_dofs + 4096 * MIB, conditions)
            command = [str(args.executable.resolve()), *run.args(output.resolve())]
            record["command"] = command
            checkpoint()
            print(f"{stem}: {' '.join(command)}", flush=True)
            child_code, observed = launch(command, raw, stem)
            record.update(returncode=child_code, observed_rss_mib=observed)
            record["stderr"] = (raw / f"{stem}.stderr").read_text(errors="replace")
            data = None
            if output.exists():
                try:
                    data = json.loads(output.read_text())
                except (ValueError, OSError) as error:
                    record["error"] = str(error)
            record["data"] = data
            if run.group == "B" and isinstance(data, dict) and str(data.get("error") or "").startswith("reference invalid"):
                record["status"] = "FAIL: reference invalid"
                raise StopRound(data["error"] + "; report M3-LS")
            try:
                record["status"] = classify(child_code, data, run)
            except ValueError as error:
                record["status"] = "FAIL: invalid JSON/acceptance"
                record["error"] = str(error)
                failure = True
                if run.variant == "colgmg_highar_ir":
                    raise StopRound(f"colgmg_highar_ir invalid JSON/acceptance: {error}; report M3-LS")
            if record["status"] == "实测":
                record["data"] = data
                last_peak, last_dofs = data["peak_rss_mib"], data["n_dof"]
                if last_peak > 4096:
                    raise StopRound("driver peak RSS exceeds 4096 MiB; report M3-LS")
                if selected == "small":
                    failure |= small_failed(child_code, data)
                else:
                    failure |= data["gate_role"] == "gate" and (child_code == 5 or (
                        data["converged"] and data["correct"] is False))
                if run.variant == "colgmg_highar_ir" and small_failed(child_code, data):
                    raise StopRound("colgmg_highar_ir failed R2/PV or protected residual; report M3-LS")
                if run.group == "B" and str(data.get("error") or "").startswith("reference invalid"):
                    raise StopRound(data["error"] + "; report M3-LS")
            elif record["status"] == "缺失":
                failure = True
                record["error"] = record["error"] or f"undefined driver exit {child_code} or missing JSON"
            print(f"{stem}: {record['status']} (driver exit {child_code})", flush=True)
            checkpoint()
        if selected == "small":
            invalid_cli_checks(args.executable.resolve(), raw)
    except StopRound as error:
        notes.append(str(error))
        if records:
            records[-1]["error"] = str(error)
        code = error.code
    except (OSError, ValueError) as error:
        notes.append(str(error))
        code = 1
    finally:
        checkpoint()
    return code or int(failure)


def acceptance_record():
    """Complete synthetic JSON fixture, independent of the missing numerical driver."""
    return {
        "group": "A", "method": "pmg_colagg", "variant": "pbj", "format": "aij",
        "floor_diagnostic": False, "nx": 12, "ny": 4, "kz": 2, "ar": 3.3,
        "e_ratio": 1, "n_dof": 6075, "nnz": 100000, "iterations": 10, "restarts": 0,
        "converged": True, "ksp_reason": 2, "true_rel_residual": 1e-13,
        "omega_inf": 1e-16, "a_norm_inf": 1e10, "x_norm_inf": 1e-4,
        "b_norm_inf": 1e3, "digits": 13.0, "floor_measured_min": None,
        "floor_last20_min": None, "floor_last20_max": None,
        "x_iterate_max_norm_inf": None, "floor_theory": None,
        "floor_kappa_bound": None, "kappa_inf_est": None,
        "setup_seconds": 0.2, "solve_seconds": 0.13, "wu_seconds": 0.001,
        "wu_per_digit": 10.0, "setup_wu": 200.0, "peak_rss_mib": 32.0,
        "operator_complexity": 1.5, "energy_err_exact": 1e-8,
        "energy_err_hs_estimate": 1e-8, "colagg_rank_deficient_aggregates": 0,
        "coarse_n": 650, "coarse_nnz": 10000, "coarse_columns": 65,
        "coarse_factor_nnz": 20000, "coarse_factor_bytes": 0,
        "coarse_factor_seconds": 0.1, "outer_matmult_calls": 10,
        "outer_matmult_seconds": 0.01, "fine_matmult_calls": 100,
        "fine_matmult_seconds": 0.1, "level_stats_source": "wrapped",
        "level_stats": [
            {"level": 0, "n_rows": 650, "nnz": 10000,
             "smooth_calls": 0, "smooth_matmult_calls": 0, "smooth_seconds": 0,
             "residual_calls": 0, "residual_seconds": 0, "restrict_calls": None,
             "restrict_seconds": None, "interp_calls": None, "interp_seconds": None,
             "interp_restrict_calls": None, "interp_restrict_seconds": None,
             "coarse_solve_calls": 10, "coarse_solve_seconds": 0.01},
            {"level": 1, "n_rows": 975, "nnz": 40000,
             "smooth_calls": 20, "smooth_matmult_calls": 60, "smooth_seconds": 0.02,
             "residual_calls": 10, "residual_seconds": 0.01, "restrict_calls": 10,
             "restrict_seconds": 0.01, "interp_calls": 10, "interp_seconds": 0.01,
             "interp_restrict_calls": None, "interp_restrict_seconds": None,
             "coarse_solve_calls": None, "coarse_solve_seconds": None},
            {"level": 2, "n_rows": 6075, "nnz": 100000,
             "smooth_calls": 20, "smooth_matmult_calls": 60, "smooth_seconds": 0.06,
             "residual_calls": 10, "residual_seconds": 0.01, "restrict_calls": 10,
             "restrict_seconds": 0.01, "interp_calls": 10, "interp_seconds": 0.01,
             "interp_restrict_calls": None, "interp_restrict_seconds": None,
             "coarse_solve_calls": None, "coarse_solve_seconds": None}],
        "memory": {
            "mfem_sparse": {"bytes": 1224304, "bytes_per_dof": 1224304 / 6075},
            "petsc_fine": {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 1224304},
            "pc_levels": {"bytes": 0, "bytes_per_dof": 0},
            "pc_interp": {"bytes": 0, "bytes_per_dof": 0},
            "pc_coarse_factor": {"bytes": 0, "bytes_per_dof": 0},
            "krylov": {"bytes": 291600, "bytes_per_dof": 48},
            "rss_checkpoints": {"mesh_fes": 1000000, "mfem_assembled": 2000000,
                                "petsc_copied": 3000000, "mfem_released": 2000000,
                                "pc_setup": 4000000, "solve": 5000000}},
        "r1_max_rel_err": 1e-8, "r2_max_rel_diff": 1e-9, "r2_pv_rel_diff": 1e-9,
        "pv_rel_err_exact": 1e-8, "kappa_u": None,
        "lu_ref_r1_max_rel_err": None, "lu_ref_pv_rel_err": None,
        "lu_ref_last_correction_rel": None, "record_only_reason": None,
        "true_rel_residual_dot2": None, "ir_steps": None, "ir_log": None,
        "correct": True, "gate_role": "gate", "gate_a1": True, "gate_b": True, "gate_c": True, "error": None}


def highar_record(ir=False):
    run = Run("small", group="B", nx=4, ny=3, ar=167, ratio=47,
              kz=1, method="pmg_colagg",
              variant="colgmg_highar_ir" if ir else "colgmg_highar")
    data = acceptance_record()
    data.update(group="B", nx=4, ny=3, ar=167, e_ratio=47, kz=1, n_dof=5859,
                variant=run.variant, level_stats_source="ksp_totalits",
                colagg_rank_deficient_aggregates=None, coarse_columns=63, coarse_n=321,
                floor_theory=1e-14, r1_max_rel_err=3e-6, pv_rel_err_exact=2e-6,
                r2_max_rel_diff=1e-9, r2_pv_rel_diff=1e-9,
                lu_ref_r1_max_rel_err=3e-6, lu_ref_pv_rel_err=2e-6,
                lu_ref_last_correction_rel=1e-12, kappa_inf_est=1e11,
                kappa_u=math.ldexp(1e11, -53), gate_role="gate" if ir else "record_only",
                record_only_reason=None if ir else "m3ls-u-20261205-063-colgmg-highar-b")
    data.update({key: None for key in COUNTERS})
    data["level_stats"] = [dict.fromkeys(LEVEL_KEYS), dict.fromkeys(LEVEL_KEYS)]
    data["level_stats"][0].update(level=0, n_rows=321, nnz=10000, coarse_solve_calls=10)
    data["level_stats"][1].update(level=1, n_rows=5859, nnz=100000, smooth_calls=20)
    for key, value in data["memory"].items():
        if key != "rss_checkpoints":
            value["bytes_per_dof"] = value["bytes"] / 5859
    if ir:
        data.update(ir_steps=3, true_rel_residual_dot2=1e-16)
        data["ir_log"] = [dict(step=i, ksp_iterations=4 if i == 0 else 2,
                               iterations=4 + 2*i, **{key: data[key] for key in (
                                   "true_rel_residual", "true_rel_residual_dot2", "r1_max_rel_err",
                                   "pv_rel_err_exact", "r2_max_rel_diff", "r2_pv_rel_diff", "omega_inf")})
                          for i in range(4)]
    return run, data


class RunnerAcceptance(unittest.TestCase):
    def setUp(self):
        self.run = Run("small", nx=12, ny=4, method="pmg_colagg", variant="pbj")

    def test_complete_record_and_exact_keys(self):
        validate(acceptance_record(), self.run)
        for malformed in ([], 1, "invalid", True):
            with self.subTest(malformed=malformed), self.assertRaises(ValueError):
                validate(malformed, self.run)
        for key in KEYS:
            data = acceptance_record()
            del data[key]
            with self.subTest(key=key), self.assertRaises(ValueError):
                validate(data, self.run)

    def test_numeric_guards_and_false_success(self):
        mutations = {"true_rel_residual": 1.01e-12, "r1_max_rel_err": 1.01e-6,
                     "r2_max_rel_diff": 1.01e-6, "r2_pv_rel_diff": 1.01e-6,
                     "iterations": 1001, "floor_measured_min": 1e-15,
                     "ksp_reason": -3, "level_stats_source": "pc_mg_log",
                     "coarse_factor_nnz": 9999, "wu_seconds": float("nan"),
                     "fine_matmult_calls": 10, "gate_a1": False}
        for key, value in mutations.items():
            data = acceptance_record()
            data[key] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                validate(data, self.run)
        for index, key, value in ((2, "smooth_calls", 19), (0, "coarse_solve_calls", 9),
                                  (1, "coarse_solve_calls", 0)):
            data = acceptance_record()
            data["level_stats"][index][key] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                validate(data, self.run)

    def test_memory_and_checkpoint_requirements(self):
        for key in MEMORY_KEYS:
            data = acceptance_record()
            del data["memory"][key]
            with self.subTest(key=key), self.assertRaises(ValueError):
                validate(data, self.run)
        data = acceptance_record()
        del data["memory"]["rss_checkpoints"]["mfem_released"]
        with self.assertRaisesRegex(ValueError, "six memory checkpoints"):
            validate(data, self.run)

    def test_floor_diagnostic_nullability_and_positive_minimum(self):
        data = acceptance_record()
        data.update(floor_diagnostic=True, level_stats=None, gate_c=None, gate_role=None)
        data.update({key: None for key in TIMINGS})
        data.update(floor_measured_min=1e-14, floor_last20_min=2e-14,
                    floor_last20_max=3e-14, x_iterate_max_norm_inf=1e-4,
                    floor_theory=1e-13, floor_kappa_bound=None, kappa_inf_est=None)
        run = replace(self.run, diagnostic=True)
        validate(data, run)
        for minimum in (0, -1, float("nan"), float("inf")):
            with self.subTest(minimum=minimum), self.assertRaises(ValueError):
                validate(dict(data, floor_measured_min=minimum), run)

    def test_exit_policy_missing_json_and_narrow_baij_exception(self):
        for code in (0, 1, 5, 6, -9, 77):
            self.assertEqual(classify(code, None, self.run), "缺失")
        self.assertEqual(classify(1, acceptance_record(), self.run), "缺失")
        for code in (2, 3, 4):
            with self.assertRaises(StopRound):
                classify(code, None, self.run)
        for code in (2, 3, 4):
            with self.assertRaises(StopRound):
                classify(code, None, replace(self.run, fmt="baij"))
        data = acceptance_record()
        data.update(correct=False, r1_max_rel_err=1e-5)
        self.assertEqual(classify(5, data, self.run), "实测")
        data.update(converged=False, gate_a1=False, gate_c=None, wu_per_digit=None,
                    r1_max_rel_err=None, r2_max_rel_diff=None, r2_pv_rel_diff=None)
        self.assertEqual(classify(6, data, self.run), "实测")

    def test_prescribed_schedules(self):
        small = schedule("small", [])
        self.assertEqual([(r.method, r.variant) for r in small[:6]],
                         [("lu", None), ("gamg", None), ("gamg_tuned", "t01l1"),
                          ("boomeramg", "s08"), ("pmg_colagg", "pbj"), ("pmg_colagg", "sj")])
        self.assertEqual(len(small), 11)
        self.assertTrue(small[6].diagnostic)
        self.assertEqual((small[7].group, small[7].nx, small[7].ny, small[7].kz), ("B", 4, 3, 1))
        self.assertEqual((small[7].method, small[7].variant), ("pmg_colagg", "pbj"))
        self.assertEqual((small[8].group, small[8].nx, small[8].ny, small[8].kz,
                          small[8].method, small[8].variant, small[8].fmt, small[8].diagnostic),
                         ("B", 4, 3, 1, "pmg_colagg", "colgmg_highar", "aij", False))
        a = schedule("a", [])
        self.assertEqual(len(a), 161)
        self.assertEqual(sum(r.diagnostic for r in a), 40)
        self.assertEqual(sum(r.fmt == "baij" for r in a), 1)
        self.assertEqual([(r.method, r.variant) for r in small[8:]],
                         [("pmg_colagg", "colgmg_highar"), ("lu", None),
                          ("pmg_colagg", "colgmg_highar_ir")])
        b = schedule("b", [])
        self.assertEqual(len(b), 42)
        refs = [r for r in b if r.method == "lu" or r.variant in ("colgmg_highar", "colgmg_highar_ir")]
        self.assertEqual(len(refs), 6)
        self.assertEqual({(r.nx, r.ny, r.kz) for r in refs}, {(8, 6, 1), (16, 12, 1)})
        self.assertTrue(all(r.dofs() <= 80000 and not r.diagnostic for r in refs))
        self.assertEqual(len([r for r in b if r.suite == "b"]), 36)
        self.assertEqual([(r.nx, r.ny) for r in schedule("c", [])], [(12, 4), (24, 8), (48, 16)])
        for mode in ("a", "c"):
            self.assertFalse(any(r.variant == "colgmg_highar" for r in schedule(mode, [])))

    def test_colgmg_highar_requires_two_logged_levels_and_keeps_acceptance_guards(self):
        run, data = highar_record()
        validate(data, run)
        levels = data["level_stats"]
        mutations = [("level_stats_source", "wrapped"),
                     ("level_stats", levels[:1]),
                     ("level_stats", levels + [dict(levels[-1], level=2)]),
                     ("colagg_rank_deficient_aggregates", 0),
                     ("coarse_columns", 20), ("coarse_n", 320), ("restarts", 4),
                     ("coarse_factor_nnz", 9999), ("true_rel_residual", 1.01e-12),
                     ("r2_max_rel_diff", 1.01e-6), ("r2_pv_rel_diff", 1.01e-6), ("gate_role", "gate")]
        for key, value in mutations:
            with self.subTest(key=key), self.assertRaises(ValueError):
                validate(dict(data, **{key: value}), run)
        for index, key, value in ((1, "smooth_calls", 19), (1, "smooth_calls", None),
                                  (0, "coarse_solve_calls", 9),
                                  (0, "coarse_solve_calls", None), (1, "smooth_seconds", 1.)):
            changed = [dict(level) for level in levels]
            changed[index][key] = value
            with self.subTest(index=index, key=key), self.assertRaises(ValueError):
                validate(dict(data, level_stats=changed), run)

    def test_record_only_b_pbj_keeps_integrity_and_numerical_guards(self):
        run = Run("small", group="B", nx=4, ny=3, ar=167, ratio=47,
                  kz=1, method="pmg_colagg", variant="pbj")
        data = acceptance_record()
        data.update(group="B", nx=4, ny=3, ar=167, e_ratio=47, kz=1, n_dof=5859,
                    coarse_columns=20, gate_role="record_only",
                    record_only_reason="zhiwei-20261205-pbj-b", converged=False,
                    correct=None, gate_a1=False, gate_c=None, wu_per_digit=None,
                    ksp_reason=-3, true_rel_residual=2e-7, r1_max_rel_err=3e-6,
                    r2_max_rel_diff=None, r2_pv_rel_diff=None)
        for key, value in data["memory"].items():
            if key != "rss_checkpoints":
                value["bytes_per_dof"] = value["bytes"] / 5859
        self.assertEqual(classify(6, data, run), "实测")
        self.assertFalse(small_failed(6, data))
        self.assertTrue(small_failed(6, dict(data, gate_role="gate")))
        self.assertEqual(classify(5, data, run), "实测")
        self.assertFalse(small_failed(5, data))
        for key, value in (("gate_role", "gate"), ("level_stats", []), ("memory", {})):
            with self.subTest(key=key), self.assertRaises(ValueError):
                validate(dict(data, **{key: value}), run)
        malformed = [dict(level) for level in data["level_stats"]]
        malformed[-1]["smooth_calls"] = 19
        with self.assertRaises(ValueError):
            validate(dict(data, level_stats=malformed), run)

    def test_b_ir_fixed_log_reference_and_same_matrix_correctness(self):
        run, data = highar_record(ir=True)
        validate(data, run)
        self.assertEqual(classify(0, data, run), "实测")
        for key, value in (("r2_max_rel_diff", 1.01e-6), ("r2_pv_rel_diff", 1.01e-6),
                           ("lu_ref_last_correction_rel", 1.01e-8), ("kappa_u", 1.),
                           ("ir_steps", 4), ("ir_log", []),
                           ("true_rel_residual_dot2", None), ("record_only_reason", "wrong")):
            with self.subTest(key=key), self.assertRaises(ValueError):
                validate(dict(data, **{key: value}), run)
        for key in data["ir_log"][-1]:
            changed = [dict(row) for row in data["ir_log"]]
            changed[-1][key] = None if key != "step" else 1
            with self.subTest(log_key=key), self.assertRaises(ValueError):
                validate(dict(data, ir_log=changed), run)
        changed = [dict(row) for row in data["ir_log"]]
        changed[-1]["r2_max_rel_diff"] = 2e-9
        with self.assertRaises(ValueError):
            validate(dict(data, ir_log=changed), run)

    def test_b_record_only_lu_and_unreferenced_gamg_correctness(self):
        run, data = highar_record()
        run = replace(run, method="lu", variant=None)
        data.update(method="lu", variant=None, correct=None, level_stats=None,
                    level_stats_source=None, floor_theory=None, wu_per_digit=None, gate_c=None,
                    record_only_reason="m3ls-u-20261205-063-lu-b",
                    r2_max_rel_diff=None, r2_pv_rel_diff=None)
        data.update({key: None for key in COARSE})
        self.assertEqual(classify(0, data, run), "实测")
        self.assertFalse(small_failed(5, data))
        run = replace(run, method="gamg")
        data.update(method="gamg", gate_role=None, record_only_reason=None,
                    level_stats_source="pc_mg_log", floor_diagnostic=True)
        data.update({key: None for key in TIMINGS + FLOORS})
        data.update(floor_measured_min=1e-14, floor_last20_min=2e-14,
                    floor_last20_max=3e-14, x_iterate_max_norm_inf=1e-4, floor_theory=1e-13,
                    lu_ref_r1_max_rel_err=None, lu_ref_pv_rel_err=None,
                    lu_ref_last_correction_rel=None, kappa_u=None)
        validate(data, replace(run, diagnostic=True))
        rows = aggregate([{"run": dict(replace(run, diagnostic=False).__dict__),
                           "data": data, "status": "实测"}])
        self.assertTrue(rows[0]["valid"])

    def test_diagnostic_variants_cannot_enter_benchmark_schedules(self):
        for mode in ("small", "a", "b", "c"):
            reject_diagnostic_variants(schedule(mode, []))
        for variant in ("d2j", "d2s", "d3a", "d3m"):
            with self.subTest(variant=variant), self.assertRaisesRegex(ValueError, "diagnostic"):
                reject_diagnostic_variants([replace(self.run, variant=variant)])

    def test_first_iterations_median_timing_and_repeatability(self):
        records = []
        for i, seconds in enumerate((0.2, 0.1, 0.9)):
            data = acceptance_record()
            data.update(iterations=10 + i, solve_seconds=seconds)
            records.append({"run": dict(replace(self.run, repeat=i).__dict__), "data": data, "status": "实测"})
        row = aggregate(records)[0]
        self.assertEqual(row["data"]["iterations"], 10)
        self.assertAlmostEqual(row["data"]["solve_seconds"], 0.2)
        self.assertEqual(row["repeatability"]["max_difference"], 2)

    def test_failed_setup_floor_is_unavailable_and_repeats_keep_null_timings(self):
        run = replace(self.run, method="gamg_tuned", variant="t01", diagnostic=True)
        data = acceptance_record()
        data.update(method="gamg_tuned", variant="t01", floor_diagnostic=True, gate_role=None,
                    converged=False, correct=False, iterations=0, ksp_reason=-11,
                    gate_a1=False, gate_c=None, error="FACTOR_NUMERIC_ZEROPIVOT",
                    level_stats=None, level_stats_source="pc_mg_log",
                    colagg_rank_deficient_aggregates=None,
                    r1_max_rel_err=None, r2_max_rel_diff=None, r2_pv_rel_diff=None)
        data.update({key: None for key in TIMINGS + COARSE})
        validate(data, run)
        data["floor_measured_min"] = 1e-12
        with self.assertRaisesRegex(ValueError, "must be null"):
            validate(data, run)
        timed = acceptance_record()
        timed["wu_per_digit"] = None
        records = [{"run": dict(replace(self.run, repeat=i).__dict__), "data": timed,
                    "status": "实测"} for i in range(3)]
        self.assertIsNone(aggregate(records)[0]["data"]["wu_per_digit"])

    def test_nonfinite_solution_does_not_report_zero_energy_error(self):
        data = acceptance_record()
        data.update(converged=False, correct=False, iterations=0, ksp_reason=-11,
                    gate_a1=False, gate_c=None, true_rel_residual=None, omega_inf=None,
                    x_norm_inf=None, energy_err_exact=0.,
                    r1_max_rel_err=None, r2_max_rel_diff=None, r2_pv_rel_diff=None)
        with self.assertRaisesRegex(ValueError, "energy"):
            validate(data, self.run)

    def test_robustness_gates_and_b_method_selection(self):
        records = []
        for ar, ratio, iterations in ((3.3, 1, 10), (33, 1, 15), (167, 1, 15), (33, 47000, 22)):
            run = Run("a", nx=12, ny=4, ar=ar, ratio=ratio, method="gamg_tuned", variant="t05")
            data = dict(acceptance_record(), iterations=iterations)
            records.append({"run": dict(run.__dict__), "status": "实测", "data": data})
        rows = aggregate(records)
        self.assertTrue(gates(rows[2], rows)["a2"])
        self.assertTrue(gates(rows[2], rows)["a3"])
        self.assertIsNone(gates(rows[3], rows)["a2"])
        self.assertTrue(any(r.method == "gamg_tuned" and r.variant == "t05" for r in schedule("b", records)))
        records[2]["data"]["iterations"] = 16
        rows = aggregate(records)
        self.assertFalse(gates(rows[2], rows)["a2"])
        self.assertFalse(any(r.method == "gamg_tuned" for r in schedule("b", records)))

    def test_report_cannot_claim_total_success_without_robustness_sweeps(self):
        record = {"run": dict(self.run.__dict__), "status": "实测", "data": acceptance_record()}
        rendered = report([record], [])
        gate_section = rendered.split("## Three gates", 1)[1].split("## A iteration robustness", 1)[0]
        gate_row = next(line for line in gate_section.splitlines() if line.startswith("| ('small'"))
        self.assertEqual(gate_row.split("|")[-2].strip(), "N/A")

    def test_run_table_retains_failed_setup_reason_and_error(self):
        run = replace(self.run, method="gamg_tuned", variant="t01")
        data = dict(acceptance_record(), converged=False, correct=False,
                    ksp_reason=-11, iterations=0,
                    error="PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT")
        rendered = report([{"run": dict(run.__dict__), "status": "实测", "data": data,
                            "returncode": 6}], [])
        run_section = rendered.split("## Runs", 1)[1].split("## B 组", 1)[0]
        header = next(line for line in run_section.splitlines() if line.startswith("| suite/"))
        for field in ("converged", "correct", "ksp_reason", "error"):
            self.assertIn(f"| {field} |", header)
        self.assertIn("| -11 |", run_section)
        self.assertIn("FACTOR_NUMERIC_ZEROPIVOT", run_section)

    def test_baij_block_size_contract_error_is_fatal(self):
        run = replace(self.run, fmt="baij")
        with self.assertRaisesRegex(StopRound, "BAIJ block size"):
            classify(2, {"error": "BAIJ block size is not 3"}, run)

    def test_baij_only_verified_petsc_unsupported_error_can_continue(self):
        run = replace(self.run, fmt="baij")
        unsupported = {"error": "PETSC_ERR_SUP: No support for this operation for this object type: MatPtAP"}
        self.assertEqual(classify(2, unsupported, run), "实测：PETSc 不支持")
        with self.assertRaises(StopRound):
            classify(2, unsupported, self.run)
        for data in (None, [], {}, {"error": None}, {"error": 56},
                     {"error": "invalid --nx"}, {"error": "cannot write --json"},
                     {"error": "Argument out of range"}, {"error": "Out of memory"},
                     {"error": "No support for this operation for this object type"},
                     {"error": "other failure mentions PETSC_ERR_SUP: MatPtAP"}):
            with self.subTest(data=data), self.assertRaises(StopRound):
                classify(2, data, run)

    def test_nonconvergence_preserves_memory_gate_and_marks_effort_not_applicable(self):
        run = Run("b", group="B", nx=4, ny=3, kz=1, ar=167, ratio=47,
                  method="pmg_colagg", variant="pbj")
        data = dict(acceptance_record(), converged=False, correct=None,
                    true_rel_residual=2e-7, wu_per_digit=None, peak_rss_mib=64)
        rows = aggregate([{"run": dict(run.__dict__), "status": "实测", "data": data}])
        self.assertEqual(gates(rows[0], rows),
                         {"a1": False, "a2": None, "a3": None, "b": True, "c": None})

    def test_unmeasured_a_robustness_cases_are_not_reported_as_measured_failures(self):
        run = replace(self.run, suite="a")
        records = [{"run": dict(run.__dict__), "status": "实测", "data": acceptance_record()}]
        rows = aggregate(records)
        self.assertIsNone(gates(rows[0], rows)["a2"])
        self.assertIsNone(gates(rows[0], rows)["a3"])
        # A known failed baseline is already enough to fail robustness, even
        # before the remaining aspect ratios have been measured.
        records[0]["data"]["converged"] = False
        rows = aggregate(records)
        self.assertFalse(gates(rows[0], rows)["a2"])

    def test_missing_result_fails_total_without_inventing_resource_measurements(self):
        record = {"run": dict(self.run.__dict__), "status": "缺失", "data": None}
        rows = aggregate([record])
        self.assertEqual(gates(rows[0], rows),
                         {"a1": False, "a2": None, "a3": None, "b": None, "c": None})
        section = report([record], []).split("## Three gates", 1)[1].split("## A iteration", 1)[0]
        row = next(line for line in section.splitlines() if line.startswith("| ('small'"))
        self.assertEqual(row.split("|")[-2].strip(), "FAIL")

    def test_correctness_failure_retains_measured_gates_but_fails_total_and_selection(self):
        records = []
        for ar, ratio in ((3.3, 1), (33, 1), (167, 1), (33, 47000)):
            run = Run("a", ar=ar, ratio=ratio, method="gamg_tuned", variant="t05l1")
            data = dict(acceptance_record(), iterations=10, correct=ar != 167)
            records.append({"run": dict(run.__dict__), "status": "实测", "data": data})
        rows = aggregate(records)
        self.assertTrue(gates(rows[2], rows)["a1"])
        self.assertTrue(gates(rows[2], rows)["b"])
        self.assertTrue(gates(rows[2], rows)["c"])
        self.assertFalse(any(r.variant == "t05l1" for r in schedule("b", records)))
        gate_section = report(records, []).split("## Three gates", 1)[1].split("## A iteration", 1)[0]
        gate_row = next(line for line in gate_section.splitlines()
                        if line.startswith("| ('a'") and ", 167," in line)
        self.assertEqual(gate_row.split("|")[-2].strip(), "FAIL")

    def test_stub_round_records_all_eleven_missing_results(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            driver = directory / "stub"
            driver.write_text("#!/usr/bin/env python3\nimport sys\nprint('not implemented', file=sys.stderr)\nsys.exit(1)\n")
            driver.chmod(0o755)
            # Exercise real child processes, JSONL writing and Markdown rendering.
            # This tiny fixture needs no memory reservation; the real CTest uses the monitor.
            original_wait = globals()["wait_memory"]
            try:
                globals()["wait_memory"] = lambda required, history: history.append({"fixture": True})
                result = main([str(driver), "--out", str(directory / "results"), "--small"])
            finally:
                globals()["wait_memory"] = original_wait
            self.assertEqual(result, 1)
            records = [json.loads(line) for line in (directory / "results/results.jsonl").read_text().splitlines()]
            self.assertEqual(len(records), 11)
            self.assertTrue(all(r["status"] == "缺失" and r["returncode"] == 1 for r in records))
            self.assertIn("缺失", (directory / "results/table.md").read_text())

    def test_completed_child_is_checkpointed_before_the_next_child_starts(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            driver = directory / "checkpoint-reader"
            data = json.dumps(acceptance_record())
            driver.write_text(
                "#!/usr/bin/env python3\nimport sys, json\nfrom pathlib import Path\n"
                "out = Path(sys.argv[sys.argv.index('--json')+1])\n"
                "if out.stem.endswith('001'):\n"
                "    journal = out.parent.parent / 'results.jsonl'\n"
                "    if not journal.exists():\n"
                "        sys.exit(2)\n"
                "    first = json.loads(journal.read_text().splitlines()[0])\n"
                "    if first['status'] != '实测' or first['data'] is None:\n"
                "        sys.exit(2)\n"
                f"out.write_text({data!r})\n")
            driver.chmod(0o755)
            original_wait, original_schedule = globals()["wait_memory"], globals()["schedule"]
            try:
                globals()["wait_memory"] = lambda required, history: None
                globals()["schedule"] = lambda mode, previous: [self.run, replace(self.run, repeat=1)]
                result = main([str(driver), "--out", str(directory / "out"), "--group-c"])
            finally:
                globals()["wait_memory"], globals()["schedule"] = original_wait, original_schedule
            self.assertEqual(result, 0)
            records = [json.loads(line) for line in (directory / "out/results.jsonl").read_text().splitlines()]
            self.assertEqual(len(records), 2)
            self.assertTrue(all(r["status"] == "实测" for r in records))

    def test_colgmg_highar_fatal_exit_stops_round_and_retains_prior_results(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            driver = directory / "pending-component"
            driver.write_text(
                "#!/usr/bin/env python3\nimport sys\n"
                "if '--variant' in sys.argv and sys.argv[sys.argv.index('--variant') + 1] == 'colgmg_highar':\n"
                "    print('colgmg_highar: unsupported input', file=sys.stderr)\n"
                "    sys.exit(2)\n"
                "sys.exit(1)\n")
            driver.chmod(0o755)
            original_wait = globals()["wait_memory"]
            try:
                globals()["wait_memory"] = lambda required, history: None
                result = main([str(driver), "--out", str(directory / "results"), "--small"])
            finally:
                globals()["wait_memory"] = original_wait
            self.assertEqual(result, 1)
            records = [json.loads(line) for line in (directory / "results/results.jsonl").read_text().splitlines()]
            self.assertEqual(len(records), 9)
            self.assertTrue(all(r["returncode"] == 1 for r in records[:8]))
            self.assertEqual(records[-2]["run"]["variant"], "pbj")
            self.assertEqual(records[-1]["run"]["variant"], "colgmg_highar")
            self.assertEqual(records[-1]["returncode"], 2)
            self.assertIsNone(records[-1]["data"])
            self.assertIn("unsupported input", records[-1]["stderr"])
            self.assertIn("driver returned 2", (directory / "results/table.md").read_text())

    def test_b_report_contains_ir_and_assembly_floor_without_slope_samples(self):
        run, data = highar_record(ir=True)
        run = replace(run, suite="b_reference")
        rendered = report([{"run": dict(run.__dict__), "status": "实测", "data": data}], [])
        for title in ("B 组组装舍入下限", "B 组 R2/PV 门", "IR log", "未跑：LU 内存"):
            self.assertIn(title, rendered)
        fit_section = rendered.split("## B memory fits", 1)[1].split("## C coarse LU fill", 1)[0]
        self.assertNotIn("b_reference", fit_section)

    def test_b_invalid_reference_stops_immediately_but_a_negative_reference_is_recorded(self):
        for group, expected_count in (("B", 1), ("A", 2)):
            with self.subTest(group=group), tempfile.TemporaryDirectory() as tmp:
                directory = Path(tmp)
                driver = directory / "invalid-reference"
                driver.write_text("#!/usr/bin/env python3\nimport sys, json\n"
                                  "with open(sys.argv[sys.argv.index('--json')+1], 'w') as f:\n"
                                  "    json.dump({'error':'reference invalid: third correction exceeds gate'}, f)\n"
                                  "sys.exit(5)\n")
                driver.chmod(0o755)
                original_wait, original_schedule = globals()["wait_memory"], globals()["schedule"]
                try:
                    globals()["wait_memory"] = lambda required, history: None
                    globals()["schedule"] = lambda mode, previous: [replace(self.run, group=group)] * 2
                    result = main([str(driver), "--out", str(directory / "out"), "--small"])
                finally:
                    globals()["wait_memory"], globals()["schedule"] = original_wait, original_schedule
                records = [json.loads(line) for line in (directory / "out/results.jsonl").read_text().splitlines()]
                self.assertEqual(result, 1)
                self.assertEqual(len(records), expected_count)
                self.assertIn("reference invalid", records[0]["data"]["error"])

    def test_invalid_ir_record_stops_before_the_next_child(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            run, data = highar_record(ir=True)
            data["r2_max_rel_diff"] = 2e-6
            # A reported success with a failed R2 must neither pass nor allow
            # another research child to run, even if schema validation fails.
            driver = directory / "bad-ir"
            driver.write_text("#!/usr/bin/env python3\nimport sys, json\n"
                              "with open(sys.argv[sys.argv.index('--json')+1], 'w') as f:\n"
                              f"    json.dump(json.loads({json.dumps(data)!r}), f)\n")
            driver.chmod(0o755)
            original_wait, original_schedule = globals()["wait_memory"], globals()["schedule"]
            try:
                globals()["wait_memory"] = lambda required, history: None
                globals()["schedule"] = lambda mode, previous: [run, replace(run, method="gamg", variant=None)]
                result = main([str(driver), "--out", str(directory / "out"), "--group-b"])
            finally:
                globals()["wait_memory"], globals()["schedule"] = original_wait, original_schedule
            records = [json.loads(line) for line in (directory / "out/results.jsonl").read_text().splitlines()]
            self.assertEqual(result, 1)
            self.assertEqual(len(records), 1)
            self.assertIn("invalid JSON/acceptance", records[0]["status"])

    def test_linear_fit_known_independent_points(self):
        intercept, slope = linear_fit([1, 2, 4], [5, 8, 14])
        self.assertAlmostEqual(intercept, 2)
        self.assertAlmostEqual(slope, 3)


if __name__ == "__main__":
    if sys.argv[1:] == ["--test-runner"]:
        unittest.main(argv=[sys.argv[0]])
    else:
        sys.exit(main())
