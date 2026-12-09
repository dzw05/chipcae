"""Timeout configuration contracts; never run the solver or MPI acceptance."""
import contextlib
import io
import json
import math
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import test_region_piece_union as union


GLOBAL = 'CHIPCAE_REGION_UNION_RUN_TIMEOUT'
CASE = GLOBAL + '_L_FEM_NP1'
INVALID = ('', '0', '-1', 'abc', 'inf', 'nan')


class UnionTestCase(unittest.TestCase):
    def helper(self, name):
        function = getattr(union, name, None)
        self.assertTrue(callable(function), f'missing callable {name}')
        return function


class TimeoutConfigTests(UnionTestCase):
    def test_default_and_explicit_empty_environment(self):
        timeout = self.helper('region_union_run_timeout')
        with patch.dict(os.environ, {GLOBAL: '17'}, clear=True):
            self.assertEqual(timeout('anything'), 17.0)
            for name in ('convex-baseline-fem', 'L-fem-np1', 'arbitrary'):
                value = timeout(name, {})
                self.assertEqual(value, 240.0)
                self.assertIs(type(value), float)
        with patch.dict(os.environ, {}, clear=True):
            self.assertEqual(timeout('convex-baseline-fem'), 240.0)

    def test_global_and_case_precedence(self):
        timeout = self.helper('region_union_run_timeout')
        for name in ('convex-baseline-fem', 'L-fem-np1', 'other'):
            with self.subTest(name=name):
                value = timeout(name, {GLOBAL: '12.5'})
                self.assertEqual(value, 12.5)
                self.assertIs(type(value), float)
        for name, expected in (('L-fem-np1', 20.0), ('other', 100.0)):
            value = timeout(name, {GLOBAL: '100', CASE: '20'})
            self.assertEqual(value, expected)
            self.assertIs(type(value), float)
        self.assertEqual(timeout('L-fem-np1', {CASE: '20'}), 20.0)
        self.assertEqual(timeout('l-FEM-np1', {CASE: '20'}), 20.0)
        self.assertEqual(timeout('other', {GLOBAL.lower(): '5'}), 240.0)

    def test_invalid_values_identify_variable_and_raw_value(self):
        timeout = self.helper('region_union_run_timeout')
        for variable in (GLOBAL, CASE):
            for raw in INVALID:
                with self.subTest(variable=variable, raw=raw):
                    with self.assertRaises(ValueError) as caught:
                        timeout('L-fem-np1', {variable: raw})
                    self.assertIn(variable, str(caught.exception))
                    self.assertIn(repr(raw), str(caught.exception))
        with self.assertRaises(ValueError) as caught:
            timeout('L-fem-np1', {GLOBAL: 'abc', CASE: '20'})
        self.assertIn(GLOBAL, str(caught.exception))
        self.assertIn(repr('abc'), str(caught.exception))

    def test_rss_platform_boundaries(self):
        rss = self.helper('region_union_rss_kib')
        inputs = (0, 1, 1023, 1024, 1025, 1234075648)
        for platform, expected in (
                ('darwin', (0, 1, 1, 1, 2, 1205152)),
                ('linux', inputs), ('Darwin', inputs)):
            for raw, want in zip(inputs, expected):
                with self.subTest(platform=platform, raw=raw):
                    value = rss(raw, platform)
                    self.assertEqual(value, want)
                    self.assertIs(type(value), int)
        for platform, want in (('darwin', 2), ('linux', 1025)):
            with patch.object(sys, 'platform', platform):
                self.assertEqual(rss(1025), want)


