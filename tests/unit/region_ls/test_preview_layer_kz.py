"""Acceptance: a check-only floor, ordered reporting, and unchanged legacy output."""

from concurrent.futures import ThreadPoolExecutor
import json
import hashlib
import os
from pathlib import Path
import resource
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from preview_event_stream import read_events


# plan_axes' nearest-integer rounding gives the default fixture 4x4 columns (was 5x5: the
# last [0.015, 0.02] quotient 1.0000000000000002 is roundoff, not a second cell).
# BASE_DIGEST comes from an independent model of the 4x4x6 grid and mesh_digest bytes;
# the same model reproduces the former 5x5x6 baseline af8fe808... .
# --max-ratio 10 is explicit because the fixture fails with the default of 2.
BASE_KEYS = [
    'grid', 'max_ratio', 'n0', 'nx0', 'ny0', 'L', 'padded_cells', 'void_cells',
    'nz', 'node_count', 'cell_count', 'cut_cell_count', 'mesh_sha256',
    'cell_budget', 'min_elems_per_layer', 'copper_area_m2',
]
BASE_DIGEST = '32f69539c4bc346b066329cd42ca67849a0c541513f4e12694465c1815b9bd93'
BASE_NZ = 6
BASE_CELLS = 96
BASE_STDERR = b'solder material name: sac305_ball_eq; verify equivalent properties\nlevels=auto(L=0, rule=3)\nrun_config levels=1 n0=4x4 part=serpentine np=1 coarse=16\nwarning: direct solve: no feasible L>=1 with C_L>=16*np and representable equation count\nwarning: METIS disabled; using serpentine column partition fallback\n'
BASE_STDERR += b'cell_budget: value=50000 source=derived available_bytes=268435456\n'
PADDING_BUDGET = 383  # --levels 4 --min-elems-per-layer 2; cell_count=384.


def board():
    return dict(id='synthetic-kz-board', unit='m', symmetry='none', package_type='FCBGA',
                outline=dict(box=[0, 0, .056, .044]), layers=[
                    dict(name=('Cu-' if i % 2 == 0 else 'BT-') + str(i),
                         kind='Explicit', material='solid', n_elem_min=1, grading=1,
                         thickness=35e-6 if i % 2 == 0 else 74.286e-6)
                    for i in range(15)])


def diagnostics(result):
    return (f'\ncommand: {shlex.join(result.args)}\nexit: {result.returncode}'
            f'\nstdout: {result.stdout!r}\nstderr: {result.stderr!r}')


