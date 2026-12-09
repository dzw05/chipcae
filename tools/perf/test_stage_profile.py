"""Acceptance tests for the standalone, standard-library stage profiler."""

from __future__ import annotations

import copy
import io
import json
import os
import signal
import sys
import tempfile
import textwrap
import threading
import time
import unittest
from contextlib import redirect_stderr
from dataclasses import fields, is_dataclass
from pathlib import Path
from unittest import mock

from tools.perf.stage_profile import (
    PLAN_SCHEMA, REPORT_SCHEMA, PlanError, Stage, load_plan, main, normalize_maxrss, run_plan,
)


ROOT = Path(__file__).resolve().parents[2]


def _command(source, *args):
    source = textwrap.dedent(source)
    # Keep synthetic-child syntax errors distinct from failures in the profiler.
    compile(source, "<stage-profile-test-child>", "exec")
    return [sys.executable, "-c", source, *(str(arg) for arg in args)]


class _PlanFixture:
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.plan = self.root / "plan.json"
        self.work = self.root / "work"
        self.watch = self.root / "watch"
        self.out = self.root / "reports" / "report.json"
        self.sentinel = self.root / "started"

    def _write_plan(self, stages, **overrides):
        payload = {"schema": PLAN_SCHEMA, "stages": stages}
        payload.update(overrides)
        self.plan.write_text(json.dumps(payload), encoding="utf-8")
        return self.plan

    def _stage(self, source="pass", *, id="only", watch=None, inputs=(), timeout_s=600.0,
               args=()):
        return Stage(id=id, argv=_command(source, *args), watch=watch,
                     inputs=list(inputs), timeout_s=timeout_s)

    def _cli(self, *extra, explicit_work=True):
        args = ["--plan", str(self.plan), "--out", str(self.out)]
        if explicit_work:
            args.extend(["--work", str(self.work)])
        return main([*args, *extra])

    def _read_report(self):
        return json.loads(self.out.read_text(encoding="utf-8"))


