"""Compare repeated stage_profile reports without applying performance gates."""

from __future__ import annotations

import argparse
import json
import math
import os
import sys
import tempfile
from collections.abc import Sequence
from pathlib import Path

if __package__:
    from .stage_profile import REPORT_SCHEMA
else:
    from stage_profile import REPORT_SCHEMA


class ReportError(ValueError):
    """Invalid input; comparison and validation never publish artifacts."""


def _invalid(context: str, detail: str) -> ReportError:
    return ReportError(f"{context}: invalid report: {detail}")


def _required(value: object, keys: Sequence[str], context: str) -> None:
    if not isinstance(value, dict):
        raise _invalid(context, "expected an object")
    for key in keys:
        if key not in value:
            raise _invalid(context, f"missing {key}")


def _string_list(value: object) -> bool:
    return isinstance(value, list) and all(isinstance(item, str) for item in value)


def _finite(value: int | float, context: str) -> None:
    try:
        finite = math.isfinite(value)
    except OverflowError:
        finite = False
    if not finite:
        raise _invalid(context, "unrepresentable or nonfinite wall time/derived value")


def _validate_report(report: dict, context: str) -> None:
    _required(report, ("schema", "platform", "python", "stages", "overall", "not_measured"),
              context)
    if report["schema"] != REPORT_SCHEMA:
        raise _invalid(context, f"schema must be {REPORT_SCHEMA}")
    for key in ("platform", "python", "overall"):
        if not isinstance(report[key], str):
            raise _invalid(context, f"{key} must be a string")
    if report["overall"] != "passed":
        raise ReportError(f"{context}: overall not passed")
    if not _string_list(report["not_measured"]):
        raise _invalid(context, "not_measured must be a string list")
    if not isinstance(report["stages"], list):
        raise _invalid(context, "stages must be a list")
    seen = set()
    for index, stage in enumerate(report["stages"]):
        location = f"{context}, stage[{index}]"
        _required(stage, ("id", "status", "exit_code", "wall_s", "peak_rss_bytes",
                          "bytes_in_declared", "bytes_out", "files_out"), location)
        stage_id = stage["id"]
        if not isinstance(stage_id, str) or not stage_id:
            raise _invalid(location, "id must be a nonempty string")
        if stage_id in seen:
            raise ReportError(f"{context}: duplicate stage id: {stage_id!r}")
        seen.add(stage_id)
        location = f"{location} {stage_id!r}"
        if not isinstance(stage["status"], str):
            raise _invalid(location, "status must be a string")
        if stage["status"] != "ok":
            raise ReportError(f"{location}: stage not ok")
        if type(stage["exit_code"]) is not int:
            raise _invalid(location, "exit_code must be an integer")
        wall = stage["wall_s"]
        if type(wall) not in (int, float) or wall < 0:
            raise _invalid(location, "wall_s must be a finite nonnegative number")
        _finite(wall, location)
        for key in ("peak_rss_bytes", "bytes_in_declared", "bytes_out"):
            if type(stage[key]) is not int or stage[key] < 0:
                raise _invalid(location, f"{key} must be a nonnegative integer")
        if not _string_list(stage["files_out"]):
            raise _invalid(location, "files_out must be a string list")


def load_report(path: Path) -> dict:
    """Read a UTF-8 profiler report, rejecting malformed or unsuccessful runs."""
    try:
        report = json.loads(path.read_text(encoding="utf-8"))
    except (FileNotFoundError, NotADirectoryError) as error:
        raise ReportError(f"{path}: missing report: {error}") from error
    except (OSError, ValueError) as error:
        raise _invalid(str(path), str(error)) from error
    _validate_report(report, str(path))
    return report


def _median(samples: list[float]) -> float:
    ordered = sorted(samples)
    middle = len(ordered) // 2
    if len(ordered) % 2:
        return ordered[middle]
    low, high = ordered[middle - 1:middle + 1]
    # All samples are nonnegative; avoid overflowing the sum of two large times.
    return low + (high - low) / 2


def _summarize(reports: Sequence[dict], side: str) -> dict[str, dict]:
    if not isinstance(reports, Sequence) or isinstance(reports, (str, bytes)):
        raise _invalid(side, "reports must be a sequence")
    if not reports:
        raise ReportError(f"{side}: missing reports")
    samples = {}
    for index, report in enumerate(reports):
        context = f"{side} report[{index}]"
        _validate_report(report, context)
        if report["platform"] != reports[0]["platform"]:
            raise ReportError(f"{context}: platform differs within side")
        for stage in report["stages"]:
            stage_id = stage["id"]
            if stage_id not in samples:
                samples[stage_id] = []
            elif stage["bytes_out"] != samples[stage_id][0]["bytes_out"]:
                raise _invalid(context, f"stage {stage_id!r}: bytes_out mismatch")
            samples[stage_id].append(stage)
    return {
        stage_id: {
            "runs": len(stages),
            "wall_s_median": _median([float(stage["wall_s"]) for stage in stages]),
            "peak_rss_bytes_max": max(stage["peak_rss_bytes"] for stage in stages),
            "bytes_out": stages[0]["bytes_out"],
        }
        for stage_id, stages in samples.items()
    }