class PreviewLayerKz(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        binary = os.environ.get('CHIPCAE_BINARY_DIR')
        if not binary:
            raise unittest.SkipTest('requires CHIPCAE_BINARY_DIR')
        cls.build = Path(binary)
        cls.cache = {}
        for line in (cls.build / 'CMakeCache.txt').read_text(encoding='utf-8').splitlines():
            if line and not line.startswith(('#', '//')) and '=' in line and ':' in line:
                key, val = line.split('=', 1)
                cls.cache[key.split(':', 1)[0]] = val
        for feature in ('CHIPCAE_ENABLE_JSONCONS', 'CHIPCAE_ENABLE_HDF5'):
            if cls.cache.get(feature) != 'ON':
                raise unittest.SkipTest(f'preview requires {feature}=ON')
        cls.preview = cls.build / 'preview/chipcae-preview'
        if not cls.preview.is_file():
            raise AssertionError(f'enabled preview binary missing: {cls.preview}')
        cls.fixture = Path(__file__).resolve().parents[3] / 'schema/examples/fcbga_demo.stack.json'
        cls.names = ['substrate', 'bump_eq', 'die_layer']

    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='preview-layer-kz-')
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        (self.root / 'out').mkdir()
        self.env = dict(os.environ, OMPI_ALLOW_RUN_AS_ROOT='1', OMPI_ALLOW_RUN_AS_ROOT_CONFIRM='1')

    def invoke(self, flags=(), source=None, mpi=None, name='base'):
        event_path = self.root / f'{name}.events'
        event_path.unlink(missing_ok=True)
        command = [str(self.preview), str(source or self.fixture), '-o', f'out/{name}',
                   '--max-ratio', '10', '--events-file', str(event_path), *flags]
        if mpi:
            command = [mpi, self.cache.get('MPIEXEC_NUMPROC_FLAG', '-n'), '2', *command]
        result = subprocess.run(command, capture_output=True, cwd=self.root, env=self.env, timeout=12)
        events = read_events(event_path)
        if not mpi:
            self.assertEqual(result.stdout, event_path.read_bytes(), diagnostics(result))
        terminal = [e for e in events if e.get('stage') in ('error', 'success')]
        self.assertEqual(len(terminal), 1, diagnostics(result))
        self.assertEqual(events[-1], terminal[0], diagnostics(result))
        self.assertEqual(terminal[0]['stage'], 'success' if result.returncode == 0 else 'error',
                         diagnostics(result))
        return result, events, event_path

    def success(self, invocation, floor=None, names=None):
        result, events, path = invocation
        self.assertEqual(result.returncode, 0, diagnostics(result))
        summary = events[-1]
        pairs = read_events(path, object_pairs_hook=list)[-1]
        message_pairs = json.loads(summary['message'], object_pairs_hook=list)
        keys = BASE_KEYS if floor is None else [*BASE_KEYS[:-1], 'kz_min', 'layer_kz', BASE_KEYS[-1]]
        self.assertEqual([k for k, _ in message_pairs], keys, diagnostics(result))
        self.assertEqual([k for k, _ in pairs], ['stage', 'progress', *keys, 'message'])
        self.assertEqual(json.loads(summary['message']),
                         {k: v for k, v in summary.items() if k not in ('stage', 'progress', 'message')})
        if floor is not None:
            self.assertEqual(summary['kz_min'], floor)
            ordered = dict(message_pairs)['layer_kz']
            self.assertEqual([k for k, _ in ordered], names or self.names)
            counts = summary['layer_kz']
            self.assertTrue(all(type(n) is int and n >= floor for n in counts.values()))
            self.assertEqual(sum(counts.values()), summary['nz'])
            line = (f"layer_kz kz_min={floor} nz={summary['nz']} cell_count={summary['cell_count']}"
                    + ''.join(f' {name}={n}' for name, n in counts.items())).encode()
            found = [s for s in result.stderr.splitlines() if s.startswith(b'layer_kz ')]
            self.assertEqual(found, [line], diagnostics(result))
        return summary

    def rejected(self, invocation, code, message=None, prefix=None):
        result, events, _ = invocation
        self.assertEqual(result.returncode, code, diagnostics(result))
        self.assertFalse(any(e.get('stage') == 'success' for e in events))
        if message is not None:
            self.assertEqual(events[-1]['message'], message, diagnostics(result))
        if prefix is not None:
            self.assertTrue(events[-1]['message'].startswith(prefix), diagnostics(result))
        self.assertEqual(list((self.root / 'out').glob('*.vtkhdf')), [], diagnostics(result))
        return events[-1]['message']

    def test_legacy_baseline_bytes(self):
        self.env['CHIPCAE_AVAILABLE_MEMORY_BYTES'] = '268435456'
        invocation = self.invoke()
        summary = self.success(invocation)
        self.assertEqual(summary['mesh_sha256'], BASE_DIGEST)
        self.assertEqual(summary['nz'], BASE_NZ)
        self.assertEqual(summary['cell_count'], BASE_CELLS)
        self.assertEqual(invocation[0].stderr, BASE_STDERR)

    def test_explicit_floor_one_reports_without_changing_mesh(self):
        legacy = self.success(self.invoke(name='legacy'))
        explicit = self.success(self.invoke(['--kz-min', '1']), floor=1)
        for key in ('mesh_sha256', 'nz', 'cell_count', 'padded_cells'):
            self.assertEqual(explicit[key], legacy[key])
        self.assertEqual(list(explicit['layer_kz'].values()), [2, 2, 2])

    def test_explicit_raising_and_floor(self):
        summary = self.success(self.invoke(['--min-elems-per-layer', '4', '--kz-min', '4']), floor=4)
        self.assertEqual(list(summary['layer_kz'].values()), [4, 4, 4])
        self.assertEqual(summary['nz'], 12)

    def test_counts_survive_outline_node_compaction(self):
        stack = json.loads(self.fixture.read_text(encoding='utf-8'))
        stack['outline']['polygon'] = [[0, .01], [.01, 0], [.02, .01], [.01, .02]]
        source = self.root / 'diamond.json'
        source.write_text(json.dumps(stack), encoding='utf-8')
        summary = self.success(self.invoke([
            '--nx', '2', '--ny', '2', '--levels', '1',
            '--min-elems-per-layer', '4', '--kz-min', '4'], source=source), floor=4)
        self.assertEqual(list(summary['layer_kz'].values()), [4, 4, 4])
        self.assertEqual(summary['nz'], 12)
        self.assertLess(summary['cell_count'], summary['nx0'] * summary['ny0'] * summary['nz'])

    def test_counts_survive_void_layer_node_pruning(self):
        for void_layer in range(3):
            with self.subTest(void_layer=void_layer):
                stack = dict(id='void-kz', unit='m', symmetry='none', package_type='FCBGA',
                             outline=dict(box=[0, 0, .02, .02]), layers=[
                                 dict(name=f'layer-{i}', kind='Explicit', material='solid',
                                      thickness=.001 * n, n_elem_min=n, grading=1)
                                 for i, n in enumerate((2, 3, 4))])
                layer = stack['layers'][void_layer]
                del layer['material']
                layer['regions'] = [dict(name='island', material='solid',
                                         footprint=dict(box=[0, 0, .01, .01]))]
                source = self.root / 'void.json'
                source.write_text(json.dumps(stack), encoding='utf-8')
                flags = ['--nx', '2', '--ny', '2', '--levels', '1']
                legacy = self.success(self.invoke(flags, source=source, name='legacy'))
                for floor in (1, 2):
                    summary = self.success(self.invoke(
                        [*flags, '--kz-min', str(floor)], source=source),
                        floor=floor, names=['layer-0', 'layer-1', 'layer-2'])
                    self.assertEqual(list(summary['layer_kz'].values()), [2, 3, 4])
                    self.assertEqual(summary['nz'], 9)
                    self.assertGreater(summary['void_cells'], 0)
                    for key in ('mesh_sha256', 'cell_count', 'node_count', 'void_cells'):
                        self.assertEqual(summary[key], legacy[key])

    def test_floor_only_rejects_without_writing(self):
        self.rejected(self.invoke(['--kz-min', '4']), 14,
                      'layers/kz_min: KZ_BELOW_MIN layer=0 kz=2 min=4')

    def test_padding_has_distinct_exit_code(self):
        message = self.rejected(self.invoke([
            '--levels', '4', '--cell-budget', str(PADDING_BUDGET),
            '--min-elems-per-layer', '2', '--kz-min', '2']), 4,
            prefix='HIERARCHY_INVALID: hierarchy padding violates budget or max_ratio')
        self.assertIn(' [kz_min=2 nz=6 ', message)
        self.assertIn(f' cell_budget={PADDING_BUDGET}]', message)

    def test_parser_exact_errors(self):
        cases = [
            (['--kz-min', '4', '--kz-min', '4'], 'duplicate option: --kz-min'),
            (['--kz-min'], 'missing value for --kz-min'),
            (['--kz-min', '0'], 'invalid integer: 0'),
            (['--kz-min', '-1'], 'invalid integer: -1'),
        ]
        for flags, message in cases:
            with self.subTest(flags=flags):
                self.rejected(self.invoke(flags), 1, message)

    def test_help_lists_floor(self):
        result = subprocess.run([str(self.preview), '--help'], capture_output=True,
                                env=self.env, timeout=8)
        self.assertEqual(result.returncode, 0, diagnostics(result))
        self.assertIn(b'[--kz-min N]', result.stdout)

    def synthetic(self):
        path = self.root / 'board.json'
        path.write_text(json.dumps(board()), encoding='utf-8')
        return path

    def test_board_default_budget_rejects(self):
        self.env['CHIPCAE_AVAILABLE_MEMORY_BYTES'] = '17179869184'
        flags = ['--nx', '56', '--ny', '44', '--levels', '0',
                 '--min-elems-per-layer', '4', '--kz-min', '4']
        source = self.synthetic()
        message = self.rejected(self.invoke([*flags, '--cell-budget', '50000'], source=source),
                                14, prefix='cell_budget: ')
        self.assertIn('kz_min=4', message)
        derived = self.invoke(flags, source=source, name='derived')
        summary = self.success(derived, floor=4, names=[l['name'] for l in board()['layers']])
        self.assertEqual(summary['nz'], 60)
        self.assertGreater(summary['cell_count'], 50000)
        self.assertLessEqual(summary['cell_count'], summary['cell_budget'])
        self.assertIn(b'source=derived available_bytes=17179869184\n', derived[0].stderr)

    def test_board_kz4_memory_cap(self):
        start = time.monotonic()
        invocation = self.invoke([
            '--nx', '56', '--ny', '44', '--levels', '0', '--cell-budget', '200000',
            '--min-elems-per-layer', '4', '--kz-min', '4'], source=self.synthetic())
        wall = time.monotonic() - start
        rss = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss
        mib = rss / (1024**2 if sys.platform == 'darwin' else 1024)
        print(f'MEASURE wall_s={wall:.6f} rss_mib={mib:.6f} scope=children_cumulative_peak', flush=True)
        summary = self.success(invocation, floor=4, names=[l['name'] for l in board()['layers']])
        self.assertEqual(summary['nz'], 60)
        self.assertEqual(list(summary['layer_kz'].values()), [4] * 15)
        self.assertLessEqual(mib, 15360)

    def test_mpi_np2_twenty_runs(self):
        mpi = shutil.which('mpiexec')
        configured = self.cache.get('MPIEXEC_EXECUTABLE', '')
        if (self.cache.get('CHIPCAE_ENABLE_MPI') != 'ON' or not mpi or not configured
                or Path(mpi).resolve() != Path(configured).resolve()):
            self.skipTest('MPI-enabled preview and build-matching mpiexec required')
        flags = ['--nx', '2', '--ny', '2', '--levels', '1',
                 '--min-elems-per-layer', '4', '--kz-min', '4']
        serial = self.success(self.invoke(flags, name='serial'), floor=4)
        # Each launch has distinct grid/event paths. Keep all twenty checks,
        # with at most two independent launches in flight to fit the 60 s test.
        with ThreadPoolExecutor(max_workers=2) as pool:
            runs = [pool.submit(self.invoke, flags, mpi=mpi, name=f'mpi-{run}')
                    for run in range(20)]
            for run, invocation in enumerate(runs):
                with self.subTest(run=run):
                    summary = self.success(invocation.result(), floor=4)
                    for key in ('layer_kz', 'nz', 'cell_count', 'mesh_sha256'):
                        self.assertEqual(summary[key], serial[key], f'run={run} key={key}')