class TestStageProfile(_PlanFixture, unittest.TestCase):
    def test_normalize_maxrss_units(self):
        self.assertEqual(normalize_maxrss(2048, "linux"), 2097152)
        self.assertEqual(normalize_maxrss(2048, "linux-test"), 2097152)
        self.assertEqual(normalize_maxrss(2097152, "darwin"), 2097152)
        with self.assertRaises(ValueError):
            normalize_maxrss(1, "win32")

    def test_wall_and_order(self):
        stages = [
            self._stage("""
                import sys, time
                from pathlib import Path
                time.sleep(0.2)
                Path(sys.argv[1]).write_text('a')
                """, id="a", args=(self.sentinel,)),
            self._stage("""
                import sys, time
                from pathlib import Path
                path = Path(sys.argv[1])
                assert path.read_text() == 'a'
                time.sleep(0.2)
                path.write_text('ab')
                """, id="b", args=(self.sentinel,)),
        ]
        report = run_plan(stages, keep_going=False)
        self.assertEqual([stage["id"] for stage in report["stages"]], ["a", "b"])
        self.assertEqual(report["overall"], "passed")
        self.assertEqual(self.sentinel.read_text(), "ab")
        for stage in report["stages"]:
            self.assertEqual(stage["status"], "ok")
            self.assertEqual(stage["exit_code"], 0)
            self.assertGreaterEqual(stage["wall_s"], 0.18)
            self.assertLess(stage["wall_s"], 5.0)

    def test_bytes_out_exact(self):
        self.watch.mkdir()
        (self.watch / "old.bin").write_bytes(b"o" * 500)
        stage = self._stage("""
            import sys
            from pathlib import Path
            watch = Path(sys.argv[1])
            (watch / 'sub').mkdir()
            (watch / 'x.bin').write_bytes(b'x' * 1000)
            (watch / 'sub' / 'y.bin').write_bytes(b'y' * 2048)
            (watch / 'empty.bin').touch()
            """, watch=self.watch, args=(self.watch,))
        result = run_plan([stage], keep_going=False)["stages"][0]
        self.assertEqual(result["status"], "ok")
        self.assertEqual(result["bytes_out"], 3048)
        self.assertEqual(result["files_out"], ["empty.bin", "sub/y.bin", "x.bin"])

    def test_bytes_out_resized_file_counts(self):
        self.watch.mkdir()
        target = self.watch / "r.bin"
        target.write_bytes(b"r" * 100)
        stage = self._stage("""
            import sys
            from pathlib import Path
            Path(sys.argv[1]).write_bytes(b'r' * 300)
            """, watch=self.watch, args=(target,))
        result = run_plan([stage], keep_going=False)["stages"][0]
        self.assertEqual(result["bytes_out"], 300)
        self.assertEqual(result["files_out"], ["r.bin"])

    def test_bytes_in_declared(self):
        first, second = self.root / "first.bin", self.root / "second.bin"
        first.write_bytes(b"a" * 111)
        second.write_bytes(b"b" * 222)
        report = run_plan([self._stage(inputs=(first, second))], keep_going=False)
        self.assertEqual(report["stages"][0]["status"], "ok")
        self.assertEqual(report["stages"][0]["bytes_in_declared"], 333)

    def test_input_missing_not_run(self):
        directory = self.root / "directory-input"
        directory.mkdir()
        for path in (self.root / "missing.bin", directory):
            with self.subTest(input=path.name):
                stage = self._stage("""
                    import sys
                    from pathlib import Path
                    Path(sys.argv[1]).touch()
                    """, inputs=(path,), args=(self.sentinel,))
                with mock.patch("subprocess.Popen") as popen:
                    report = run_plan([stage], keep_going=False)
                self.assertEqual(report["stages"][0]["status"], "input_missing")
                self.assertIsNone(report["stages"][0]["exit_code"])
                self.assertEqual(report["overall"], "failed")
                self.assertFalse(self.sentinel.exists())
                popen.assert_not_called()

    def test_peak_rss_lower_bound(self):
        stage = self._stage("""
            memory = bytearray(64 * 1024 * 1024)
            for offset in range(0, len(memory), 4096):
                memory[offset] = 1
            """)
        result = run_plan([stage], keep_going=False)["stages"][0]
        self.assertEqual(result["status"], "ok")
        self.assertIs(type(result["peak_rss_bytes"]), int)
        self.assertGreaterEqual(result["peak_rss_bytes"], 0.9 * 64 * 1024**2)
        self.assertLess(result["peak_rss_bytes"], 4 * 1024**3)

    def _failure_plan(self):
        later_input = self.root / "later-input.bin"
        later_input.write_bytes(b"i" * 111)
        self._write_plan([
            {"id": "fails", "argv": _command("import sys; sys.exit(3)")},
            {"id": "later", "inputs": [str(later_input)], "argv": _command("""
                import sys
                from pathlib import Path
                Path(sys.argv[1]).touch()
                """, self.sentinel)},
        ])
        return load_plan(self.plan, {}, self.work, ROOT)

    def test_failure_skips_rest(self):
        report = run_plan(self._failure_plan(), keep_going=False)
        self.assertEqual(report["overall"], "failed")
        first, second = report["stages"]
        self.assertEqual((first["status"], first["exit_code"]), ("failed", 3))
        self.assertEqual(second, {
            "id": "later", "status": "skipped", "exit_code": None, "wall_s": 0,
            "peak_rss_bytes": 0, "bytes_in_declared": 0, "bytes_out": 0, "files_out": [],
        })
        self.assertFalse(self.sentinel.exists())
        self.assertEqual(self._cli(), 1)
        self.assertEqual(self._read_report()["overall"], "failed")
        self.assertEqual(self._read_report()["stages"][1], second)
        self.assertFalse(self.sentinel.exists())

    def test_keep_going_runs_rest(self):
        report = run_plan(self._failure_plan(), keep_going=True)
        self.assertEqual(report["overall"], "failed")
        self.assertEqual(report["stages"][0]["status"], "failed")
        self.assertEqual(report["stages"][0]["exit_code"], 3)
        self.assertEqual(report["stages"][1]["status"], "ok")
        self.assertEqual(report["stages"][1]["exit_code"], 0)
        self.assertEqual(report["stages"][1]["bytes_in_declared"], 111)
        self.assertTrue(self.sentinel.is_file())
        self.sentinel.unlink()
        self.assertEqual(self._cli("--keep-going"), 1)
        self.assertEqual(self._read_report()["overall"], "failed")
        self.assertEqual(self._read_report()["stages"][1]["status"], "ok")
        self.assertTrue(self.sentinel.is_file())

    def _assert_timeout_reaped(self, ignore_term):
        source = """
            import os, signal, sys, time
            from pathlib import Path
            if sys.argv[2] == 'ignore':
                signal.signal(signal.SIGTERM, signal.SIG_IGN)
            Path(sys.argv[1]).write_text(str(os.getpid()))
            time.sleep(30)
            """
        stage = self._stage(source, timeout_s=0.5,
                            args=(self.sentinel, "ignore" if ignore_term else "default"))
        start = time.monotonic()
        try:
            report = run_plan([stage], keep_going=False)
            elapsed = time.monotonic() - start
            self.assertEqual(report["stages"][0]["status"], "timeout")
            self.assertIsNone(report["stages"][0]["exit_code"])
            self.assertEqual(report["overall"], "failed")
            self.assertLess(elapsed, 10.0)
            self.assertTrue(self.sentinel.is_file())
            pid = int(self.sentinel.read_text())
            with self.assertRaises(ProcessLookupError):
                os.kill(pid, 0)
        finally:
            # Clean up a broken implementation's child without hiding a failed assertion.
            if self.sentinel.exists():
                pid = int(self.sentinel.read_text())
                try:
                    os.kill(pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                try:
                    os.waitpid(pid, 0)
                except ChildProcessError:
                    pass

    def test_timeout_killed(self):
        self._assert_timeout_reaped(ignore_term=False)

    def test_timeout_sigkill_escalation(self):
        self._assert_timeout_reaped(ignore_term=True)

    def test_report_schema_and_not_measured(self):
        report = run_plan([self._stage()], keep_going=False)
        self.assertEqual(set(report), {
            "schema", "platform", "python", "stages", "overall", "not_measured",
        })
        self.assertEqual(report["schema"], REPORT_SCHEMA)
        self.assertEqual(report["platform"], sys.platform)
        self.assertEqual(report["python"], sys.version.split()[0])
        self.assertEqual(report["overall"], "passed")
        self.assertEqual(report["not_measured"], [
            "bytes_read_actual", "gpu_memory", "page_cache_effects",
        ])
        self.assertEqual(len(report["stages"]), 1)
        self.assertEqual(set(report["stages"][0]), {
            "id", "status", "exit_code", "wall_s", "peak_rss_bytes",
            "bytes_in_declared", "bytes_out", "files_out",
        })

    def test_cli_uses_shared_schema_constants(self):
        plan_schema = "test.stage_plan/next"
        report_schema = "test.stage_profile/next"
        stages = [{"id": "one", "argv": _command("pass")}]
        self._write_plan(stages, schema=plan_schema)
        with mock.patch.multiple("tools.perf.stage_profile",
                                 PLAN_SCHEMA=plan_schema, REPORT_SCHEMA=report_schema):
            with redirect_stderr(io.StringIO()) as stderr:
                self.assertEqual(self._cli(), 0, stderr.getvalue())
            self.assertEqual(self._read_report()["schema"], report_schema)
            self._write_plan(stages)
            with redirect_stderr(io.StringIO()) as stderr:
                self.assertEqual(self._cli(), 2)
            self.assertIn(f"schema must be {plan_schema}", stderr.getvalue())

    def test_deterministic_fields_repeat(self):
        self.watch.mkdir()
        source = self.root / "input.bin"
        source.write_bytes(b"i" * 111)
        stage = self._stage("""
            import os, sys
            from pathlib import Path
            path = Path(sys.argv[1])
            previous = path.stat().st_mtime_ns if path.exists() else 0
            path.write_bytes(b'x' * 37)
            stamp = max(previous, path.stat().st_mtime_ns) + 2_000_000_000
            os.utime(path, ns=(stamp, stamp))
            """, watch=self.watch, inputs=(source,), args=(self.watch / "same.bin",))
        first = run_plan([stage], keep_going=False)["stages"][0]
        second = run_plan([stage], keep_going=False)["stages"][0]
        expected = {"status": "ok", "exit_code": 0, "bytes_in_declared": 111,
                    "bytes_out": 37, "files_out": ["same.bin"]}
        for key, value in expected.items():
            with self.subTest(field=key):
                self.assertEqual(first[key], value)
                self.assertEqual(second[key], first[key])

    def test_atomic_report_write(self):
        self._write_plan([{"id": "one", "argv": _command("pass")}])
        self.assertFalse(self.out.parent.exists())
        replace = os.replace

        def check_replace(source, destination):
            self.assertEqual(Path(source).parent, self.out.parent)
            self.assertEqual(Path(destination), self.out)
            self.assertEqual(json.loads(Path(source).read_text())["overall"], "passed")
            replace(source, destination)

        with mock.patch("os.replace", side_effect=check_replace) as replacement:
            self.assertEqual(self._cli(), 0)
        replacement.assert_called_once()
        self.assertEqual(self._read_report()["schema"], REPORT_SCHEMA)
        self.assertEqual(list(self.out.parent.iterdir()), [self.out])
        self.assertEqual(list(self.out.parent.glob("*.tmp")), [])

    def test_atomic_report_replace_failure_preserves_existing(self):
        self._write_plan([{"id": "one", "argv": _command("pass")}])
        self.out.parent.mkdir()
        original = b'{"previous": "intact"}\n'
        self.out.write_bytes(original)

        def fail_replace(source, destination):
            self.assertEqual(Path(source).parent, self.out.parent)
            self.assertEqual(Path(destination), self.out)
            self.assertEqual(json.loads(Path(source).read_text())["overall"], "passed")
            raise OSError("synthetic replacement failure")

        with mock.patch("os.replace", side_effect=fail_replace) as replacement:
            with redirect_stderr(io.StringIO()):
                try:
                    result = self._cli()
                except OSError:
                    pass
                else:
                    self.assertNotEqual(result, 0)
        replacement.assert_called_once()
        self.assertEqual(self.out.read_bytes(), original)
        self.assertEqual(list(self.out.parent.iterdir()), [self.out])

    def test_omitted_watch_inputs_and_default_timeout(self):
        self._write_plan([{"id": "bare", "argv": _command("pass")}])
        stages = load_plan(self.plan, {}, self.work, ROOT)
        self.assertTrue(is_dataclass(stages[0]))
        self.assertEqual([field.name for field in fields(stages[0])],
                         ["id", "argv", "watch", "inputs", "timeout_s"])
        self.assertIsNone(stages[0].watch)
        self.assertEqual(stages[0].inputs, [])
        self.assertEqual(stages[0].timeout_s, 600.0)
        self.assertFalse(self.work.exists())
        result = run_plan(stages, keep_going=False)["stages"][0]
        self.assertEqual(result["status"], "ok")
        self.assertEqual(result["bytes_in_declared"], 0)
        self.assertEqual(result["bytes_out"], 0)
        self.assertEqual(result["files_out"], [])

    def test_missing_watch_created_only_when_stage_starts(self):
        first_watch, later_watch = self.work / "first", self.work / "later"
        self._write_plan([
            {"id": "first", "watch": str(first_watch), "argv": _command("""
                import sys
                from pathlib import Path
                assert Path(sys.argv[1]).is_dir()
                assert not Path(sys.argv[2]).exists()
                (Path(sys.argv[1]) / 'a.bin').write_bytes(b'a' * 7)
                """, first_watch, later_watch)},
            {"id": "later", "watch": str(later_watch), "argv": _command("""
                import sys
                from pathlib import Path
                assert Path(sys.argv[1]).is_dir()
                (Path(sys.argv[1]) / 'b.bin').write_bytes(b'b' * 9)
                """, later_watch)},
        ])
        load_plan(self.plan, {}, self.work, ROOT)
        self.assertFalse(self.work.exists())
        self.assertEqual(self._cli(), 0)
        report = self._read_report()
        self.assertEqual(report["overall"], "passed")
        self.assertEqual([row["bytes_out"] for row in report["stages"]], [7, 9])

    def test_snapshot_same_size_mtime_change_and_deletion(self):
        self.watch.mkdir()
        (self.watch / "same.bin").write_bytes(b"a" * 100)
        (self.watch / "deleted.bin").write_bytes(b"d" * 700)
        stage = self._stage("""
            import os, sys
            from pathlib import Path
            watch = Path(sys.argv[1])
            path = watch / 'same.bin'
            old = path.stat()
            path.write_bytes(b'b' * 100)
            os.utime(path, ns=(old.st_atime_ns, old.st_mtime_ns + 2_000_000_000))
            (watch / 'deleted.bin').unlink()
            """, watch=self.watch, args=(self.watch,))
        result = run_plan([stage], keep_going=False)["stages"][0]
        self.assertEqual(result["status"], "ok")
        self.assertEqual(result["bytes_out"], 100)
        self.assertEqual(result["files_out"], ["same.bin"])

    def test_snapshot_symlinks_excluded_and_paths_sorted_as_strings(self):
        self.watch.mkdir()
        outside = self.root / "outside"
        outside.mkdir()
        (outside / "target.bin").write_bytes(b"t" * 600)
        (self.watch / "linked-file").symlink_to(outside / "target.bin")
        (self.watch / "linked-dir").symlink_to(outside, target_is_directory=True)
        stage = self._stage("""
            import sys
            from pathlib import Path
            watch, outside = map(Path, sys.argv[1:])
            (outside / 'target.bin').write_bytes(b't' * 900)
            (outside / 'new.bin').write_bytes(b'n' * 800)
            (watch / 'new-link').symlink_to(outside / 'new.bin')
            (watch / 'a').mkdir()
            (watch / 'a' / 'z.bin').write_bytes(b'z' * 5)
            (watch / 'a.txt').write_bytes(b'a' * 3)
            (watch / 'Z.bin').write_bytes(b'Z' * 2)
            """, watch=self.watch, args=(self.watch, outside))
        result = run_plan([stage], keep_going=False)["stages"][0]
        self.assertEqual(result["status"], "ok")
        self.assertEqual(result["bytes_out"], 10)
        self.assertEqual(result["files_out"], ["Z.bin", "a.txt", "a/z.bin"])

    def test_named_placeholders_preserve_python_braces(self):
        source = "import sys; assert {'key': 3}['key'] == 3; assert sys.argv[1] == 'value'"
        self._write_plan([{"id": "braces", "argv": _command(source, "{TOKEN}")}])
        stages = load_plan(self.plan, {"TOKEN": "value"}, self.work, ROOT)
        self.assertEqual(stages[0].argv, _command(source, "value"))
        self.assertEqual(run_plan(stages, keep_going=False)["overall"], "passed")

    def test_cli_variable_preserves_spaces_and_equals(self):
        self._write_plan([{"id": "variable", "argv": _command("""
            import sys
            from pathlib import Path
            Path(sys.argv[1]).write_text(sys.argv[2])
            """, self.sentinel, "{TEXT}")}])
        self.assertEqual(self._cli("--var", "TEXT= a=b=c "), 0)
        self.assertEqual(self.sentinel.read_text(), " a=b=c ")

    def test_wait4_interruption_and_exclusive_reaping(self):
        wait4 = os.wait4
        interrupted = False

        def retry_once(pid, options):
            nonlocal interrupted
            self.assertEqual(options, 0)
            if not interrupted:
                interrupted = True
                raise InterruptedError()
            return wait4(pid, options)

        # These methods may reap the child, stealing wait4's per-child rusage.
        with mock.patch("os.wait4", side_effect=retry_once), \
                mock.patch("subprocess.Popen.poll", side_effect=AssertionError("poll used")), \
                mock.patch("subprocess.Popen.wait", side_effect=AssertionError("wait used")), \
                mock.patch("subprocess.Popen.terminate", side_effect=AssertionError("terminate used")), \
                mock.patch("subprocess.Popen.kill", side_effect=AssertionError("kill used")):
            self._assert_timeout_reaped(ignore_term=True)

    def test_watchdog_setup_failure_leaves_no_child(self):
        import subprocess

        popen = subprocess.Popen
        thread_type = threading.Thread
        for phase in ("construct", "start"):
            with self.subTest(phase=phase):
                children = []

                def capture(*args, **kwargs):
                    child = popen(*args, **kwargs)
                    children.append(child)
                    return child

                def setup(*args, **kwargs):
                    if phase == "construct":
                        raise RuntimeError("synthetic thread setup failure")
                    guard = thread_type(*args, **kwargs)
                    guard.start = mock.Mock(side_effect=RuntimeError("synthetic thread setup failure"))
                    return guard

                try:
                    with mock.patch("subprocess.Popen", side_effect=capture), \
                            mock.patch("threading.Thread", side_effect=setup):
                        with self.assertRaisesRegex(RuntimeError, "synthetic thread setup failure"):
                            run_plan([self._stage("import time; time.sleep(30)")], False)
                    for child in children:
                        with self.assertRaises(ProcessLookupError):
                            os.kill(child.pid, 0)
                finally:
                    for child in children:
                        try:
                            os.kill(child.pid, signal.SIGKILL)
                        except ProcessLookupError:
                            pass
                        try:
                            _, status, _ = os.wait4(child.pid, 0)
                        except ChildProcessError:
                            pass
                        else:
                            child.returncode = os.waitstatus_to_exitcode(status)

    def test_spawn_and_stat_errors_leave_previous_report(self):
        self.out.parent.mkdir()
        original = b'{"previous": "intact"}\n'
        self.out.write_bytes(original)
        self._write_plan([{"id": "missing-executable", "argv": [str(self.root / "absent-bin")]}])
        with redirect_stderr(io.StringIO()) as stderr:
            self.assertEqual(self._cli(), 1)
        self.assertTrue(stderr.getvalue())
        self.assertEqual(self.out.read_bytes(), original)
        source = self.root / "input.bin"
        source.write_bytes(b"input")
        self._write_plan([{"id": "stat-error", "argv": _command("""
            import sys
            from pathlib import Path
            Path(sys.argv[1]).touch()
            """, self.sentinel), "inputs": [str(source)]}])
        path_stat = Path.stat

        def deny_input(path, *args, **kwargs):
            if path == source:
                raise PermissionError("synthetic input permission error")
            return path_stat(path, *args, **kwargs)

        with mock.patch.object(Path, "stat", deny_input), redirect_stderr(io.StringIO()) as stderr:
            self.assertEqual(self._cli(), 1)
        self.assertIn("synthetic input permission error", stderr.getvalue())
        self.assertEqual(self.out.read_bytes(), original)
        self.assertFalse(self.sentinel.exists())

    def test_default_work_is_unique_created_after_validation_and_retained(self):
        self._write_plan([{"id": "work", "argv": _command("""
            import sys
            from pathlib import Path
            work = Path(sys.argv[1])
            assert work.is_dir()
            (work / 'retained.bin').write_bytes(b'kept')
            """, "{WORK}")}])
        temp_root = self.root / "temporary-root"
        temp_root.mkdir()
        with mock.patch("tempfile.tempdir", str(temp_root)):
            self.assertEqual(self._cli(explicit_work=False), 0)
            self.assertEqual(self._cli(explicit_work=False), 0)
        children = list(temp_root.iterdir())
        self.assertEqual(len(children), 2)
        for child in children:
            self.assertEqual((child / "retained.bin").read_bytes(), b"kept")


class TestPlanValidation(_PlanFixture, unittest.TestCase):
    def _invalid_cases(self):
        first = {"id": "first", "watch": str(self.watch), "argv": _command("""
            import sys
            from pathlib import Path
            Path(sys.argv[1]).touch()
            """, self.sentinel)}
        later = {"id": "later", "argv": _command("pass")}
        cases = []

        def add(group, changes, fragments, *, name=None):
            stage = copy.deepcopy(later)
            stage.update(changes)
            cases.append((group, name or group,
                          {"schema": PLAN_SCHEMA, "stages": [copy.deepcopy(first), stage]},
                          fragments))

        add("duplicate", {"id": "first"}, ("duplicate stage id",))
        cases.append(("schema", "wrong schema", {"schema": f"{PLAN_SCHEMA}.unsupported",
                      "stages": [first, later]}, ("schema",)))
        cases.append(("empty_stages", "empty stages",
                      {"schema": PLAN_SCHEMA, "stages": []}, ("empty",)))
        add("empty_argv", {"argv": []}, ("empty",), name="empty argv")
        add("empty_argv", {"argv": [sys.executable, ""]}, ("empty",), name="empty element")
        for field, value in (("argv", ["{MISSING_BIN}"]), ("watch", "{MISSING_WATCH}"),
                             ("inputs", ["{MISSING_INPUT}"])):
            token = {"argv": "MISSING_BIN", "watch": "MISSING_WATCH",
                     "inputs": "MISSING_INPUT"}[field]
            add("placeholder", {field: value}, ("unresolved placeholder", token), name=field)
        for value in (0, -1):
            add("timeout", {"timeout_s": value}, ("timeout",), name=str(value))
        for name, value in (("nan", float("nan")), ("inf", float("inf")),
                            ("negative inf", -float("inf")), ("true", True),
                            ("false", False), ("string", "1"), ("null", None)):
            add("invalid_timeout", {"timeout_s": value}, ("timeout",), name=name)
        for name, changes in (
            ("numeric id", {"id": 1}), ("empty id", {"id": ""}),
            ("string argv", {"argv": "echo"}), ("numeric argument", {"argv": [1]}),
            ("null watch", {"watch": None}), ("numeric watch", {"watch": 1}),
            ("string inputs", {"inputs": "input.bin"}), ("numeric input", {"inputs": [1]}),
        ):
            add("types", changes, (), name=name)
        for field in ("id", "argv"):
            stage = copy.deepcopy(later)
            del stage[field]
            cases.append(("types", "missing " + field,
                          {"schema": PLAN_SCHEMA, "stages": [copy.deepcopy(first), stage]}, ()))
        for name, stages in (("stages object", {}), ("stages null", None),
                             ("stage string", [copy.deepcopy(first), "stage"])):
            cases.append(("types", name, {"schema": PLAN_SCHEMA, "stages": stages}, ()))
        return cases

    def _assert_cli_rejected(self, payload, fragments, *extra, explicit_work=True):
        self.plan.write_text(json.dumps(payload), encoding="utf-8")
        stderr = io.StringIO()
        with mock.patch("subprocess.Popen") as popen, redirect_stderr(stderr):
            self.assertEqual(self._cli(*extra, explicit_work=explicit_work), 2)
        for fragment in fragments:
            self.assertIn(fragment, stderr.getvalue())
        self.assertFalse(self.work.exists())
        self.assertFalse(self.watch.exists())
        self.assertFalse(self.out.exists())
        self.assertFalse(self.out.parent.exists())
        self.assertFalse(self.sentinel.exists())
        popen.assert_not_called()
        return stderr.getvalue().strip()

    def _check_group(self, group):
        for candidate, name, payload, fragments in self._invalid_cases():
            if candidate == group:
                with self.subTest(case=name):
                    self._assert_cli_rejected(payload, fragments)

    def test_duplicate_id_rejected(self):
        self._check_group("duplicate")

    def test_bad_schema_string_rejected(self):
        self._check_group("schema")

    def test_empty_stages_rejected(self):
        self._check_group("empty_stages")

    def test_empty_argv_rejected(self):
        self._check_group("empty_argv")

    def test_unresolved_placeholder_rejected(self):
        self._check_group("placeholder")

    def test_nonpositive_timeout_rejected(self):
        self._check_group("timeout")

    def test_nonfinite_boolean_and_invalid_timeout_rejected(self):
        self._check_group("invalid_timeout")

    def test_wrong_field_types_and_missing_fields_rejected(self):
        self._check_group("types")

    def test_load_plan_raises_planerror(self):
        self.assertTrue(issubclass(PlanError, ValueError))
        for _group, name, payload, fragments in self._invalid_cases():
            with self.subTest(case=name):
                self.plan.write_text(json.dumps(payload), encoding="utf-8")
                with mock.patch("subprocess.Popen") as popen:
                    with self.assertRaises(PlanError) as raised:
                        load_plan(self.plan, {}, self.work, ROOT)
                popen.assert_not_called()
                for fragment in fragments:
                    self.assertIn(fragment, str(raised.exception))
                message = self._assert_cli_rejected(payload, fragments)
                self.assertEqual(message, str(raised.exception))

    def test_id_case_sensitive(self):
        self._write_plan([{"id": id, "argv": _command("pass")}
                          for id in ("Preview", "preview")])
        stages = load_plan(self.plan, {}, self.work, ROOT)
        self.assertEqual([stage.id for stage in stages], ["Preview", "preview"])
        self.assertFalse(self.work.exists())

    def test_win32_rejected_without_mutation(self):
        payload = {"schema": PLAN_SCHEMA, "stages": [{
            "id": "unsupported", "watch": str(self.watch), "argv": _command("""
                import sys
                from pathlib import Path
                Path(sys.argv[1]).touch()
                """, self.sentinel),
        }]}
        with mock.patch("sys.platform", "win32"):
            message = self._assert_cli_rejected(payload, ("win32",))
            with self.assertRaises(PlanError) as raised:
                load_plan(self.plan, {}, self.work, ROOT)
        self.assertEqual(str(raised.exception), message)
        self.assertFalse(self.work.exists())
        self.assertFalse(self.watch.exists())
        self.assertFalse(self.out.parent.exists())

    def test_empty_argument_after_expansion_rejected(self):
        payload = {"schema": PLAN_SCHEMA, "stages": [
            {"id": "valid", "watch": str(self.watch), "argv": _command("""
                import sys
                from pathlib import Path
                Path(sys.argv[1]).touch()
                """, self.sentinel)},
            {"id": "empty", "argv": ["{EMPTY}"]},
        ]}
        self._assert_cli_rejected(payload, ("empty",), "--var", "EMPTY=")
        with self.assertRaises(PlanError) as raised:
            load_plan(self.plan, {"EMPTY": ""}, self.work, ROOT)
        self.assertIn("empty", str(raised.exception))

    def test_invalid_plan_without_work_creates_no_temporary_directory(self):
        payload = next(case[2] for case in self._invalid_cases() if case[0] == "duplicate")
        temp_root = self.root / "temporary-root"
        temp_root.mkdir()
        with mock.patch("tempfile.tempdir", str(temp_root)):
            self._assert_cli_rejected(payload, ("duplicate stage id",), explicit_work=False)
        self.assertEqual(list(temp_root.iterdir()), [])

    def test_load_plan_expands_paths_without_creating_directories(self):
        repo = self.root / "repository"
        self._write_plan([{
            "id": "paths", "argv": ["{BIN}", "{REPO}/input.json", "{WORK}/output.bin"],
            "watch": "{WORK}/stage", "inputs": ["{REPO}/input.json"], "timeout_s": 1.25,
        }])
        stages = load_plan(self.plan, {"BIN": sys.executable}, self.work, repo)
        self.assertEqual(stages[0].argv, [sys.executable, str(repo / "input.json"),
                                         str(self.work / "output.bin")])
        self.assertEqual(stages[0].watch, self.work / "stage")
        self.assertEqual(stages[0].inputs, [repo / "input.json"])
        self.assertEqual(stages[0].timeout_s, 1.25)
        self.assertFalse(self.work.exists())
        self.assertFalse(repo.exists())

    def test_reserved_and_invalid_cli_variables_rejected_without_mutation(self):
        payload = {"schema": PLAN_SCHEMA, "stages": [{
            "id": "never-run", "argv": _command("pass"), "watch": str(self.watch),
        }]}
        for assignment, fragment in (("WORK=elsewhere", "built-in"), ("REPO=elsewhere", "built-in"),
                                     ("MISSING_EQUALS", "NAME=VALUE"), ("=value", "variable name"),
                                     ("BAD-NAME=value", "variable name")):
            with self.subTest(assignment=assignment):
                self._assert_cli_rejected(payload, (fragment,), "--var", assignment)


class TestDemoPlan(_PlanFixture, unittest.TestCase):
    def test_demo_plan_schema_matches_constant(self):
        demo = ROOT / "tools" / "perf" / "stage_plan_demo_gate.json"
        payload = json.loads(demo.read_text(encoding="utf-8"))
        self.assertEqual(payload["schema"], PLAN_SCHEMA,
                         f"{demo.name}: schema must match stage_profile.PLAN_SCHEMA")

    def test_demo_plan_loads(self):
        demo = ROOT / "tools" / "perf" / "stage_plan_demo_gate.json"
        binaries = {"BIN_PREVIEW": "/x/chipcae-preview", "BIN_SOLVE": "/x/chipcae-solve"}
        with mock.patch("subprocess.Popen") as popen:
            stages = load_plan(demo, binaries, self.work, ROOT)
        popen.assert_not_called()
        self.assertEqual([stage.id for stage in stages], ["preview", "solve"])
        preview, solve = stages
        fixture = ROOT / "examples" / "demo_gate"
        self.assertEqual(preview.argv, [binaries["BIN_PREVIEW"], str(fixture / "stack.json"),
                                        "-o", str(self.work / "preview" / "step.vtkhdf")])
        self.assertEqual(solve.argv, [binaries["BIN_SOLVE"], "--case", str(fixture / "case.json"),
                                     "--profile", str(fixture / "profile.json"), "--out",
                                     str(self.work / "solve")])
        self.assertEqual(preview.watch, self.work / "preview")
        self.assertEqual(solve.watch, self.work / "solve")
        self.assertEqual(preview.inputs, [fixture / "stack.json"])
        self.assertEqual(set(solve.inputs), {fixture / "case.json", fixture / "profile.json",
                                            fixture / "stack.json", fixture / "materials.json"})
        self.assertEqual(len(solve.inputs), 4)
        for stage in stages:
            for path in stage.inputs:
                self.assertTrue(path.is_file(), str(path))
        self.assertFalse(self.work.exists())


if __name__ == "__main__":
    unittest.main()
