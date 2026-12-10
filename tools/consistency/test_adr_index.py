"""Acceptance tests for the ADR index checker, using synthetic documents."""

from __future__ import annotations

import contextlib
import io
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

from tools.consistency.adr_index import check, main, parse_readme, read_adr_files


ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "tools" / "consistency" / "adr_index.py"
HEADER = "| 编号 | 标题 | 状态 |\n| --- | --- | --- |\n"


class AdrIndexTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.adr_dir = self.root / "docs" / "adr"
        self.adr_dir.mkdir(parents=True)
        self.write_index()

    def write_index(self, *rows):
        """Rows are (number, optional link, title, status)."""
        lines = [HEADER]
        for number, target, title, status in rows:
            cell = f"[{number}]({target})" if target is not None else number
            lines.append(f"| {cell} | {title} | {status} |\n")
        (self.adr_dir / "README.md").write_text("".join(lines), encoding="utf-8")

    def write_adr(self, name, title, status="已接受"):
        text = title + "\n\n"
        if status is not None:
            text += f"- 状态：{status}\n"
        (self.adr_dir / name).write_text(text, encoding="utf-8")

    def run_cli(self, *args, adr_dir=None, use_default=False):
        command = [sys.executable, str(SCRIPT)]
        if not use_default:
            command.extend(["--adr-dir", str(adr_dir or self.adr_dir)])
        return subprocess.run(
            command + list(args),
            cwd=ROOT if use_default else self.root,
            capture_output=True,
            encoding="utf-8",
            check=False,
        )

    def assert_findings(self, expected):
        findings = check(self.adr_dir)
        self.assertEqual([(item.code, item.number) for item in findings], expected)
        for item in findings:
            self.assertIsInstance(item.detail, str)
            self.assertTrue(item.detail.strip())
            self.assertNotIn("\n", item.detail)
        return findings

    def read_report(self, path, count):
        report = json.loads(path.read_text(encoding="utf-8"))
        self.assertEqual(set(report), {"schema", "adr_count", "findings", "statuses"})
        self.assertEqual(report["schema"], "chipcae.adr_index/0.1")
        self.assertEqual(report["adr_count"], count)
        for finding in report["findings"]:
            self.assertEqual(set(finding), {"code", "number", "detail"})
        for status in report["statuses"]:
            self.assertEqual(set(status), {"number", "file_status", "index_status"})
        return report

    def test_repo_adr_index_consistent(self):
        self.assertEqual(check(ROOT / "docs" / "adr"), [])

    def test_repo_cli_default_directory(self):
        result = self.run_cli(use_default=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "adr-index-ok 9\n")
        self.assertEqual(result.stderr, "")

    def test_parse_readme_preserves_fields_order_and_duplicate_rows(self):
        text = (
            "# ADR\n\n  | 编号 | 标题 | 状态 |  \n| --- | --- | --- |\n"
            "| [ADR-0002](./ADR-0002-b.md) |  第二项  | 提议中  |\n"
            "| ADR-0001 | 第一项 | 已接受 |\n"
            "| ADR-0001 | 重复项 | 待审 |\n"
        )
        rows = parse_readme(text)
        self.assertEqual(
            [(row.number, row.file, row.title, row.status) for row in rows],
            [
                ("ADR-0002", "ADR-0002-b.md", "第二项", "提议中"),
                ("ADR-0001", None, "第一项", "已接受"),
                ("ADR-0001", None, "重复项", "待审"),
            ],
        )

    def test_parse_readme_stops_at_first_non_table_line(self):
        for boundary in ("\n", "  \t\n", "表格之后的说明\n"):
            with self.subTest(boundary=repr(boundary)):
                text = (
                    HEADER + "| ADR-0001 | 第一项 | 已接受 |\n" + boundary
                    + "| ADR-0099 | 不属于索引 | 待补 |\n\n"
                    + "| 仓库 ADR | 架构草案编号/来源 | 状态 |\n"
                    + "| --- | --- | --- |\n"
                    + "| ADR-0098 | D98 | 待补 |\n\n"
                    + HEADER + "| ADR-0097 | 第二张同名表 | 待补 |\n"
                )
                self.assertEqual([row.number for row in parse_readme(text)], ["ADR-0001"])

    def test_parse_readme_missing_header(self):
        with self.assertRaisesRegex(ValueError, "^index table not found$"):
            parse_readme("| 仓库 ADR | 架构草案编号/来源 | 状态 |\n")

    def test_empty_table_parses_without_rows(self):
        self.assertEqual(parse_readme(HEADER), [])

    def test_read_adr_files_sorted_and_ignores_other_names_and_subdirectories(self):
        self.write_adr("ADR-0002-b.md", "# ADR-0002：第二项", "  提议中  ")
        self.write_adr("ADR-0001-a.md", "# ADR-0001: 第一项", None)
        with (self.adr_dir / "ADR-0002-b.md").open("a", encoding="utf-8") as stream:
            stream.write("- 状态：第二个状态不采用\n")
        for name in ("PENDING-SOURCES.md", "notes.md", "adr-0003-c.md", "ADR-0004-d.txt"):
            (self.adr_dir / name).write_text("不属于 ADR 文件\n", encoding="utf-8")
        nested = self.adr_dir / "nested"
        nested.mkdir()
        (nested / "ADR-0006-nested.md").write_text("# ADR-0006\n", encoding="utf-8")
        (self.adr_dir / "ADR-0007-directory.md").mkdir()
        files = read_adr_files(self.adr_dir)
        self.assertEqual(
            [(item.number, item.name, item.status) for item in files],
            [("ADR-0001", "ADR-0001-a.md", None), ("ADR-0002", "ADR-0002-b.md", "提议中")],
        )

    def test_missing_in_index(self):
        self.write_adr("ADR-0010-x.md", "# ADR-0010: 合成决策")
        self.assert_findings([("missing_in_index", "ADR-0010")])

    def test_missing_file(self):
        self.write_index(("ADR-0011", "ADR-0011-x.md", "合成决策", "提议中"))
        self.assert_findings([("missing_file", "ADR-0011")])

    def test_link_mismatch(self):
        self.write_adr("ADR-0001-a.md", "# ADR-0001: 合成决策")
        for target in ("wrong.md", "ADR-0001-A.md", "subdir/ADR-0001-a.md"):
            with self.subTest(target=target):
                self.write_index(("ADR-0001", target, "合成决策", "已接受"))
                self.assert_findings([("link_mismatch", "ADR-0001")])

    def test_link_dot_prefix_is_removed(self):
        self.write_adr("ADR-0001-a.md", "# ADR-0001")
        self.write_index(("ADR-0001", "./ADR-0001-a.md", "合成决策", "已接受"))
        self.assert_findings([])

    def test_plain_text_number(self):
        self.write_index(("ADR-0001", None, "合成决策", "已接受"))
        rows = parse_readme((self.adr_dir / "README.md").read_text(encoding="utf-8"))
        self.assertIsNone(rows[0].file)
        self.write_adr("ADR-0001-a.md", "# ADR-0001")
        self.assert_findings([])
        (self.adr_dir / "ADR-0001-a.md").unlink()
        self.assert_findings([("missing_file", "ADR-0001")])

    def test_number_mismatch(self):
        self.write_adr("ADR-0003-a.md", "# ADR-0004")
        self.write_index(("ADR-0003", "ADR-0003-a.md", "合成决策", "已接受"))
        self.assert_findings([("number_mismatch", "ADR-0003")])

    def test_title_accepts_existing_colons(self):
        self.write_index(("ADR-0003", None, "合成决策", "已接受"))
        for title in ("# ADR-0003: 合成决策", "# ADR-0003：合成决策", "# ADR-0003"):
            with self.subTest(title=title):
                self.write_adr("ADR-0003-a.md", title)
                self.assert_findings([])

    def test_missing_or_unparseable_title_number(self):
        self.write_index(("ADR-0003", None, "合成决策", "已接受"))
        for title in ("", "# 没有编号", "# ADR-xxxx: 无法解析", "# ADR-0004\n# ADR-0003"):
            with self.subTest(title=title):
                self.write_adr("ADR-0003-a.md", title)
                self.assert_findings([("number_mismatch", "ADR-0003")])

    def test_duplicate_number(self):
        self.write_adr("ADR-0005-b.md", "# ADR-0005")
        self.write_adr("ADR-0005-a.md", "# ADR-0005")
        self.write_index(("ADR-0005", None, "合成决策", "已接受"))
        findings = self.assert_findings([("duplicate_number", "ADR-0005")])
        self.assertIn("ADR-0005-a.md", findings[0].detail)
        self.assertIn("ADR-0005-b.md", findings[0].detail)

    def test_duplicate_index_rows(self):
        self.write_adr("ADR-0005-a.md", "# ADR-0005")
        self.write_index(
            ("ADR-0005", "ADR-0005-a.md", "合成决策", "已接受"),
            ("ADR-0005", "ADR-0005-a.md", "重复项", "待审"),
        )
        findings = self.assert_findings([("duplicate_number", "ADR-0005")])
        self.assertRegex(findings[0].detail, r"(?i)index|索引")

    def test_duplicate_files_link_uses_membership_for_each_row(self):
        self.write_adr("ADR-0005-b.md", "# ADR-0005")
        self.write_adr("ADR-0005-a.md", "# ADR-0005")
        self.write_index(
            ("ADR-0005", "ADR-0005-b.md", "第一项", "已接受"),
            ("ADR-0005", "wrong.md", "第二项", "已接受"),
        )
        self.assert_findings([
            ("duplicate_number", "ADR-0005"),
            ("duplicate_number", "ADR-0005"),
            ("link_mismatch", "ADR-0005"),
        ])
        first = [(item.code, item.number, item.detail) for item in check(self.adr_dir)]
        self.assertEqual(
            [(item.code, item.number, item.detail) for item in check(self.adr_dir)], first
        )

    def test_bad_filename(self):
        self.write_adr("ADR-12-x.md", "# ADR-12")
        self.write_adr("ADR-0012-X.md", "# ADR-0012")
        self.write_index(
            ("ADR-12", None, "短编号", "已接受"),
            ("ADR-0012", None, "大写名称", "已接受"),
        )
        self.assert_findings([("bad_filename", "ADR-0012"), ("bad_filename", "ADR-12")])
        files = read_adr_files(self.adr_dir)
        self.assertEqual(
            [(item.number, item.name) for item in files],
            [("ADR-0012", "ADR-0012-X.md"), ("ADR-12", "ADR-12-x.md")],
        )
        output = self.root / "bad-names.json"
        result = self.run_cli("--json", str(output))
        self.assertEqual(result.returncode, 1, result.stderr)
        self.read_report(output, 2)

    def test_malformed_number_is_never_padded(self):
        self.write_adr("ADR-12-x.md", "# ADR-12")
        self.write_index(("ADR-0012", None, "四位编号", "已接受"))
        self.assert_findings([
            ("bad_filename", "ADR-12"),
            ("missing_file", "ADR-0012"),
            ("missing_in_index", "ADR-12"),
        ])

    def test_status_not_compared(self):
        self.write_adr("ADR-0002-a.md", "# ADR-0002", "文件状态：网格全部自研，已定")
        self.write_index(("ADR-0002", "ADR-0002-a.md", "合成决策", "索引状态：自研已定"))
        self.assert_findings([])
        output = self.root / "statuses.json"
        result = self.run_cli("--json", str(output))
        self.assertEqual(result.returncode, 0, result.stderr)
        report = self.read_report(output, 1)
        self.assertEqual(report["findings"], [])
        self.assertEqual(report["statuses"], [{
            "number": "ADR-0002",
            "file_status": "文件状态：网格全部自研，已定",
            "index_status": "索引状态：自研已定",
        }])

    def test_missing_status_is_null(self):
        self.write_adr("ADR-0001-a.md", "# ADR-0001", None)
        self.write_index(("ADR-0001", None, "合成决策", "已接受"))
        self.assert_findings([])
        output = self.root / "no-status.json"
        result = self.run_cli("--json", str(output))
        self.assertEqual(result.returncode, 0, result.stderr)
        report = self.read_report(output, 1)
        self.assertEqual(report["findings"], [])
        self.assertEqual(report["statuses"], [{
            "number": "ADR-0001", "file_status": None, "index_status": "已接受",
        }])

    def test_json_preserves_duplicate_status_occurrences(self):
        self.write_adr("ADR-0005-b.md", "# ADR-0005", "文件乙")
        self.write_adr("ADR-0005-a.md", "# ADR-0005", "文件甲")
        self.write_index(
            ("ADR-0005", None, "第一项", "索引甲"),
            ("ADR-0005", None, "第二项", "索引乙"),
        )
        output = self.root / "duplicates.json"
        result = self.run_cli("--json", str(output))
        self.assertEqual(result.returncode, 1, result.stderr)
        report = self.read_report(output, 2)
        self.assertEqual(
            [(item["code"], item["number"]) for item in report["findings"]],
            [("duplicate_number", "ADR-0005"), ("duplicate_number", "ADR-0005")],
        )
        self.assertEqual({item["number"] for item in report["statuses"]}, {"ADR-0005"})
        self.assertEqual(
            {item["file_status"] for item in report["statuses"] if item["file_status"] is not None},
            {"文件甲", "文件乙"},
        )
        self.assertEqual(
            {
                item["index_status"]
                for item in report["statuses"]
                if item["index_status"] is not None
            },
            {"索引甲", "索引乙"},
        )
        again = self.run_cli("--json", str(output))
        self.assertEqual(again.returncode, 1, again.stderr)
        self.assertEqual(json.loads(output.read_text(encoding="utf-8")), report)

    def test_exit_codes(self):
        clean = self.run_cli()
        self.assertEqual(clean.returncode, 0, clean.stderr)
        self.assertEqual(clean.stdout, "adr-index-ok 0\n")
        self.assertEqual(clean.stderr, "")
        self.write_index(("ADR-0011", None, "合成决策", "提议中"))
        broken = self.run_cli()
        self.assertEqual(broken.returncode, 1, broken.stderr)
        self.assertRegex(broken.stdout, r"^missing_file ADR-0011 [^\n]+\n$")
        self.assertEqual(broken.stderr, "")
        absent = self.run_cli(adr_dir=self.root / "missing")
        self.assertEqual(absent.returncode, 2)
        self.assertIn("missing", absent.stderr)
        self.assertEqual(absent.stdout, "")

    def test_main_explicit_arguments(self):
        stdout, stderr = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
            code = main(["--adr-dir", str(self.adr_dir)])
        self.assertEqual(code, 0)
        self.assertEqual(stdout.getvalue(), "adr-index-ok 0\n")
        self.assertEqual(stderr.getvalue(), "")

    def test_empty_directory_nonempty_index(self):
        self.write_index(
            ("ADR-0011", None, "第一项", "待审"),
            ("ADR-0010", "ADR-0010-x.md", "第二项", "待审"),
        )
        self.assert_findings([("missing_file", "ADR-0010"), ("missing_file", "ADR-0011")])
        result = self.run_cli()
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertEqual(
            [line.split(maxsplit=2)[:2] for line in result.stdout.splitlines()],
            [["missing_file", "ADR-0010"], ["missing_file", "ADR-0011"]],
        )

    def test_missing_inputs_exit_two_without_creating_json(self):
        for missing in ("directory", "readme", "header"):
            with self.subTest(missing=missing):
                directory = self.root / missing
                if missing != "directory":
                    directory.mkdir()
                if missing == "header":
                    (directory / "README.md").write_text("# 无索引表\n", encoding="utf-8")
                output = self.root / f"{missing}.json"
                result = self.run_cli("--json", str(output), adr_dir=directory)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(result.stdout, "")
                expected = "index table not found" if missing == "header" else "missing"
                self.assertIn(expected, result.stderr)
                self.assertFalse(output.exists())

    def test_malformed_table_structure_exit_two(self):
        for text in (
            "| 编号 | 标题 | 状态 |\n",
            "| 编号 | 标题 | 状态 |\n| not a separator | 标题 | 状态 |\n",
            HEADER + "| ADR-0001 | 缺少状态列 |\n",
        ):
            with self.subTest(text=text):
                (self.adr_dir / "README.md").write_text(text, encoding="utf-8")
                result = self.run_cli()
                self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
                self.assertEqual(result.stdout, "")
                self.assertTrue(result.stderr.strip())

    def test_json_schema(self):
        output = self.root / "report.json"
        clean = self.run_cli("--json", str(output))
        self.assertEqual(clean.returncode, 0, clean.stderr)
        self.assertEqual(clean.stdout, "adr-index-ok 0\n")
        report = self.read_report(output, 0)
        self.assertEqual(report["findings"], [])
        self.assertEqual(report["statuses"], [])
        self.write_adr("ADR-0010-x.md", "# ADR-0010", "文件独有状态")
        self.write_index(("ADR-0011", None, "缺失文件", "索引独有状态"))
        broken = self.run_cli("--json", str(output))
        self.assertEqual(broken.returncode, 1, broken.stderr)
        self.assertEqual(broken.stderr, "")
        report = self.read_report(output, 1)
        self.assertEqual(
            [(item["code"], item["number"]) for item in report["findings"]],
            [("missing_file", "ADR-0011"), ("missing_in_index", "ADR-0010")],
        )
        self.assertCountEqual(report["statuses"], [
            {"number": "ADR-0010", "file_status": "文件独有状态", "index_status": None},
            {"number": "ADR-0011", "file_status": None, "index_status": "索引独有状态"},
        ])
        self.assertEqual(
            broken.stdout,
            "".join(
                f"{item['code']} {item['number']} {item['detail']}\n"
                for item in report["findings"]
            ),
        )
        self.assertEqual(
            report["findings"],
            [
                {"code": item.code, "number": item.number, "detail": item.detail}
                for item in check(self.adr_dir)
            ],
        )

    def test_combined_defects_complete_and_sorted(self):
        self.write_adr("ADR-0005-b.md", "# ADR-0005")
        self.write_adr("ADR-0005-a.md", "# ADR-0006")
        self.write_adr("ADR-0003-a.md", "# ADR-0004")
        self.write_adr("ADR-12-x.md", "# ADR-0012")
        self.write_index(
            ("ADR-0005", None, "第一项", "已接受"),
            ("ADR-0005", None, "重复项", "提议中"),
            ("ADR-0003", "wrong.md", "链接错误", "已接受"),
            ("ADR-0011", None, "缺失文件", "待补"),
        )
        expected = [
            ("bad_filename", "ADR-12"),
            ("duplicate_number", "ADR-0005"),
            ("duplicate_number", "ADR-0005"),
            ("link_mismatch", "ADR-0003"),
            ("missing_file", "ADR-0011"),
            ("missing_in_index", "ADR-12"),
            ("number_mismatch", "ADR-0003"),
            ("number_mismatch", "ADR-0005"),
            ("number_mismatch", "ADR-12"),
        ]
        self.assert_findings(expected)
        self.assertEqual(expected, sorted(expected))
        result = self.run_cli()
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertEqual(result.stderr, "")
        self.assertEqual(
            [tuple(line.split(maxsplit=2)[:2]) for line in result.stdout.splitlines()], expected
        )