class AcceptanceRunTests(UnionTestCase):
    def test_invalid_timeout_exits_before_process_or_input_preparation(self):
        timeout = self.helper('region_union_run_timeout')
        self.helper('region_union_run_process')
        for variable in (GLOBAL, CASE):
            for raw in INVALID:
                with self.subTest(variable=variable, raw=raw):
                    environment = {variable: raw}
                    with self.assertRaises(ValueError) as invalid:
                        timeout('L-fem-np1', environment)
                    with TemporaryDirectory() as directory:
                        root = Path(directory)
                        acceptance = union.Acceptance(root, 'unused-solver', 'unused-mpi')
                        with patch.dict(os.environ, environment, clear=True), \
                                patch.object(union, 'region_union_run_process') as process:
                            with self.assertRaises(SystemExit) as caught:
                                acceptance.run('L-fem-np1', union.SQUARE)
                            process.assert_not_called()
                        self.assertNotEqual(caught.exception.code, 0)
                        self.assertEqual(str(caught.exception), str(invalid.exception))
                        self.assertEqual(list(root.iterdir()), [])

    def test_configured_timeout_command_environment_and_measured_log(self):
        self.helper('region_union_run_process')
        for environment, expected in (({}, 240.0), ({GLOBAL: '12.5'}, 12.5),
                                      ({GLOBAL: '100', CASE: '20'}, 20.0)):
            for rss, text in ((12345, '12345'), (None, 'unknown')):
                with self.subTest(environment=environment, rss=rss), \
                        TemporaryDirectory() as directory:
                    root = Path(directory)
                    acceptance = union.Acceptance(root, 'unused-solver', 'unused-mpi')
                    result = SimpleNamespace(
                        returncode=13, stdout='',
                        stderr='internal material cuts are not supported',
                        wall_seconds=1.23456789, peak_rss_kib=rss)
                    output = io.StringIO()
                    with patch.dict(os.environ, dict(environment, SENTINEL='preserved'),
                                    clear=True), \
                            patch.object(union, 'region_union_run_process',
                                         return_value=result) as process, \
                            contextlib.redirect_stdout(output):
                        self.assertIsNone(acceptance.run(
                            'L-fem-np1', union.SQUARE, ranks=2, material_layer=True))
                    folder = root / 'L-fem-np1'
                    command = ['unused-mpi', '-np', '2', 'unused-solver',
                               '--case', str(folder / 'case.json'),
                               '--profile', str(folder / 'profile.json'),
                               '--out', str(folder / 'out')]
                    process.assert_called_once_with(command, expected, dict(
                        environment, SENTINEL='preserved', OMPI_ALLOW_RUN_AS_ROOT='1',
                        OMPI_ALLOW_RUN_AS_ROOT_CONFIRM='1', OMP_NUM_THREADS='2',
                        OPENBLAS_NUM_THREADS='1', OMP_PROC_BIND='false'))
                    # Configuration must reach the seam as a float.
                    self.assertIs(type(process.call_args.args[1]), float)
                    lines = [line for line in output.getvalue().splitlines()
                             if 'wall_seconds=' in line]
                    self.assertEqual(lines, [
                        f'L-fem-np1: wall_seconds=1.234567890 peak_rss_kib={text}'])
                    self.assertTrue((folder / 'case.json').is_file())

    def test_timeout_logs_metrics_once_and_reraises_same_exception(self):
        self.helper('region_union_run_process')
        for rss, text in ((12345, '12345'), (None, 'unknown')):
            with self.subTest(rss=rss), TemporaryDirectory() as directory:
                acceptance = union.Acceptance(Path(directory), 'unused-solver', 'unused-mpi')
                error = subprocess.TimeoutExpired(['unused-solver'], 20.0,
                                                  output='partial', stderr='diagnostic')
                error.wall_seconds = 20.125
                error.peak_rss_kib = rss
                output = io.StringIO()
                with patch.dict(os.environ, {CASE: '20'}, clear=True), \
                        patch.object(union, 'region_union_run_process',
                                     side_effect=error) as process, \
                        contextlib.redirect_stdout(output):
                    with self.assertRaises(subprocess.TimeoutExpired) as caught:
                        acceptance.run('L-fem-np1', union.SQUARE, material_layer=True)
                self.assertIs(caught.exception, error)
                process.assert_called_once()
                self.assertEqual([line for line in output.getvalue().splitlines()
                                  if 'wall_seconds=' in line], [
                    f'L-fem-np1: wall_seconds=20.125000000 peak_rss_kib={text}'])


