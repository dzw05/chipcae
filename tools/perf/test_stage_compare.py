"""Acceptance tests for non-gating comparisons of synthetic stage reports."""

from __future__ import annotations

import io
import json
import math
import os
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stderr
from pathlib import Path
from unittest import mock

from tools.perf.stage_compare import compare, load_report, main, render_markdown, summarize
from tools.perf.stage_profile import PLAN_SCHEMA, REPORT_SCHEMA, load_plan, run_plan


ROOT = Path(__file__).resolve().parents[2]
DERIVED_KEYS = (
    "wall_s_delta", "wall_s_ratio", "peak_rss_bytes_delta", "peak_rss_ratio",
    "bytes_out_delta",
)
SUMMARY_KEYS = {"runs", "wall_s_median", "peak_rss_bytes_max", "bytes_out"}
HEADINGS = (
    "阶段", "presence", "改前墙钟中位数", "改后墙钟中位数", "墙钟比",
    "改前峰值 RSS", "改后峰值 RSS", "峰值 RSS 比", "写出字节差",
)


def _stage(stage_id="only", *, wall=10.0, rss=1000, bytes_out=500):
    return {
        "id": stage_id, "status": "ok", "exit_code": 0, "wall_s": wall,
        "peak_rss_bytes": rss, "bytes_in_declared": 100, "bytes_out": bytes_out,
        "files_out": ["synthetic.bin"],
    }


def _report(*stages, platform="linux"):
    return {
        "schema": REPORT_SCHEMA, "platform": platform, "python": "3.11.0",
        "stages": list(stages), "overall": "passed", "not_measured": [],
    }


class _CompareFixture:
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.out = self.root / "json" / "compare.json"
        self.markdown = self.root / "markdown" / "compare.md"

    def _write_report(self, payload, name):
        path = self.root / name
        path.write_text(json.dumps(payload, ensure_ascii=False), encoding="utf-8")
        return path

    def _args(self, before, after, *, markdown=True):
        args = []
        for option, paths in (("--before", before), ("--after", after)):
            for path in paths:
                args.extend([option, str(path)])
        args.extend(["--out", str(self.out)])
        if markdown:
            args.extend(["--markdown", str(self.markdown)])
        return args

    def _cli(self, before, after, *, markdown=True):
        stderr = io.StringIO()
        with redirect_stderr(stderr):
            code = main(self._args(before, after, markdown=markdown))
        return code, stderr.getvalue()

    def _assert_close(self, actual, expected):
        self.assertTrue(
            math.isclose(actual, expected, rel_tol=5.5e-6, abs_tol=1e-10),
            f"{actual!r} != {expected!r} (rel=5.5e-6, abs=1e-10)",
        )

    def _assert_rejected(self, before, after, diagnostic, *, filename=None,
                         existing=False):
        sentinels = {self.out: b"existing JSON\x00\xff", self.markdown: b"existing MD\r\n"}
        if existing:
            for path, content in sentinels.items():
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(content)
        code, stderr = self._cli(before, after)
        self.assertEqual(code, 2, stderr)
        self.assertIn(diagnostic, stderr)
        if filename is not None:
            self.assertIn(str(filename), stderr)
        for path, content in sentinels.items():
            if existing:
                self.assertEqual(path.read_bytes(), content)
            else:
                self.assertFalse(path.exists())
                self.assertFalse(path.parent.exists())
        self.assertEqual(list(self.root.rglob("*.tmp")), [])

    def _assert_invalid_report(self, payload, diagnostic="invalid report"):
        invalid = self._write_report(payload, "invalid.json")
        valid = self._write_report(_report(_stage()), "valid.json")
        # Validation must cover both input sides, including inputs loaded last.
        for side in ("before", "after"):
            with self.subTest(side=side):
                before, after = ([invalid], [valid]) if side == "before" else ([valid], [invalid])
                self._assert_rejected(before, after, diagnostic, filename=invalid)


