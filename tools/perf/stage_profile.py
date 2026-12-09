"""Measure sequential commands without depending on the benchmark harness."""

from __future__ import annotations

import argparse
import json
import math
import os
import re
import signal
import stat
import subprocess
import sys
import tempfile
import threading
import time
import uuid
from collections.abc import Mapping, Sequence
from dataclasses import dataclass
from pathlib import Path


PLAN_SCHEMA = "chipcae.stage_plan/0.1"
REPORT_SCHEMA = "chipcae.stage_profile/0.1"


class PlanError(ValueError):
    """A plan cannot be run; validation has no filesystem side effects."""


@dataclass
class Stage:
    id: str
    argv: list[str]
    watch: Path | None
    inputs: list[Path]
    timeout_s: float


def normalize_maxrss(value: int, platform: str) -> int:
    if platform.startswith("linux"):
        return int(value * 1024)
    if platform == "darwin":
        return int(value)
    raise ValueError(f"unsupported platform: {platform}")


def _check_platform() -> None:
    try:
        normalize_maxrss(0, sys.platform)
    except ValueError as error:
        raise PlanError(str(error)) from error
    if not hasattr(os, "wait4"):
        raise PlanError(f"unsupported platform: {sys.platform} (wait4 required)")


def _expand(value: str, variables: Mapping[str, str]) -> str:
    def replace(match: re.Match[str]) -> str:
        name = match.group(1)
        if name not in variables:
            raise PlanError(f"unresolved placeholder: {name}")
        return variables[name]

    expanded = re.sub(r"\{([A-Za-z_][A-Za-z0-9_]*)\}", replace, value)
    if "\0" in expanded:
        raise PlanError("NUL character in argv or path")
    return expanded


def load_plan(path: Path, variables: Mapping[str, str], work: Path, repo: Path) -> list[Stage]:
    _check_platform()
    tokens = dict(variables)
    for name, value in tokens.items():
        if not isinstance(name, str) or not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", name):
            raise PlanError("variable name must be a named token")
        if name in ("REPO", "WORK"):
            raise PlanError(f"cannot override built-in variable: {name}")
        if not isinstance(value, str):
            raise PlanError(f"variable {name} must be a string")
    tokens.update(REPO=str(repo), WORK=str(work))
    try:
        payload = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise PlanError(f"cannot load plan: {error}") from error
    if not isinstance(payload, dict) or payload.get("schema") != PLAN_SCHEMA:
        raise PlanError(f"schema must be {PLAN_SCHEMA}")
    entries = payload.get("stages")
    if not isinstance(entries, list):
        raise PlanError("stages must be a list")
    if not entries:
        raise PlanError("empty stages")
    stages, seen = [], set()
    for entry in entries:
        if not isinstance(entry, dict):
            raise PlanError("stage must be an object")
        stage_id = entry.get("id")
        if not isinstance(stage_id, str) or not stage_id:
            raise PlanError("stage id must be a nonempty string")
        if stage_id in seen:
            raise PlanError(f"duplicate stage id: {stage_id}")
        seen.add(stage_id)
        argv = entry.get("argv")
        if not isinstance(argv, list):
            raise PlanError("argv must be a list")
        if not argv:
            raise PlanError("empty argv")
        expanded = []
        for argument in argv:
            if not isinstance(argument, str):
                raise PlanError("argv elements must be strings")
            argument = _expand(argument, tokens)
            if not argument:
                raise PlanError("empty argv element")
            expanded.append(argument)
        watch = None
        if "watch" in entry:
            if not isinstance(entry["watch"], str):
                raise PlanError("watch must be a string")
            watch = Path(_expand(entry["watch"], tokens))
        inputs = entry.get("inputs", [])
        if not isinstance(inputs, list) or any(not isinstance(item, str) for item in inputs):
            raise PlanError("inputs must be a list of strings")
        inputs = [Path(_expand(item, tokens)) for item in inputs]
        timeout = entry.get("timeout_s", 600.0)
        if isinstance(timeout, bool) or not isinstance(timeout, (int, float)):
            raise PlanError("timeout_s must be finite and positive")
        try:
            timeout = float(timeout)
        except OverflowError as error:
            raise PlanError("timeout_s must be finite and positive") from error
        if not math.isfinite(timeout) or timeout <= 0:
            raise PlanError("timeout_s must be finite and positive")
        stages.append(Stage(stage_id, expanded, watch, inputs, timeout))
    return stages


def _snapshot(watch: Path | None) -> dict[str, tuple[int, int]]:
    snapshot = {}
    if watch is None or watch.is_symlink():
        return snapshot

    def onerror(error: OSError) -> None:
        if not isinstance(error, FileNotFoundError):
            raise error

    for root, directories, filenames in os.walk(watch, followlinks=False, onerror=onerror):
        directory = Path(root)
        directories[:] = [name for name in directories if not (directory / name).is_symlink()]
        for name in filenames:
            path = directory / name
            info = path.lstat()
            if stat.S_ISREG(info.st_mode):
                snapshot[path.relative_to(watch).as_posix()] = (info.st_size, info.st_mtime_ns)
    return snapshot