class ProcessTests(UnionTestCase):
    def check_metrics(self, result):
        self.assertTrue(math.isfinite(result.wall_seconds))
        self.assertGreaterEqual(result.wall_seconds, 0)
        if result.peak_rss_kib is not None:
            self.assertIs(type(result.peak_rss_kib), int)
            self.assertGreaterEqual(result.peak_rss_kib, 0)
        if hasattr(os, 'wait4'):
            self.assertIs(type(result.peak_rss_kib), int)

    def test_success_and_nonzero_exit_preserve_both_streams(self):
        process = self.helper('region_union_run_process')
        for code in (0, 7):
            with self.subTest(code=code):
                result = process([sys.executable, '-c',
                                  'import sys; print("out"); print("err", file=sys.stderr); '
                                  f'sys.exit({code})'], 5.0, dict(os.environ))
                self.assertEqual(result.returncode, code)
                self.assertEqual(result.stdout, 'out\n')
                self.assertEqual(result.stderr, 'err\n')
                self.check_metrics(result)

    def test_large_dual_pipe_output_is_complete(self):
        process = self.helper('region_union_run_process')
        result = process([sys.executable, '-c',
                          'import sys\nfor i in range(256):\n'
                          ' sys.stdout.write("o" * 4096)\n'
                          ' sys.stderr.write("e" * 4096)\n'], 5.0, dict(os.environ))
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, 'o' * 1048576)
        self.assertEqual(result.stderr, 'e' * 1048576)
        self.check_metrics(result)

    def test_wait4_failure_preserves_status_and_large_dual_pipe_output(self):
        process = self.helper('region_union_run_process')
        for failure in (InterruptedError, OSError, NotImplementedError):
            for code in (0, 7):
                with self.subTest(failure=failure, code=code), \
                        patch.object(os, 'wait4', side_effect=failure, create=True):
                    result = process([sys.executable, '-c',
                                      'import sys\nfor i in range(256):\n'
                                      ' sys.stdout.write("o" * 4096)\n'
                                      ' sys.stderr.write("e" * 4096)\n'
                                      f'sys.exit({code})'], 5.0, dict(os.environ))
                    self.assertEqual(result.returncode, code)
                    self.assertEqual(result.stdout, 'o' * 1048576)
                    self.assertEqual(result.stderr, 'e' * 1048576)
                    self.assertIsNone(result.peak_rss_kib)
                    self.assertTrue(math.isfinite(result.wall_seconds))
                    self.assertGreaterEqual(result.wall_seconds, 0)

    def test_wait4_failure_preserves_timeout_and_partial_output(self):
        process = self.helper('region_union_run_process')
        command = [sys.executable, '-c',
                   'import sys,time; print("ready", flush=True); '
                   'print("error", file=sys.stderr, flush=True); time.sleep(10)']
        for failure in (InterruptedError, OSError, NotImplementedError):
            with self.subTest(failure=failure), \
                    patch.object(os, 'wait4', side_effect=failure, create=True):
                with self.assertRaises(subprocess.TimeoutExpired) as caught:
                    process(command, 0.5, dict(os.environ))
                error = caught.exception
                self.assertEqual(error.cmd, command)
                self.assertEqual(error.timeout, 0.5)
                self.assertEqual(error.output, 'ready\n')
                self.assertEqual(error.stderr, 'error\n')
                self.assertIsNone(error.peak_rss_kib)
                self.assertTrue(math.isfinite(error.wall_seconds))
                self.assertGreaterEqual(error.wall_seconds, 0.5)

    def test_timeout_retains_partial_output_and_metrics(self):
        process = self.helper('region_union_run_process')
        command = [sys.executable, '-c',
                   'import sys,time; print("ready", flush=True); '
                   'print("error", file=sys.stderr, flush=True); time.sleep(10)']
        with self.assertRaises(subprocess.TimeoutExpired) as caught:
            process(command, 0.5, dict(os.environ))
        error = caught.exception
        self.assertEqual(error.cmd, command)
        self.assertEqual(error.timeout, 0.5)
        self.assertIn(error.output, ('ready\n', b'ready\n'))
        self.assertIn(error.stderr, ('error\n', b'error\n'))
        self.check_metrics(error)


class CMakeTimeoutTests(unittest.TestCase):
    """Configure the real solve test directory with inert dependency targets.

    Imported targets permit generating test metadata without installing or
    building a numerical backend. No generated executable is ever run.
    """
    def configure(self, root, value=None, backend=True):
        source = root / 'source'
        source.mkdir()
        solve = Path(__file__).resolve().parent
        (source / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.28)