class TestStageCompare(_CompareFixture, unittest.TestCase):
    def test_single_pair_deltas(self):
        result = compare([_report(_stage())], [_report(_stage(wall=8.0, rss=800))])
        stage = result["stages"][0]
        self._assert_close(stage["wall_s_delta"], -2.0)
        self._assert_close(stage["wall_s_ratio"], 0.8)
        self.assertEqual(stage["peak_rss_bytes_delta"], -200)
        self._assert_close(stage["peak_rss_ratio"], 0.8)
        self.assertEqual(stage["bytes_out_delta"], 0)
        self.assertEqual(stage["presence"], "both")

    def test_median_odd_and_even(self):
        for samples, expected, runs in (([9, 11, 10], 10.0, 3), ([8, 10, 12, 14], 11.0, 4)):
            with self.subTest(samples=samples):
                summary = summarize([_report(_stage(wall=wall)) for wall in samples])["only"]
                self._assert_close(summary["wall_s_median"], expected)
                self.assertEqual(summary["runs"], runs)

    def test_peak_rss_uses_max(self):
        summary = summarize([_report(_stage(rss=rss)) for rss in (100, 300, 200)])["only"]
        self.assertEqual(summary["peak_rss_bytes_max"], 300)
        self.assertIs(type(summary["peak_rss_bytes_max"]), int)

    def test_zero_before_ratio_null(self):
        for after_wall, after_rss in ((8.0, 800), (0.0, 0)):
            with self.subTest(after_wall=after_wall, after_rss=after_rss):
                stage = compare(
                    [_report(_stage(wall=0.0, rss=0))],
                    [_report(_stage(wall=after_wall, rss=after_rss))],
                )["stages"][0]
                self.assertIsNone(stage["wall_s_ratio"])
                self.assertIsNone(stage["peak_rss_ratio"])
                self._assert_close(stage["wall_s_delta"], after_wall)
                self.assertEqual(stage["peak_rss_bytes_delta"], after_rss)

    def test_presence_and_order(self):
        stages = compare(
            [_report(_stage("a"), _stage("b"))],
            [_report(_stage("b"), _stage("c"))],
        )["stages"]
        self.assertEqual([stage["id"] for stage in stages], ["a", "b", "c"])
        self.assertEqual([stage["presence"] for stage in stages],
                         ["before_only", "both", "after_only"])
        self.assertIsNone(stages[0]["after"])
        self.assertIsNone(stages[2]["before"])
        self.assertIsNotNone(stages[0]["before"])
        self.assertIsNotNone(stages[2]["after"])
        for stage in (stages[0], stages[2]):
            for key in DERIVED_KEYS:
                self.assertIsNone(stage[key], (stage["id"], key))

    def test_repeated_membership_uses_first_appearance_and_sample_counts(self):
        before = [
            _report(_stage("z", wall=9), _stage("A", wall=2)),
            _report(_stage("a", wall=7), _stage("z", wall=11)),
        ]
        after = [
            _report(_stage("b"), _stage("z", wall=8)),
            _report(_stage("c"), _stage("b")),
        ]
        summary = summarize(before)
        self.assertEqual(list(summary), ["z", "A", "a"])
        self.assertEqual([summary[key]["runs"] for key in summary], [2, 1, 1])
        self._assert_close(summary["z"]["wall_s_median"], 10.0)
        result = compare(before, after)
        self.assertEqual([stage["id"] for stage in result["stages"]], ["z", "A", "a", "b", "c"])
        self.assertEqual((result["before_runs"], result["after_runs"]), (2, 2))
        self.assertEqual(result["stages"][0]["after"]["runs"], 1)
        self.assertEqual(result["stages"][3]["after"]["runs"], 2)

    def test_empty_stage_lists_accepted(self):
        self.assertEqual(summarize([_report()]), {})
        result = compare([_report()], [_report()])
        self.assertEqual(result["stages"], [])
        self.assertEqual((result["before_runs"], result["after_runs"]), (1, 1))
        stages = compare([_report()], [_report(_stage("new"))])["stages"]
        self.assertEqual(stages[0]["presence"], "after_only")

    def test_platform_warning(self):
        before = _report(_stage(), platform="linux")
        for platform, warnings in (("darwin", ["platform differs"]), ("linux", [])):
            with self.subTest(platform=platform):
                # Even large regressions are comparisons with exit 0, not gates.
                after = _report(_stage(wall=10000.0, rss=1000000), platform=platform)
                result = compare([before], [after])
                self.assertEqual(result["warnings"], warnings)
                self.assertEqual((result["before_platform"], result["after_platform"]),
                                 ("linux", platform))
                first = self._write_report(before, "before.json")
                second = self._write_report(after, "after.json")
                code, stderr = self._cli([first], [second])
                self.assertEqual(code, 0, stderr)
                published = json.loads(self.out.read_text(encoding="utf-8"))
                self.assertEqual(published["warnings"], warnings)
                self.assertEqual(published["gate"], "none")

    def test_output_schema_and_gate_none(self):
        result = compare(
            [_report(_stage("a"), _stage("b")), _report(_stage("b"))],
            [_report(_stage("b"), _stage("c"))],
        )
        self.assertEqual(set(result), {
            "schema", "before_runs", "after_runs", "before_platform", "after_platform",
            "stages", "warnings", "gate",
        })
        self.assertEqual(result["schema"], "chipcae.stage_compare/0.1")
        self.assertEqual(result["gate"], "none")
        self.assertEqual((result["before_runs"], result["after_runs"]), (2, 1))
        self.assertEqual(result["warnings"], [])
        for stage in result["stages"]:
            self.assertEqual(set(stage), {"id", "presence", "before", "after", *DERIVED_KEYS})
            for side in ("before", "after"):
                if stage[side] is not None:
                    self.assertEqual(set(stage[side]), SUMMARY_KEYS)
                    self.assertIs(type(stage[side]["runs"]), int)
        self.assertIsNone(result["stages"][0]["after"])
        self.assertIsNone(result["stages"][2]["before"])

    def test_large_integer_metrics_remain_exact(self):
        large = 2**60
        result = compare(
            [_report(_stage(rss=large + 1, bytes_out=large + 3))],
            [_report(_stage(rss=large + 4, bytes_out=large + 10))],
        )["stages"][0]
        for side, rss, size in (("before", large + 1, large + 3),
                                ("after", large + 4, large + 10)):
            self.assertEqual(result[side]["peak_rss_bytes_max"], rss)
            self.assertEqual(result[side]["bytes_out"], size)
            self.assertIs(type(result[side]["peak_rss_bytes_max"]), int)
            self.assertIs(type(result[side]["bytes_out"]), int)
        self.assertEqual(result["peak_rss_bytes_delta"], 3)
        self.assertEqual(result["bytes_out_delta"], 7)
        self.assertIs(type(result["peak_rss_bytes_delta"]), int)
        self.assertIs(type(result["bytes_out_delta"]), int)

    def test_load_report_utf8_and_additional_keys(self):
        payload = _report(_stage("阶段甲"))
        payload["extra"] = {"future": True}
        payload["stages"][0]["extra"] = "allowed"
        path = self._write_report(payload, "utf8.json")
        loaded = load_report(path)
        self.assertEqual(loaded, payload)
        result = compare([loaded], [loaded])
        self.assertNotIn("extra", result)
        self.assertNotIn("extra", result["stages"][0])
        self.assertEqual(set(summarize([loaded])["阶段甲"]), SUMMARY_KEYS)

    def test_markdown_written(self):
        before = self._write_report(_report(_stage("alpha"), _stage("beta")), "before.json")
        after = self._write_report(_report(_stage("beta"), _stage("gamma")), "after.json")
        code, stderr = self._cli([before], [after])
        self.assertEqual(code, 0, stderr)
        rendered = self.markdown.read_text(encoding="utf-8")
        for stage_id in ("alpha", "beta", "gamma"):
            self.assertIn(stage_id, rendered)
        header = next(line for line in rendered.splitlines() if "presence" in line)
        columns = [column.strip() for column in header.strip().strip("|").split("|")]
        self.assertEqual(len(columns), 9)
        for column, heading in zip(columns, HEADINGS):
            self.assertIn(heading, column)
        for index in (2, 3):
            self.assertRegex(columns[index], r"(?:\bs\b|秒)")
        for index in (5, 6, 8):
            self.assertRegex(columns[index], r"(?:\bbytes?\b|\bB\b|字节)")
        self.assertTrue(rendered.rstrip().endswith("本表只作前后对照，不是验收门"))
        result = json.loads(self.out.read_text(encoding="utf-8"))
        self.assertEqual(rendered, render_markdown(result))

    def test_markdown_escapes_ids_and_uses_consistent_null_marker(self):
        result = compare([_report(_stage("left|右", wall=0, rss=0))], [_report(_stage("after"))])
        rendered = render_markdown(result)
        self.assertTrue("left\\|右" in rendered or "left&#124;右" in rendered)
        rows = [line for line in rendered.splitlines() if "left" in line or "after" in line]
        self.assertEqual(len(rows), 2)
        columns = [row.replace(r"\|", "&#124;").strip().strip("|").split("|") for row in rows]
        self.assertTrue(all(len(row) == 9 for row in columns))
        # A one-sided row has nulls for the absent side, both ratios and byte delta.
        nulls = [columns[0][index].strip() for index in (3, 4, 6, 7, 8)]
        nulls += [columns[1][index].strip() for index in (2, 4, 5, 7, 8)]
        self.assertTrue(nulls[0])
        self.assertEqual(len(set(nulls)), 1)

    def test_cli_repeatable_inputs(self):
        before = [self._write_report(_report(_stage(wall=wall)), f"before-{index}.json")
                  for index, wall in enumerate((9, 11, 10))]
        after = [self._write_report(_report(_stage(wall=wall)), f"after-{index}.json")
                 for index, wall in enumerate((8, 10, 12, 14))]
        code, stderr = self._cli(before, after, markdown=False)
        self.assertEqual(code, 0, stderr)
        result = json.loads(self.out.read_text(encoding="utf-8"))
        self.assertEqual((result["before_runs"], result["after_runs"]), (3, 4))
        self._assert_close(result["stages"][0]["before"]["wall_s_median"], 10.0)
        self._assert_close(result["stages"][0]["after"]["wall_s_median"], 11.0)
        self.assertFalse(self.markdown.exists())

    def test_direct_script_execution(self):
        path = self._write_report(_report(_stage()), "report.json")
        completed = subprocess.run(
            [sys.executable, str(ROOT / "tools" / "perf" / "stage_compare.py"),
             *self._args([path], [path])],
            cwd=self.root, capture_output=True, text=True, timeout=30,
        )
        self.assertEqual(completed.returncode, 0, completed.stderr)
        result = json.loads(self.out.read_text(encoding="utf-8"))
        self.assertEqual(result["schema"], "chipcae.stage_compare/0.1")
        self.assertEqual(result["stages"][0]["presence"], "both")

    def test_bytes_out_repeat_mismatch(self):
        first = self._write_report(_report(_stage(bytes_out=500)), "first.json")
        second = self._write_report(_report(_stage(bytes_out=501)), "second.json")
        for side in ("before", "after"):
            with self.subTest(side=side):
                before, after = ([first, second], [first]) if side == "before" else ([first], [first, second])
                self._assert_rejected(before, after, "bytes_out")

    def test_atomic_write(self):
        path = self._write_report(_report(_stage()), "report.json")
        self.assertFalse(self.out.parent.exists())
        self.assertFalse(self.markdown.parent.exists())
        original_replace = os.replace
        replacements = []

        def observe_replace(source, destination):
            source, destination = Path(source), Path(destination)
            self.assertEqual(source.parent.resolve(), destination.parent.resolve())
            self.assertNotEqual(source, destination)
            self.assertTrue(source.is_file())
            replacements.append((source, destination))
            return original_replace(source, destination)

        with mock.patch("tools.perf.stage_compare.os.replace", side_effect=observe_replace):
            code, stderr = self._cli([path], [path])
        self.assertEqual(code, 0, stderr)
        self.assertEqual({destination for _, destination in replacements}, {self.out, self.markdown})
        result = json.loads(self.out.read_text(encoding="utf-8"))
        self.assertEqual(result["gate"], "none")
        self.assertEqual(result["stages"][0]["bytes_out_delta"], 0)
        self.assertEqual(self.markdown.read_text(encoding="utf-8"), render_markdown(result))
        self.assertEqual(list(self.root.rglob("*.tmp")), [])
        for source, _ in replacements:
            self.assertFalse(source.exists())

    def test_replace_failure_cleans_temp_and_preserves_destination(self):
        path = self._write_report(_report(_stage()), "report.json")
        original_replace = os.replace
        for affected in (self.out, self.markdown):
            with self.subTest(destination=affected.name):
                for destination in (self.out, self.markdown):
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    destination.write_bytes(b"existing artifact\x00\xff")
                attempted = []

                def fail_replace(source, destination):
                    source, destination = Path(source), Path(destination)
                    attempted.append(source)
                    self.assertEqual(source.parent.resolve(), destination.parent.resolve())
                    if destination == affected:
                        raise OSError("injected replacement failure")
                    return original_replace(source, destination)

                with mock.patch("tools.perf.stage_compare.os.replace", side_effect=fail_replace):
                    code, stderr = self._cli([path], [path])
                self.assertEqual(code, 1, stderr)
                self.assertIn("injected replacement failure", stderr)
                self.assertEqual(affected.read_bytes(), b"existing artifact\x00\xff")
                self.assertTrue(attempted)
                self.assertTrue(all(not source.exists() for source in attempted))
                self.assertEqual(list(self.root.rglob("*.tmp")), [])

    def test_roundtrip_with_stage_profile(self):
        plan = self.root / "plan.json"
        plan.write_text(json.dumps({
            "schema": PLAN_SCHEMA,
            "stages": [{"id": "noop", "argv": [sys.executable, "-c", "pass"]}],
        }), encoding="utf-8")
        paths = []
        for index in range(2):
            stages = load_plan(plan, {}, self.root / f"work-{index}", ROOT)
            report = run_plan(stages, keep_going=False)
            self.assertEqual(report["overall"], "passed")
            paths.append(self._write_report(report, f"real-{index}.json"))
        result = compare([load_report(paths[0])], [load_report(paths[1])])
        self.assertEqual(len(result["stages"]), 1)
        self.assertEqual(result["stages"][0]["id"], "noop")
        self.assertEqual(result["stages"][0]["presence"], "both")
        self.assertEqual(result["stages"][0]["bytes_out_delta"], 0)