def _wait4(pid: int):
    while True:
        try:
            return os.wait4(pid, 0)
        except InterruptedError:
            continue


def _signal(pid: int, number: int) -> None:
    try:
        os.kill(pid, number)
    except ProcessLookupError:
        pass


def _execute(stage: Stage) -> tuple[int, float, int, bool]:
    completed = threading.Event()
    timed_out = threading.Event()

    def watchdog() -> None:
        # The event makes both deadline and escalation waits cancellable.
        remaining = max(0.0, stage.timeout_s - (time.monotonic() - start))
        # Event.wait cannot accept arbitrarily large finite platform timeouts.
        while remaining > threading.TIMEOUT_MAX:
            if completed.wait(threading.TIMEOUT_MAX):
                return
            remaining = max(0.0, stage.timeout_s - (time.monotonic() - start))
        if not completed.wait(remaining):
            timed_out.set()
            _signal(child.pid, signal.SIGTERM)
            if not completed.wait(1.0):
                _signal(child.pid, signal.SIGKILL)

    guard = threading.Thread(target=watchdog, name="stage-profile-timeout", daemon=True)
    started = False
    start = time.monotonic()
    child = subprocess.Popen(stage.argv, shell=False)
    try:
        guard.start()
        started = True
        _, status, usage = _wait4(child.pid)
        stop = time.monotonic()
        completed.set()
        child.returncode = os.waitstatus_to_exitcode(status)
    except BaseException:
        completed.set()
        if started:
            guard.join()
        if child.returncode is None:
            _signal(child.pid, signal.SIGKILL)
            _, status, _ = _wait4(child.pid)
            child.returncode = os.waitstatus_to_exitcode(status)
        raise
    finally:
        completed.set()
        if started:
            guard.join()
    return child.returncode, stop - start, normalize_maxrss(usage.ru_maxrss, sys.platform), timed_out.is_set()


def _result(stage: Stage, status: str) -> dict:
    return {"id": stage.id, "status": status, "exit_code": None, "wall_s": 0,
            "peak_rss_bytes": 0, "bytes_in_declared": 0, "bytes_out": 0, "files_out": []}


def run_plan(stages: Sequence[Stage], keep_going: bool) -> dict:
    _check_platform()
    results = []
    failed = False
    for stage in stages:
        if failed and not keep_going:
            results.append(_result(stage, "skipped"))
            continue
        result = _result(stage, "input_missing")
        bytes_in = 0
        missing = False
        for path in stage.inputs:
            try:
                info = path.stat()
            except (FileNotFoundError, NotADirectoryError):
                missing = True
                continue
            if not stat.S_ISREG(info.st_mode):
                missing = True
            else:
                bytes_in += info.st_size
        if missing:
            failed = True
            results.append(result)
            continue
        if stage.watch is not None:
            stage.watch.mkdir(parents=True, exist_ok=True)
        before = _snapshot(stage.watch)
        exit_code, wall_s, rss, timeout = _execute(stage)
        after = _snapshot(stage.watch)
        files = sorted(name for name, info in after.items() if before.get(name) != info)
        status = "timeout" if timeout else ("ok" if exit_code == 0 else "failed")
        result.update(status=status, exit_code=None if timeout else exit_code,
                      wall_s=wall_s, peak_rss_bytes=rss, bytes_in_declared=bytes_in,
                      bytes_out=sum(after[name][0] for name in files), files_out=files)
        results.append(result)
        failed = failed or status != "ok"
    return {"schema": REPORT_SCHEMA, "platform": sys.platform,
            "python": sys.version.split()[0], "stages": results,
            "overall": "failed" if failed else "passed",
            "not_measured": ["bytes_read_actual", "gpu_memory", "page_cache_effects"]}


def _write_report(path: Path, report: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", dir=path.parent,
                                         prefix=f".{path.name}.", suffix=".tmp", delete=False) as stream:
            temporary = Path(stream.name)
            json.dump(report, stream, ensure_ascii=False, indent=2, allow_nan=False)
            stream.write("\n")
        os.replace(temporary, path)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--plan", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--work", type=Path)
    parser.add_argument("--var", action="append", default=[], metavar="NAME=VALUE")
    parser.add_argument("--keep-going", action="store_true")
    args = parser.parse_args(argv)
    try:
        variables = {}
        for assignment in args.var:
            name, separator, value = assignment.partition("=")
            if not separator:
                raise PlanError("variable assignment must be NAME=VALUE")
            variables[name] = value
        work = args.work
        if work is None:
            work = Path(tempfile.gettempdir()) / f"chipcae-stage-profile-{uuid.uuid4().hex}"
        stages = load_plan(args.plan, variables, work, Path(__file__).resolve().parents[2])
        work.mkdir(parents=True, exist_ok=args.work is not None)
        report = run_plan(stages, args.keep_going)
        _write_report(args.out, report)
    except PlanError as error:
        print(str(error), file=sys.stderr)
        return 2
    except OSError as error:
        print(str(error), file=sys.stderr)
        return 1
    return 0 if report["overall"] == "passed" else 1


if __name__ == "__main__":
    raise SystemExit(main())
