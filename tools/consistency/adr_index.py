"""Check the first ADR index table against the immediate ADR Markdown files.

The --json report, including its schema field (chipcae.adr_index/0.1), is an
internal diagnostic format, not a public contract. The version suffix identifies
the current layout; it does not imply semantic versioning or backward
compatibility. Fields and their meaning may change without compatibility
guarantees; consumers should use the checker from the same repository revision.
"""

from __future__ import annotations

import argparse
from collections.abc import Sequence
from dataclasses import asdict, dataclass
from itertools import zip_longest
import json
from pathlib import Path
import re
import sys


@dataclass(frozen=True)
class IndexRow:
    number: str
    file: str | None
    title: str
    status: str


@dataclass(frozen=True)
class AdrFile:
    number: str
    name: str
    status: str | None


@dataclass(frozen=True)
class Finding:
    code: str
    number: str
    detail: str


def _cells(line: str) -> list[str]:
    if not line.startswith("|") or not line.rstrip().endswith("|"):
        raise ValueError("invalid index table row")
    cells = [cell.strip() for cell in line.strip()[1:-1].split("|")]
    if len(cells) != 3:
        raise ValueError("index table row must have three cells")
    return cells


def parse_readme(text: str) -> list[IndexRow]:
    """Read only the first index table, retaining row order and duplicates."""
    lines = iter(text.splitlines())
    for line in lines:
        if line.strip() == "| 编号 | 标题 | 状态 |":
            break
    else:
        raise ValueError("index table not found")

    separator = _cells(next(lines, "").strip())
    if not all(re.fullmatch(r":?-{3,}:?", cell) for cell in separator):
        raise ValueError("invalid index table separator")

    rows = []
    for line in lines:
        if not line.startswith("|"):
            break
        number, title, status = _cells(line)
        target = None
        link = re.fullmatch(r"\[([^\]]+)\]\(([^)]+)\)", number)
        if link:
            number, target = (value.strip() for value in link.groups())
            target = target.removeprefix("./")
        if not re.fullmatch(r"ADR-[0-9]+", number):
            raise ValueError(f"invalid index number: {number}")
        rows.append(IndexRow(number, target, title, status))
    return rows


def _title_number(text: str) -> str | None:
    for line in text.splitlines():
        if re.match(r"^#\s+", line):
            match = re.match(r"^#\s+(ADR-[0-9]+)(?=\s|[:：]|$)", line)
            return match.group(1) if match else None
    return None


def _scan_adrs(adr_dir: Path) -> list[tuple[AdrFile, str | None]]:
    if not adr_dir.is_dir():
        raise FileNotFoundError(f"missing ADR directory: {adr_dir}")
    scanned = []
    for path in sorted(adr_dir.glob("ADR-*.md")):
        if not path.is_file():
            continue
        text = path.read_text(encoding="utf-8")
        # Keep malformed number tokens verbatim; never pad or convert to int.
        number = "ADR-" + path.stem[4:].split("-", 1)[0]
        status = None
        for line in text.splitlines():
            if line.startswith("- 状态："):
                status = line[len("- 状态："):].strip()
                break
        scanned.append((AdrFile(number, path.name, status), _title_number(text)))
    return scanned


def read_adr_files(adr_dir: Path) -> list[AdrFile]:
    """Read immediate ADR files in filename order, including malformed names."""
    return [adr for adr, _ in _scan_adrs(adr_dir)]


def _report(
    adr_dir: Path,
) -> tuple[list[AdrFile], list[Finding], list[dict[str, str | None]]]:
    if not adr_dir.is_dir():
        raise FileNotFoundError(f"missing ADR directory: {adr_dir}")
    readme = adr_dir / "README.md"
    if not readme.is_file():
        raise FileNotFoundError(f"missing README.md: {readme}")
    rows = parse_readme(readme.read_text(encoding="utf-8"))
    scanned = _scan_adrs(adr_dir)
    files = [adr for adr, _ in scanned]
    file_groups: dict[str, list[AdrFile]] = {}
    row_groups: dict[str, list[tuple[int, IndexRow]]] = {}
    findings = []
    for adr, title_number in scanned:
        file_groups.setdefault(adr.number, []).append(adr)
        if not re.fullmatch(r"ADR-[0-9]{4}-[a-z0-9-]+\.md", adr.name):
            findings.append(Finding("bad_filename", adr.number, adr.name))
        if title_number != adr.number:
            findings.append(Finding(
                "number_mismatch", adr.number,
                f"{adr.name}: title number {title_number or 'missing or unparseable'}",
            ))
    for position, row in enumerate(rows, 1):
        row_groups.setdefault(row.number, []).append((position, row))

    statuses = []
    for number in sorted(file_groups.keys() | row_groups.keys()):
        matching_files = file_groups.get(number, [])
        matching_rows = row_groups.get(number, [])
        names = [adr.name for adr in matching_files]
        if not matching_rows:
            findings.append(Finding("missing_in_index", number, ", ".join(names)))
        if not matching_files:
            findings.append(Finding("missing_file", number, "no matching ADR file"))
        if len(matching_files) > 1:
            findings.append(Finding("duplicate_number", number, "files: " + ", ".join(names)))
        if len(matching_rows) > 1:
            positions = ", ".join(str(position) for position, _ in matching_rows)
            findings.append(Finding("duplicate_number", number, "index rows: " + positions))
        for position, row in matching_rows:
            if matching_files and row.file is not None and row.file not in names:
                findings.append(Finding(
                    "link_mismatch", number,
                    f"index row {position}: {row.file} != {', '.join(names)}",
                ))

        # Pair occurrences by filename order and index row order for display only.
        # Retain extras with a null counterpart; statuses never affect findings.
        for adr, row in zip_longest(matching_files, [row for _, row in matching_rows]):
            statuses.append({
                "number": number,
                "file_status": adr.status if adr is not None else None,
                "index_status": row.status if row is not None else None,
            })
    findings.sort(key=lambda item: (item.code, item.number, item.detail))
    return files, findings, statuses


def check(adr_dir: Path) -> list[Finding]:
    """Return independent findings sorted by code, number, then detail."""
    return _report(adr_dir)[1]


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--adr-dir", type=Path,
        default=Path(__file__).resolve().parents[2] / "docs" / "adr",
    )
    parser.add_argument("--json", type=Path)
    args = parser.parse_args(argv)
    try:
        files, findings, statuses = _report(args.adr_dir)
        if args.json is not None:
            report = {
                "schema": "chipcae.adr_index/0.1",
                "adr_count": len(files),
                "findings": [asdict(finding) for finding in findings],
                "statuses": statuses,
            }
            args.json.write_text(
                json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8",
            )
    except (OSError, ValueError) as exc:
        print(f"adr-index input error: {exc}", file=sys.stderr)
        return 2
    if findings:
        for finding in findings:
            print(f"{finding.code} {finding.number} {finding.detail}")
        return 1
    print(f"adr-index-ok {len(files)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