class MeasurementProtocol(unittest.TestCase):
    """Fault-injected subprocess artifacts exercise the measurement gate itself."""

    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='kz-measure-protocol-')
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.stack = self.root / 'stack.json'
        self.stack.write_text(json.dumps(board()), encoding='utf-8')
        self.script = Path(__file__).with_name('real_board_kz_measure.py')
        # Only the external host-memory probe is controlled for these synthetic
        # protocol runs; the real script, processes, event reader and RSS stay real.
        self.runner = self.root / 'measurement_runner.py'
        self.runner.write_text(
            'import os, pathlib, runpy, sys\n'
            'from unittest.mock import patch\n'
            'read_text = pathlib.Path.read_text\n'
            'def probe(path, *args, **kwargs):\n'
            '    if str(path) == "/proc/meminfo":\n'
            '        return "MemAvailable: " + os.environ["KZ_TEST_MEM_AVAILABLE"] + " kB\\n"\n'
            '    return read_text(path, *args, **kwargs)\n'
            'sys.argv = sys.argv[1:]\n'
            'with patch.object(pathlib.Path, "read_text", probe):\n'
            '    runpy.run_path(sys.argv[0], run_name="__main__")\n', encoding='utf-8')
        self.out = self.root / 'artifacts'
        self.preview = self.root / 'preview'
        self.error_event = (b' \t{ "message" : "budget\\u0020exceeded / \xe8\x8a\xaf", '
                            b'"progress":1e0, "stage" : "error" } \r\n')
        # This executable supplies controlled event faults; time/RSS collection is real.
        self.preview.write_text(
            f'#!{sys.executable}\n'
            'import json, os, pathlib, sys\n'
            'p = pathlib.Path(sys.argv[sys.argv.index("--events-file") + 1])\n'
            'mode = os.environ.get("KZ_MEASURE_FAULT", "success")\n'
            'if mode == "missing": sys.exit(0)\n'
            'if mode == "error":\n'
            f'    p.write_bytes(b\'{{"stage":"load"}}\\n\' + {self.error_event!r})\n'
            '    sys.exit(14)\n'
            'counts = {("Cu-" if i % 2 == 0 else "BT-") + str(i): 4 for i in range(15)}\n'
            's = dict(stage="success", kz_min=4, layer_kz=counts, nz=60, '
            'cell_count=184320, padded_cells=33840)\n'
            'if mode == "counts": s["nz"] = 59\n'
            'if mode == "floor": s["layer_kz"]["Cu-0"] = 1\n'
            'if mode == "malformed": p.write_text("fragment\\n"); sys.exit(0)\n'
            'line = json.dumps(s) + "\\n"\n'
            'if mode == "duplicate": line += line\n'
            'if mode == "after": line += json.dumps(dict(stage="write")) + "\\n"\n'
            'if mode == "rss-missing": (p.parent / "rss.0").unlink(missing_ok=True)\n'
            'if mode == "rss-extra": (p.parent / "rss.99").write_text("10\\n")\n'
            'p.write_text(line)\n'
            'if mode == "exit": sys.exit(14)\n', encoding='utf-8')
        self.preview.chmod(0o755)

    def invoke(self, *flags, fault='success', mem_available_kb=8388608):
        command = [sys.executable, str(self.runner), str(self.script), '--preview', str(self.preview),
                   '--stack', str(self.stack), '--stack-sha256',
                   hashlib.sha256(self.stack.read_bytes()).hexdigest(), '--out', str(self.out), *flags]
        return subprocess.run(command, capture_output=True,
                              env=dict(os.environ, KZ_MEASURE_FAULT=fault,
                                       KZ_TEST_MEM_AVAILABLE=str(mem_available_kb)), timeout=8)

    def test_mpiexec_requires_np_before_launch(self):
        result = self.invoke('--mpiexec', 'unused')
        self.assertEqual(result.returncode, 2, diagnostics(result))
        self.assertIn(b'--np is required with --mpiexec', result.stderr)
        self.assertFalse(self.out.exists())

    @unittest.skipUnless(sys.platform.startswith('linux'), 'Linux memory preflight')
    def test_low_memory_skips_without_launch(self):
        result = self.invoke(mem_available_kb=4194303)
        self.assertEqual(result.returncode, 77, diagnostics(result))
        self.assertEqual(result.stdout,
                         b'REAL_BOARD SKIP reason=MemAvailable=4194303kB<4194304kB\n')
        self.assertNotIn(b'REAL_BOARD PASS', result.stdout)
        self.assertFalse(self.out.exists())

    def test_hash_mismatch_skips_without_launch(self):
        result = self.invoke('--stack-sha256', '0' * 64)
        self.assertEqual(result.returncode, 77, diagnostics(result))
        self.assertIn(b'REAL_BOARD SKIP', result.stdout)
        self.assertNotIn(b'REAL_BOARD PASS', result.stdout)
        self.assertFalse(self.out.exists())

    def test_missing_stack_skips_without_launch(self):
        result = self.invoke('--stack', str(self.root / 'missing.json'))
        self.assertEqual(result.returncode, 77, diagnostics(result))
        self.assertIn(b'REAL_BOARD SKIP reason=stack-missing', result.stdout)
        self.assertNotIn(b'REAL_BOARD PASS', result.stdout)
        self.assertFalse(self.out.exists())

    def eligible(self, result):
        if result.returncode == 77:
            self.skipTest(result.stdout.decode())

    def test_success_preserves_artifacts_and_clears_stale_files(self):
        self.out.mkdir()
        (self.out / 'events.jsonl').write_text('stale\n', encoding='utf-8')
        (self.out / 'rss.99').write_text('99999\n', encoding='utf-8')
        result = self.invoke()
        self.eligible(result)
        self.assertEqual(result.returncode, 0, diagnostics(result))
        self.assertIn(b'REAL_BOARD PASS kz_min=4 nz=60 cell_count=184320', result.stdout)
        for name in ('command.json', 'command.txt', 'stdout', 'stderr', 'exit-code', 'events.jsonl'):
            self.assertTrue((self.out / name).is_file(), name)
        self.assertFalse((self.out / 'rss.99').exists())
        self.assertEqual(read_events(self.out / 'events.jsonl')[-1]['stage'], 'success')

    def test_preview_failure_preserves_terminal_event_bytes(self):
        result = self.invoke(fault='error')
        self.eligible(result)
        self.assertEqual(result.returncode, 1, diagnostics(result))
        self.assertEqual(result.stdout, self.error_event + b'REAL_BOARD FAIL reason=preview-exit=14\n',
                         diagnostics(result))

    def test_event_integrity_faults_fail(self):
        for fault in ('missing', 'malformed', 'duplicate', 'after', 'exit', 'counts', 'floor'):
            with self.subTest(fault=fault):
                result = self.invoke(fault=fault)
                self.eligible(result)
                self.assertEqual(result.returncode, 1, diagnostics(result))
                self.assertIn(b'REAL_BOARD FAIL', result.stdout)
                self.assertNotIn(b'REAL_BOARD PASS', result.stdout)

    @unittest.skipUnless(sys.platform.startswith('linux'), 'Linux per-rank RSS artifacts')
    def test_rss_artifact_faults_fail(self):
        for fault in ('rss-missing', 'rss-extra'):
            with self.subTest(fault=fault):
                result = self.invoke(fault=fault)
                self.eligible(result)
                self.assertEqual(result.returncode, 1, diagnostics(result))
                self.assertIn(b'REAL_BOARD FAIL', result.stdout)

    @unittest.skipUnless(sys.platform.startswith('linux'), 'Linux per-rank RSS measurement')
    def test_mpi_wrapper_sums_rank_peaks_and_rejects_bad_artifacts(self):
        launcher = self.root / 'mpiexec'
        launcher.write_text(
            f'#!{sys.executable}\n'
            'import os, pathlib, subprocess, sys\n'
            'assert sys.argv[1:3] == ["-n", "2"]\n'
            'for rank in range(2):\n'
            '    rc = subprocess.call(sys.argv[3:], env=dict(os.environ, OMPI_COMM_WORLD_RANK=str(rank)))\n'
            '    if rc: sys.exit(rc)\n'
            'out = pathlib.Path(sys.argv[6])\n'
            'mode = os.environ.get("KZ_MEASURE_FAULT")\n'
            'if mode == "rank-missing": (out / "rss.1").unlink()\n'
            'if mode == "rank-invalid": (out / "rss.1").write_text("invalid\\n")\n'
            'if mode == "rank-extra": (out / "rss.2").write_text("1\\n")\n'
            'if mode == "rank-over-cap": (out / "rss.1").write_text("15728641\\n")\n',
            encoding='utf-8')
        launcher.chmod(0o755)
        result = self.invoke('--mpiexec', str(launcher), '--np', '2')
        self.eligible(result)
        self.assertEqual(result.returncode, 0, diagnostics(result))
        command = json.loads((self.out / 'command.json').read_text(encoding='utf-8'))
        self.assertEqual(command[:7], [str(launcher), '-n', '2', '/bin/sh', '-c',
                         'exec /usr/bin/time -f %M -o "$0/rss.${OMPI_COMM_WORLD_RANK:?}" "$@"',
                         str(self.out)])
        total = sum(int((self.out / f'rss.{rank}').read_text().splitlines()[-1]) for rank in range(2)) / 1024
        reported = float(re.search(rb' peak_mib=([0-9.]+)', result.stdout)[1])
        self.assertAlmostEqual(reported, total, delta=1e-6)
        for fault in ('rank-missing', 'rank-invalid', 'rank-extra', 'rank-over-cap'):
            with self.subTest(fault=fault):
                result = self.invoke('--mpiexec', str(launcher), '--np', '2', fault=fault)
                self.assertEqual(result.returncode, 1, diagnostics(result))
                self.assertIn(b'REAL_BOARD FAIL', result.stdout)
                self.assertNotIn(b'REAL_BOARD PASS', result.stdout)


if __name__ == '__main__':
    unittest.main(argv=[sys.argv[0]], verbosity=2)