class TestCompareValidation(_CompareFixture, unittest.TestCase):
    def test_missing_side_rejected(self):
        path = self._write_report(_report(_stage()), "valid.json")
        for before, after in (([], [path]), ([path], []), ([], [])):
            with self.subTest(before=before, after=after):
                self._assert_rejected(before, after, "missing")

    def test_missing_file_rejected(self):
        path = self._write_report(_report(_stage()), "valid.json")
        missing = self.root / "missing.json"
        for before, after in (([missing], [path]), ([path], [missing])):
            with self.subTest(before=before, after=after):
                self._assert_rejected(before, after, "missing", filename=missing)
        with self.assertRaisesRegex(ValueError, "missing") as caught:
            load_report(missing)
        self.assertIn(str(missing), str(caught.exception))

    def test_bad_schema_rejected(self):
        for schema in ("wrong/0.1", "chipcae.stage_profile/9.9", None, 1, True):
            with self.subTest(schema=schema):
                report = _report(_stage())
                report["schema"] = schema
                self._assert_invalid_report(report)

    def test_missing_key_rejected(self):
        for scope, keys in (
            ("report", ("schema", "platform", "python", "stages", "overall", "not_measured")),
            ("stage", ("id", "status", "exit_code", "wall_s", "peak_rss_bytes",
                       "bytes_in_declared", "bytes_out", "files_out")),
        ):
            for key in keys:
                with self.subTest(scope=scope, key=key):
                    report = _report(_stage())
                    target = report if scope == "report" else report["stages"][0]
                    del target[key]
                    self._assert_invalid_report(report)

    def test_duplicate_stage_id_rejected(self):
        self._assert_invalid_report(_report(_stage("same"), _stage("same")), "duplicate stage id")

    def test_stage_not_ok_rejected(self):
        for status in ("failed", "skipped", "timeout", "input_missing", "OK", ""):
            with self.subTest(status=status):
                stage = _stage()
                stage.update(status=status, exit_code=None)
                self._assert_invalid_report(_report(stage), "stage not ok")

    def test_overall_failed_rejected(self):
        for overall in ("failed", "skipped", "Passed", ""):
            with self.subTest(overall=overall):
                report = _report(_stage())
                report["overall"] = overall
                self._assert_invalid_report(report, "overall not passed")

    def test_platform_differs_within_side_rejected(self):
        linux = self._write_report(_report(_stage(), platform="linux"), "linux.json")
        darwin = self._write_report(_report(_stage(), platform="darwin"), "darwin.json")
        for before, after in (([linux, darwin], [linux]), ([linux], [linux, darwin])):
            with self.subTest(before=before, after=after):
                self._assert_rejected(before, after, "platform differs within side")

    def test_negative_or_nonfinite_rejected(self):
        for key in ("wall_s", "peak_rss_bytes", "bytes_in_declared", "bytes_out"):
            for value in (-1, float("nan"), float("inf"), -float("inf")):
                with self.subTest(key=key, value=value):
                    stage = _stage()
                    stage[key] = value
                    self._assert_invalid_report(_report(stage))

    def test_malformed_json_rejected(self):
        valid = self._write_report(_report(_stage()), "valid.json")
        for content in (b"{", b'{"schema":', b"not JSON", b"\xff"):
            with self.subTest(content=content):
                invalid = self.root / "malformed.json"
                invalid.write_bytes(content)
                self._assert_rejected([valid], [invalid], "invalid report", filename=invalid)

    def test_non_object_reports_and_stages_rejected(self):
        for payload in (None, [], "report", 3, True):
            with self.subTest(report=payload):
                self._assert_invalid_report(payload)
        for entry in (None, [], "stage", 3, True):
            with self.subTest(stage=entry):
                self._assert_invalid_report(_report(entry))

    def test_wrong_containers_and_strings_rejected(self):
        cases = (
            ("platform", None), ("platform", 1), ("platform", []),
            ("python", None), ("python", 3), ("python", {}),
            ("stages", None), ("stages", {}), ("stages", "only"),
            ("not_measured", None), ("not_measured", {}), ("not_measured", "rss"),
            ("not_measured", [1]), ("not_measured", [None]),
        )
        for key, value in cases:
            with self.subTest(key=key, value=value):
                report = _report(_stage())
                report[key] = value
                self._assert_invalid_report(report)
        for key, value in (
            ("id", ""), ("id", None), ("id", True), ("id", []),
            ("files_out", None), ("files_out", {}), ("files_out", "a.bin"),
            ("files_out", [1]), ("files_out", [None]),
        ):
            with self.subTest(key=key, value=value):
                stage = _stage()
                stage[key] = value
                self._assert_invalid_report(_report(stage))

    def test_status_and_overall_require_strings(self):
        for value in (None, True, 1, [], {}):
            for key in ("status", "overall"):
                with self.subTest(key=key, value=value):
                    report = _report(_stage())
                    target = report if key == "overall" else report["stages"][0]
                    target[key] = value
                    path = self._write_report(report, "invalid.json")
                    valid = self._write_report(_report(_stage()), "valid.json")
                    # A malformed type may be diagnosed by type or by status;
                    # both must reject the input and leave both outputs alone.
                    stderr = io.StringIO()
                    with redirect_stderr(stderr):
                        code = main(self._args([valid], [path]))
                    self.assertEqual(code, 2, stderr.getvalue())
                    self.assertIn(str(path), stderr.getvalue())
                    status_message = "overall not passed" if key == "overall" else "stage not ok"
                    self.assertTrue(any(message in stderr.getvalue() for message in
                                        ("invalid report", status_message)))
                    self.assertFalse(self.out.exists())
                    self.assertFalse(self.markdown.exists())

    def test_boolean_string_null_and_fractional_metrics_rejected(self):
        for key in ("wall_s", "peak_rss_bytes", "bytes_in_declared", "bytes_out", "exit_code"):
            values = [True, False, "1", None, [], {}]
            if key != "wall_s":
                values += [1.5, 1.0]
            for value in values:
                with self.subTest(key=key, value=value):
                    stage = _stage()
                    stage[key] = value
                    self._assert_invalid_report(_report(stage))

    def test_invalid_input_preserves_existing_outputs(self):
        valid = self._write_report(_report(_stage()), "valid.json")
        bad_schema = _report(_stage())
        bad_schema["schema"] = "wrong"
        failed = _report(_stage())
        failed["overall"] = "failed"
        for payload, diagnostic in (
            (bad_schema, "invalid report"),
            (_report(_stage("same"), _stage("same")), "duplicate stage id"),
            (failed, "overall not passed"),
            (_report(_stage(wall=float("nan"))), "invalid report"),
        ):
            with self.subTest(diagnostic=diagnostic, payload=payload):
                invalid = self._write_report(payload, "invalid.json")
                self._assert_rejected([valid], [valid, invalid], diagnostic,
                                      filename=invalid, existing=True)
        self._assert_rejected([], [valid], "missing", existing=True)
        self._assert_rejected([valid], [self.root / "absent.json"], "missing", existing=True)
        mismatch = self._write_report(_report(_stage(bytes_out=501)), "mismatch.json")
        self._assert_rejected([valid, mismatch], [valid], "bytes_out", existing=True)

    def test_direct_calls_validate_reports(self):
        valid = _report(_stage())
        for invalid in (None, [], {"schema": REPORT_SCHEMA}, _report(_stage(wall=True)),
                        _report(_stage("same"), _stage("same"))):
            with self.subTest(invalid=invalid):
                with self.assertRaises(ValueError) as caught:
                    summarize([invalid])
                self.assertIn("report", str(caught.exception))
                for side in ("before", "after"):
                    with self.subTest(side=side):
                        before, after = ([invalid], [valid]) if side == "before" else ([valid], [invalid])
                        with self.assertRaises(ValueError) as caught:
                            compare(before, after)
                        self.assertIn(side, str(caught.exception))
                        self.assertIn("report", str(caught.exception))

    def test_direct_calls_reject_empty_sides_and_mixed_platforms(self):
        valid = _report(_stage())
        mixed = [valid, _report(_stage(), platform="darwin")]
        with self.assertRaises(ValueError):
            summarize([])
        with self.assertRaisesRegex(ValueError, "platform differs within side"):
            summarize(mixed)
        for before, after in (([], [valid]), ([valid], []), ([], []),
                              (mixed, [valid]), ([valid], mixed)):
            with self.subTest(before=before, after=after):
                with self.assertRaises(ValueError):
                    compare(before, after)

    def test_direct_calls_reject_bytes_out_mismatch(self):
        reports = [_report(_stage(bytes_out=500)), _report(_stage(bytes_out=501))]
        with self.assertRaisesRegex(ValueError, "bytes_out"):
            summarize(reports)
        with self.assertRaisesRegex(ValueError, "bytes_out"):
            compare(reports, [reports[0]])
        with self.assertRaisesRegex(ValueError, "bytes_out"):
            compare([reports[0]], reports)

    def test_load_report_validates_instead_of_only_parsing(self):
        payload = _report(_stage(wall=-1))
        path = self._write_report(payload, "invalid.json")
        with self.assertRaisesRegex(ValueError, "invalid report") as caught:
            load_report(path)
        self.assertIn(str(path), str(caught.exception))

    def test_unrepresentable_ratios_rejected_before_publication(self):
        before = self._write_report(_report(_stage(wall=1e-308)), "tiny.json")
        after = self._write_report(_report(_stage(wall=1e308)), "huge.json")
        self._assert_rejected([before], [after], "invalid report")
        self._assert_rejected([before], [after], "invalid report", existing=True)

    def test_destination_collision_rejected(self):
        path = self._write_report(_report(_stage()), "valid.json")
        # Lexically different destinations can still name the same artifact.
        for markdown in (self.out, self.out.parent / "unused" / ".." / self.out.name):
            with self.subTest(markdown=markdown):
                self.markdown = markdown
                self._assert_rejected([path], [path], "invalid")


if __name__ == "__main__":
    unittest.main()