class PendingSourcesTest(unittest.TestCase):
    def test_pending_sources_lists_five(self):
        path = ROOT / "docs" / "adr" / "PENDING-SOURCES.md"
        self.assertTrue(path.is_file(), "the five pending source entries have not been registered")
        text = path.read_text(encoding="utf-8")
        numbers = list(re.finditer(r"ADR-001[0-4]\b", text))
        self.assertEqual(
            [match.group() for match in numbers],
            ["ADR-0010", "ADR-0011", "ADR-0012", "ADR-0013", "ADR-0014"],
        )
        # Accept prose or tables; each entry must keep its evidence and status
        # with its suggested ADR, without prescribing a Markdown layout.
        blocks = re.split(r"\n\s*\n", text)
        topics = [
            ("几何修复",),
            ("切割几何",),
            ("VEM", "稳定化", "迹连接", "工程适用"),
            ("温度插值", "CTE"),
            ("去刚体", "最小二乘"),
        ]
        entries = set()
        for number, words in zip(numbers, topics):
            candidates = [block for block in blocks if number.group() in block]
            self.assertEqual(len(candidates), 1)
            block = candidates[0]
            if block.lstrip().startswith("|"):
                block = next(line for line in block.splitlines() if number.group() in line)
            entries.add(block)
            with self.subTest(number=number.group()):
                self.assertIn("待补", block)
                self.assertRegex(block, "出处|来源|证据|推导|证明|文献|依据")
                for word in words:
                    self.assertIn(word, block)
        self.assertEqual(
            sum(len(re.findall(r"(?<!\w)待补(?!\w)", entry)) for entry in entries), 5
        )
        positions = [text.index(words[0]) for words in topics]
        self.assertEqual(positions, sorted(positions))


if __name__ == "__main__":
    unittest.main()