def summarize(reports: Sequence[dict]) -> dict[str, dict]:
    """Aggregate each stage's samples in first-appearance order within one side."""
    return _summarize(reports, "summary")


def _ratio(after: int | float, before: int | float, context: str) -> float | None:
    if before == 0:
        return None
    try:
        ratio = after / before
    except OverflowError as error:
        raise _invalid(context, "unrepresentable ratio") from error
    _finite(ratio, context)
    return ratio


def compare(before: Sequence[dict], after: Sequence[dict]) -> dict:
    """Return after-minus-before deltas and after/before ratios, without gates."""
    first = _summarize(before, "before")
    second = _summarize(after, "after")
    stages = []
    for stage_id in dict.fromkeys([*first, *second]):
        left, right = first.get(stage_id), second.get(stage_id)
        stage = {
            "id": stage_id,
            "presence": "both" if left is not None and right is not None else (
                "before_only" if left is not None else "after_only"),
            "before": left,
            "after": right,
            "wall_s_delta": None,
            "wall_s_ratio": None,
            "peak_rss_bytes_delta": None,
            "peak_rss_ratio": None,
            "bytes_out_delta": None,
        }
        if left is not None and right is not None:
            context = f"comparison stage {stage_id!r}"
            stage.update(
                wall_s_delta=right["wall_s_median"] - left["wall_s_median"],
                wall_s_ratio=_ratio(right["wall_s_median"], left["wall_s_median"], context),
                peak_rss_bytes_delta=right["peak_rss_bytes_max"] - left["peak_rss_bytes_max"],
                peak_rss_ratio=_ratio(right["peak_rss_bytes_max"], left["peak_rss_bytes_max"],
                                      context),
                bytes_out_delta=right["bytes_out"] - left["bytes_out"],
            )
            _finite(stage["wall_s_delta"], context)
        stages.append(stage)
    return {
        "schema": "chipcae.stage_compare/0.1",
        "before_runs": len(before),
        "after_runs": len(after),
        "before_platform": before[0]["platform"],
        "after_platform": after[0]["platform"],
        "stages": stages,
        "warnings": [] if before[0]["platform"] == after[0]["platform"] else ["platform differs"],
        "gate": "none",
    }


def _cell(value: object) -> str:
    if value is None:
        return "—"
    if isinstance(value, float):
        return format(value, ".8g")
    # Escape HTML and Markdown metacharacters, preserving table rows and columns.
    escaped = str(value).replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")
    for character in "\\|`*_[]":
        escaped = escaped.replace(character, f"&#{ord(character)};")
    return escaped.replace("\r\n", "<br>").replace("\r", "<br>").replace("\n", "<br>")


def render_markdown(result: dict) -> str:
    """Render the nine-column comparison table; missing values use an em dash."""
    lines = [
        "| 阶段 | presence | 改前墙钟中位数 (s) | 改后墙钟中位数 (s) | 墙钟比 | "
        "改前峰值 RSS (bytes) | 改后峰值 RSS (bytes) | 峰值 RSS 比 | 写出字节差 (bytes) |",
        "| --- | --- | --- | --- | --- | --- | --- | --- | --- |",
    ]
    for stage in result["stages"]:
        before, after = stage["before"], stage["after"]
        cells = [
            stage["id"], stage["presence"],
            before["wall_s_median"] if before is not None else None,
            after["wall_s_median"] if after is not None else None,
            stage["wall_s_ratio"],
            before["peak_rss_bytes_max"] if before is not None else None,
            after["peak_rss_bytes_max"] if after is not None else None,
            stage["peak_rss_ratio"], stage["bytes_out_delta"],
        ]
        lines.append("| " + " | ".join(_cell(value) for value in cells) + " |")
    return "\n".join([*lines, "", "本表只作前后对照，不是验收门", ""])


def _atomic_write(path: Path, content: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(mode="wb", dir=path.parent, prefix=f".{path.name}.",
                                         suffix=".tmp", delete=False) as stream:
            temporary = Path(stream.name)
            stream.write(content)
        os.replace(temporary, path)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--before", type=Path, action="append", default=[])
    parser.add_argument("--after", type=Path, action="append", default=[])
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--markdown", type=Path)
    args = parser.parse_args(argv)
    try:
        if not args.before or not args.after:
            raise ReportError("missing --before or --after reports")
        if args.markdown is not None and (
            args.out.resolve() == args.markdown.resolve()
            or (args.out.exists() and args.markdown.exists()
                and args.out.samefile(args.markdown))
        ):
            raise ReportError("invalid output destinations: JSON and Markdown name the same file")
        result = compare([load_report(path) for path in args.before],
                         [load_report(path) for path in args.after])
        # Fully render and encode both artifacts before any filesystem mutations.
        encoded_json = (json.dumps(result, ensure_ascii=False, indent=2, allow_nan=False)
                        + "\n").encode("utf-8")
        encoded_markdown = render_markdown(result).encode("utf-8")
    except ValueError as error:
        print(f"invalid report/input: {error}", file=sys.stderr)
        return 2
    except OSError as error:
        print(str(error), file=sys.stderr)
        return 1
    try:
        _atomic_write(args.out, encoded_json)
        if args.markdown is not None:
            _atomic_write(args.markdown, encoded_markdown)
    except OSError as error:
        print(str(error), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