project(timeout_contract LANGUAGES CXX)
enable_testing()
function(chipcae_set_warnings)
endfunction()
foreach(name IN ITEMS chipcae::fem chipcae::io MPI::MPI_CXX)
    add_library(${name} INTERFACE IMPORTED)
endforeach()
foreach(name IN ITEMS chipcae-solve chipcae-preview)
    add_executable(${name} IMPORTED)
    set_target_properties(${name} PROPERTIES IMPORTED_LOCATION "${CMAKE_COMMAND}")
endforeach()
set(MPIEXEC_EXECUTABLE "unused-mpi")
''' + f'set(_solve_backend {"ON" if backend else "OFF"})\n'
            + f'add_subdirectory("{solve.as_posix()}" solve)\n')
        build = root / 'build'
        command = ['cmake', '-G', 'Ninja', '-S', str(source), '-B', str(build),
                   '-DCMAKE_BUILD_TYPE=Release', f'-DPython3_EXECUTABLE={sys.executable}']
        if value is not None:
            command.append('-DCHIPCAE_REGION_UNION_CTEST_TIMEOUT=' + value)
        return subprocess.run(command, capture_output=True, text=True, timeout=30), build

    def test_default_and_override_test_properties(self):
        for value, expected in ((None, 900.0), ('1200', 1200.0)):
            with self.subTest(value=value), TemporaryDirectory() as directory:
                result, build = self.configure(Path(directory), value)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                shown = subprocess.run(['ctest', '--test-dir', str(build),
                                        '--show-only=json-v1', '-R',
                                        '^solve_region_piece_union'],
                                       capture_output=True, text=True, timeout=10)
                self.assertEqual(shown.returncode, 0, shown.stderr)
                tests = json.loads(shown.stdout)['tests']
                self.assertEqual({test['name'] for test in tests}, {
                    'solve_region_piece_union', 'solve_region_piece_union_fvm_baselines'})
                for test in tests:
                    properties = {p['name']: p['value'] for p in test['properties']}
                    self.assertEqual(properties['TIMEOUT'], expected)
                    self.assertEqual(properties['RESOURCE_LOCK'], ['chipcae_highmem'])
                    self.assertEqual(set(properties['LABELS']),
                                     {'cut', 'numerical', 'parts', 'highmem'})
                    command = [sys.executable, str(
                        Path(__file__).with_name('test_region_piece_union.py').resolve())]
                    # The imported solver resolves to CMake, an inert placeholder.
                    self.assertEqual(test['command'][:2], command)
                    self.assertEqual(Path(test['command'][2]).name, 'cmake')
                    self.assertEqual(test['command'][3:5],
                                     ['unused-mpi', str(Path(directory) / 'source')])
                    if test['name'].endswith('_fvm_baselines'):
                        self.assertEqual(test['command'][5:], [
                            '--fvm-baselines-only', '--baseline-output',
                            str(build / 'solve/region-union-fvm-baselines/baselines.json')])
                    else:
                        self.assertEqual(test['command'][5:], [])
                    self.assertNotIn('DISABLED', properties)
                    self.assertNotIn('WILL_FAIL', properties)
                    self.assertNotIn('SKIP_RETURN_CODE', properties)
                cache = (build / 'CMakeCache.txt').read_text().splitlines()
                self.assertTrue(
                    'CHIPCAE_REGION_UNION_CTEST_TIMEOUT:STRING='
                    + ('900' if value is None else value) in cache,
                    'missing STRING cache entry for CHIPCAE_REGION_UNION_CTEST_TIMEOUT')

    def test_invalid_cache_values_rejected_without_backend(self):
        for value in ('', '0', '000', '-1', '1.5', 'abc', 'inf', 'nan'):
            with self.subTest(value=value), TemporaryDirectory() as directory:
                result, _ = self.configure(Path(directory), value, backend=False)
                self.assertNotEqual(result.returncode, 0,
                                    f'accepted invalid timeout {value!r}\n{result.stdout}')
                self.assertIn('CHIPCAE_REGION_UNION_CTEST_TIMEOUT', result.stderr)
                if value:
                    self.assertIn(value, result.stderr)


if __name__ == '__main__':
    unittest.main()
