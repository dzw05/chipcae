"""Public CLI acceptance for body PieceUnions; all geometry is synthetic.

Catches missing union coverage/early return, accidental cutting of other bodies,
loss of physical cut volume, winding dependence and MPI partition dependence.

FEM checks temperature and warpage; FVM reads exported cell volumes and summaries.
Baselines retain exact inputs and summary bits for convex, no-region and
outline-only cases. Use --convex-reference and --comparison-base to compare
against a saved run on the same main base (convex requires main plus R1).
The convex FVM reference also needs R2's referenced-material lookup fix.
No-region and outline-only FEM/FVM comparisons against main are mandatory: supply
--main-executable (or CHIPCAE_REGION_UNION_MAIN_EXECUTABLE). macOS requires an
existing executable main reference; other platforms may also use a saved reference.
"""
import argparse
import copy
import importlib.util
import io
import json
import math
import os
from pathlib import Path
import selectors
import shlex
import signal
import struct
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import Mock, patch
from types import SimpleNamespace

try:
    import h5py
except ImportError as error:
    missing = (error.name or 'h5py').split('.')[0]
    print(f'NOSKIP77 missing {missing}: {error}', file=sys.stderr, flush=True)
    sys.exit(1)

try:
    import numpy as np
except ImportError as error:
    missing = (error.name or 'numpy').split('.')[0]
    print(f'NOSKIP77 missing {missing}: {error}', file=sys.stderr, flush=True)
    sys.exit(1)

SQUARE = [[.002, .002], [.018, .002], [.018, .018], [.002, .018]]
L_SHAPE = [[.002, .002], [.018, .002], [.018, .0105],
           [.0105, .0105], [.0105, .018], [.002, .018]]
OTHER = [[.0185, .0185], [.0195, .0185], [.0195, .0195], [.0185, .0195]]
BOW_TIE = [[.002, .002], [.018, .018], [.018, .002], [.002, .018]]
# Also cover a crossing with nonzero signed area. Revision R4 requires the
# self-intersection diagnostic for both this ring and the equal-lobed bow tie.
ASYMMETRIC_BOW_TIE = [[.002, .002], [.018, .018], [.018, .002], [.002, .014]]


def region_union_run_timeout(name, environ=None):
    environ = os.environ if environ is None else environ
    prefix = 'CHIPCAE_REGION_UNION_RUN_TIMEOUT'
    timeout = 240.0
    for variable in (prefix, prefix + '_' + name.upper().replace('-', '_')):
        if variable not in environ:
            continue
        raw = environ[variable]
        try:
            value = float(raw)
        except (ValueError, TypeError):
            raise ValueError(f'{variable}={raw!r}: expected a finite positive timeout') from None
        if not math.isfinite(value) or value <= 0:
            raise ValueError(f'{variable}={raw!r}: expected a finite positive timeout')
        timeout = value
    return timeout


def region_union_rss_kib(ru_maxrss, platform=None):
    platform = sys.platform if platform is None else platform
    value = int(ru_maxrss)
    return -(-value // 1024) if platform == 'darwin' else value


def region_union_run_process(command, timeout, env):
    """Drain both pipes while reaping only this pid; RSS covers the direct child."""
    start = time.monotonic()
    child = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                             text=True, env=env, start_new_session=True)
    peak_rss_kib = None
    timed_out = False
    use_wait4 = hasattr(os, 'wait4')

    def kill_group():
        # Popen.kill/send_signal may poll and steal the wait4 rusage.
        try:
            os.killpg(child.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass

    def reap(options):
        nonlocal peak_rss_kib, use_wait4
        if use_wait4:
            try:
                pid, status, usage = os.wait4(child.pid, options)
            except (OSError, NotImplementedError):
                # RSS is optional; keep draining pipes and enforcing the timeout.
                use_wait4 = False
            else:
                if pid:
                    child.returncode = os.waitstatus_to_exitcode(status)
                    if usage is not None:
                        peak_rss_kib = region_union_rss_kib(usage.ru_maxrss)
                return
        if options == 0:
            child.wait()
        else:
            child.poll()

    try:
        if not hasattr(os, 'wait4'):
            try:
                stdout, stderr = child.communicate(timeout=max(
                    0.0, timeout - (time.monotonic() - start)))
            except subprocess.TimeoutExpired:
                timed_out = True
                kill_group()
                stdout, stderr = child.communicate()
        else:
            streams = {child.stdout: bytearray(), child.stderr: bytearray()}
            with selectors.DefaultSelector() as selector:
                for stream in streams:
                    os.set_blocking(stream.fileno(), False)
                    selector.register(stream, selectors.EVENT_READ)
                while child.returncode is None or selector.get_map():
                    if child.returncode is None:
                        reap(os.WNOHANG)
                    remaining = timeout - (time.monotonic() - start)
                    if remaining <= 0 and not timed_out:
                        timed_out = True
                        kill_group()
                    for key, _ in selector.select(
                            0.01 if timed_out else max(0.0, min(0.01, remaining))):
                        try:
                            data = os.read(key.fd, 65536)
                        except BlockingIOError:
                            continue
                        if data:
                            streams[key.fileobj].extend(data)
                        else:
                            selector.unregister(key.fileobj)
            # Match communicate(text=True), including universal newlines.
            stdout, stderr = (
                bytes(streams[stream]).decode(stream.encoding, stream.errors)
                .replace('\r\n', '\n').replace('\r', '\n')
                for stream in (child.stdout, child.stderr))
        wall_seconds = time.monotonic() - start
        if timed_out:
            error = subprocess.TimeoutExpired(command, timeout, output=stdout, stderr=stderr)
            error.wall_seconds = wall_seconds
            error.peak_rss_kib = peak_rss_kib
            raise error
        return SimpleNamespace(returncode=child.returncode, stdout=stdout, stderr=stderr,
                               wall_seconds=wall_seconds, peak_rss_kib=peak_rss_kib)
    except BaseException:
        kill_group()
        raise
    finally:
        try:
            if child.returncode is None:
                kill_group()
                if hasattr(os, 'wait4'):
                    reap(0)
                else:
                    child.wait()
        finally:
            child.stdout.close()
            child.stderr.close()


def material(name, alpha):
    def table(columns):
        return dict(temperatures=[300], columns={k: [v] for k, v in columns.items()},
                    interpolation='constant', extrapolation='clamp')
    return dict(id=name, schema_version='1', unit_system='SI', model='thermo_elastic',
                density=2000, conductivity=2,
                elastic=dict(symmetry='isotropic', table=table(dict(E=25e9, nu=.3))),
                thermal_expansion=dict(symmetry='isotropic', cte_type='tangent',
                                       stress_free_temperature=300,
                                       table=table(dict(alpha=alpha))),
                provenance=dict(source_type='illustrative', confidence='illustrative'))


def layer(name, thickness, mat=None, regions=None, minimum=1):
    result = dict(name=name, kind='Explicit', thickness=thickness,
                  n_elem_min=minimum, grading=1)
    if mat is not None:
        result['material'] = mat
    if regions is not None:
        result['regions'] = regions
    return result


def region(name, ring, mat):
    return dict(name=name, body=name, material=mat,
                footprint=dict(box=[min(p[0] for p in ring), min(p[1] for p in ring),
                                    max(p[0] for p in ring), max(p[1] for p in ring)],
                               polygon=ring))


def near(actual, expected, tolerance, context):
    error = abs(actual - expected) / abs(expected)
    assert math.isfinite(actual) and error <= tolerance, (
        context, actual, expected, error, tolerance)
    print(f'{context}: actual={actual:.17g} relative_error={error:.17g}', flush=True)
    return error


def bits(value):
    return struct.pack('>d', float(value))


def exact_convex(actual, reference):
    assert actual['inputs'] == reference['inputs'], 'convex comparison inputs changed'
    assert actual['family'] == reference['family'], 'comparison physics changed'
    names = ('T_max', 'warpage_pv')
    for name in names:
        reference_bits = reference['summary_bits'].get(name)
        if reference_bits is None:
            # Older FVM snapshots retain warpage only in the numeric summary.
            reference_bits = bits(reference['summary'][name]).hex()
        assert actual['summary_bits'][name] == reference_bits, (
            'convex summary differs bitwise', name, actual['summary_bits'][name],
            reference_bits)
    assert actual['mesh_sha256'] == reference['mesh_sha256'], (
        'convex mesh digest changed', actual['mesh_sha256'], reference['mesh_sha256'])
    if actual['family'] == 'fvm':
        assert actual['cell_bits'] == reference['cell_bits'], 'FVM cell fields changed bitwise'
    print(actual['family'] + ' summary bits and mesh_sha256 unchanged', flush=True)
    if actual['family'] == 'fvm':
        print('FVM exported cell fields unchanged bitwise', flush=True)


def read_output(out, family, require_cut=True, region_bodies=True, expect_uncut=False):
    manifest = json.loads((out / 'manifest.json').read_text())
    summary = {entry['name']: entry['value'] for entry in manifest['summary']}
    names = ('T_max', 'warpage_pv')
    for name in names:
        assert math.isfinite(summary[name]), (name, summary)
    if family == 'fem':
        assert summary['warpage_pv'] > 0, summary
    # Material IDs follow stack registration: solid=1, void=2,
    # lid_material=3, other_material=4. Distinct materials identify bodies.
    cells = {3: {}, 4: {}}
    cell_bits = {}
    with h5py.File(out / 'out/step-0.vtkhdf') as file:
        vtk = file['VTKHDF']
        if require_cut or expect_uncut:
            cut_cells = 0
            for block in ('hex', 'cut'):
                if block not in vtk:
                    continue
                group = vtk[block]
                ncell = int(sum(group['NumberOfCells'][:]))
                kinds = group['CellData/cell_kind'][:]
                assert len(kinds) == ncell, (block, len(kinds), ncell)
                assert np.all(np.isin(kinds, [0, 1])), (block, kinds)
                cut_cells += int(np.count_nonzero(kinds == 1))
            if require_cut:
                assert cut_cells > 0, 'body-only path returned early: no exported cut cells'
            if expect_uncut:
                assert cut_cells == 0, 'empty region geometry unexpectedly exported cut cells'
        if family == 'fvm':
            for block in ('hex', 'cut'):
                if block not in vtk:
                    assert block == 'cut', block
                    continue
                group = vtk[block]
                ncell = int(sum(group['NumberOfCells'][:]))
                data = group['CellData']
                assert 'volume' in data, (block, 'FVM must export CellData/volume')
                volumes = data['volume'][:]
                assert len(volumes) == ncell, (block, len(volumes), ncell)
                assert np.all(np.isfinite(volumes)) and np.all(volumes > 0), (block, volumes)
                # Counts describe concatenated MPI partitions. Metadata and physical
                # volumes have one row per exported cell; never infer polyhedron
                # volumes from an eight-node or coordinate-bounding-box formula.
                for key in ('layer_id', 'material_id', 'elem_gid'):
                    assert len(data[key]) == ncell, (block, key)
                cell_bits[block] = {key: data[key][:].tolist()
                                    for key in ('layer_id', 'material_id', 'elem_gid')}
                cell_bits[block]['volume'] = [bits(v).hex() for v in volumes]
                for lid, mat, gid, volume in zip(data['layer_id'][:], data['material_id'][:],
                                                data['elem_gid'][:], volumes):
                    if region_bodies and int(lid) == 2:
                        assert int(mat) in cells, ('unexpected lidl body material', mat)
                        # Keep all pieces for a parent GID. Sorted bit lists ignore
                        # only output order; summing would hide body-dispatch errors.
                        cells[int(mat)].setdefault(int(gid), []).append(float(volume))
    totals = {mat: math.fsum(v for pieces in rows.values() for v in pieces)
              for mat, rows in cells.items()}
    signatures = {mat: {gid: sorted(bits(v) for v in pieces) for gid, pieces in rows.items()}
                  for mat, rows in cells.items()}
    print(json.dumps(dict(family=family, summary=summary, volumes=totals,
                          mesh=manifest.get('mesh', {})), sort_keys=True), flush=True)
    snapshot = dict(family=family, summary=summary,
                    summary_bits={name: bits(summary[name]).hex() for name in names},
                    mesh_sha256=manifest.get('mesh', {}).get('mesh_sha256'), volumes=totals)
    if family == 'fvm':
        snapshot['cell_bits'] = cell_bits
    snapshot['inputs'] = {name: json.loads((out.parent / (name + '.json')).read_text())
                          for name in ('case', 'stack', 'materials', 'profile')}
    return summary, totals, signatures, snapshot


class Acceptance:
    def __init__(self, root, executable, mpiexec):
        self.root, self.executable, self.mpiexec = root, executable, mpiexec
        self.results = {'fem': {}, 'fvm': {}}
        self.case = dict(
            schema='chipcae.case/1.0', stack=dict(ref='stack.json'),
            materials=dict(ref='materials.json'),
            mesh=dict(type='aligned_cartesian_cut', nx=8, ny=8, levels=1,
                      min_elems_per_layer=1, max_ratio=10),
            physics=[dict(id='thermal', solver='fem.conduction', mode='steady'),
                     dict(id='mech', solver='fem.solid', temp_from='thermal', T_ref=300)],
            loads=[dict(type='fixed_temperature', target='face:zmin', T=300),
                   dict(type='convection', target='layer:lidl', h=1000, T_inf=350)],
            constraints=dict(rigid='3-2-1'),
            solver=dict(linear=dict(preconditioner='direct', rtol=1e-12)),
            output=dict(format='vtkhdf', fields=['T', 'U', 'layer_id', 'material_id',
                                               'cell_kind', 'elem_gid']))
        self.materials = dict(
            schema='chipcae.material_library/1',
            materials=[material('solid', 1e-5), material('lid_material', 2e-5),
                       material('other_material', 3e-5)])

    def run(self, name, ring, ranks=1, other=False, thickness=.0005, negative=False,
            target_box=None, material_layer=False, family='fem', outline_only=False,
            cut_as_hex=False, preconditioner=None):
        assert family in ('fem', 'fvm'), family
        try:
            timeout = region_union_run_timeout(name)
        except ValueError as error:
            raise SystemExit(str(error)) from error
        folder = self.root / name
        folder.mkdir()
        case = copy.deepcopy(self.case)
        if family == 'fvm':
            case['physics'] = [dict(id='thermal', solver='fvm.conduction', mode='steady')]
            case['solver']['linear'].pop('preconditioner')
            if preconditioner is not None:
                case['solver']['linear']['preconditioner'] = preconditioner
            case['output']['fields'] = ['T', 'layer_id', 'material_id', 'cell_kind',
                                         'elem_gid', 'volume']
        if other:
            # Feature-aligned mixed bodies need 80 x 80 x 3 cells at this
            # resolution, within the default 50,000-cell hierarchy budget.
            case['mesh'].update(nx=2, ny=2)
        regions = [] if ring is None else [region('lid', ring, 'lid_material')]
        if target_box is not None:
            regions[0]['footprint']['box'] = target_box
        if other:
            regions.append(region('other', OTHER, 'other_material'))
        stack = dict(id='synthetic-region-piece-union', unit='m',
                     outline=dict(box=[0, 0, .02, .02]), symmetry='none', package_type='FCBGA',
                     layers=[layer('base', .001, 'solid', minimum=2),
                             layer('lidl', thickness, regions=regions or None)])
        if material_layer:
            stack['layers'][1]['material'] = 'solid'
        elif ring is None:
            stack['layers'][1]['material'] = 'lid_material'
        if outline_only:
            assert ring is None
            stack['outline']['polygon'] = SQUARE
        for key, data in [('stack', stack), ('case', case), ('materials', self.materials),
                          ('profile', dict(schema='chipcae.run_profile/1.0', ranks=ranks,
                                           backend='cpu', gpus=0))]:
            (folder / (key + '.json')).write_text(json.dumps(data))
        out = folder / 'out'
        command = [self.executable, '--case', str(folder / 'case.json'),
                   '--profile', str(folder / 'profile.json'), '--out', str(out)]
        if cut_as_hex:
            command += ['--cut-output', 'hex']
        if ranks > 1:
            command = [self.mpiexec, '-np', str(ranks), *command]
        env = dict(os.environ, OMPI_ALLOW_RUN_AS_ROOT='1', OMPI_ALLOW_RUN_AS_ROOT_CONFIRM='1',
                   OMP_NUM_THREADS='2', OPENBLAS_NUM_THREADS='1', OMP_PROC_BIND='false')
        print('COMMAND ' + shlex.join(command), flush=True)
        try:
            result = region_union_run_process(command, timeout, env)
        except subprocess.TimeoutExpired as error:
            rss = error.peak_rss_kib
            print(f'{name}: wall_seconds={error.wall_seconds:.9f} '
                  f'peak_rss_kib={rss if rss is not None else "unknown"}', flush=True)
            raise
        elapsed = result.wall_seconds
        rss = result.peak_rss_kib
        print(f'{name}: wall_seconds={elapsed:.9f} '
              f'peak_rss_kib={rss if rss is not None else "unknown"}', flush=True)
        if hasattr(self, 'evidence'):
            saved = self.evidence / name
            saved.mkdir(parents=True, exist_ok=True)
            (saved / 'stderr.txt').write_text(result.stderr)
            (saved / 'stdout.txt').write_text(result.stdout)
            for source in [*folder.glob('*.json'), out / 'manifest.json', out / 'events.bin']:
                if source.is_file():
                    (saved / source.name).write_bytes(source.read_bytes())
        tail = '\n'.join(result.stderr.splitlines()[-20:])
        print(f'{name}: exit={result.returncode}\n{tail}', flush=True)
        assert 'pending cut cell without cut planes' not in result.stderr, (name, tail)
        if material_layer:
            assert result.returncode == 13, (name, result.returncode, tail)
            assert not list(out.rglob('manifest.json')), name
            assert 'internal material cuts are not supported' in result.stderr, (name, tail)
            return None
        if negative:
            assert result.returncode == 13, (name, result.returncode, tail)
            assert not list(out.rglob('manifest.json')), name
            assert 'lid: self-intersecting polygon' in result.stderr, (name, tail)
            assert 'outline.unsupported' not in result.stderr, (name, tail)
            return None
        if family == 'fvm':
            assert 'map::at' not in result.stderr, (name, tail)
        assert result.returncode == 0, (name, result.returncode, tail)
        output = read_output(out, family, require_cut=ring is not None or outline_only,
                             region_bodies=ring is not None,
                             expect_uncut=ring is None and not outline_only)
        output[3]['wall_seconds'] = elapsed
        self.results[family][name] = output[3]
        return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('executable')
    parser.add_argument('mpiexec')
    parser.add_argument('source', type=Path)
    parser.add_argument('--fvm-baselines-only', action='store_true',
                        help='run the mandatory no-region/outline-only main regression gates')
    parser.add_argument('--baseline-output', type=Path,
                        default=Path.cwd() / 'region-piece-union-baselines.json')
    parser.add_argument('--convex-reference', type=Path,
                        default=os.environ.get('CHIPCAE_REGION_UNION_CONVEX_REFERENCE') or None,
                        help='saved FEM/FVM baselines; never regenerated as expectations')
    parser.add_argument('--main-executable',
                        default=os.environ.get('CHIPCAE_REGION_UNION_MAIN_EXECUTABLE') or None,
                        help='main executable built at --comparison-base, with the same toolchain')
    parser.add_argument('--comparison-base',
                        default=os.environ.get('CHIPCAE_REGION_UNION_COMPARISON_BASE') or None,
                        help='common main SHA for pre/post-change comparison')
    args = parser.parse_args()
    if sys.platform == 'darwin' and (
            not args.main_executable or not Path(args.main_executable).is_file()
            or not os.access(args.main_executable, os.X_OK)):
        parser.error('macOS requires --main-executable (or '
                     'CHIPCAE_REGION_UNION_MAIN_EXECUTABLE) to be an existing executable file')
    if args.comparison_base is None:
        try:
            base = subprocess.run(['git', '-C', str(args.source), 'merge-base', 'HEAD', 'origin/main'],
                                  capture_output=True, text=True, timeout=10, check=False)
            if base.returncode == 0:
                args.comparison_base = base.stdout.strip()
        except OSError:
            pass  # Exported source trees can supply --comparison-base explicitly.
    if args.main_executable:
        assert args.comparison_base, 'main comparison requires the common main SHA'
        assert Path(args.main_executable).resolve() != Path(args.executable).resolve(), (
            'main reference must be a separately built executable')
    reference = None
    if args.convex_reference is not None:
        assert args.convex_reference.resolve() != args.baseline_output.resolve(), (
            'baseline output must not overwrite the pre-change reference')
        reference = json.loads(args.convex_reference.read_text())
        assert args.comparison_base and reference['base'] == args.comparison_base, (
            'pre/post-change runs must declare the same main base')
    args.baseline_output.parent.mkdir(parents=True, exist_ok=True)
    baselines = dict(base=args.comparison_base, cases={})
    failures = []

    def attempt(name, function):
        try:
            function()
            print(f'PASS {name}', flush=True)
        except (AssertionError, OSError, ValueError, KeyError, subprocess.TimeoutExpired) as error:
            failures.append(f'{name}: {error}')
            print(f'FAIL {name}: {error}', flush=True)

    with tempfile.TemporaryDirectory(prefix='region-piece-union-') as tmp:
        t = Acceptance(Path(tmp), args.executable, args.mpiexec)
        t.evidence = args.baseline_output.parent / 'region-piece-union-evidence'

        def baseline(name, ring, outline_only=False, family='fem'):
            key = name if family == 'fem' else 'fvm-' + name
            actual = t.run(name + '-baseline-' + family, ring,
                           outline_only=outline_only, family=family, preconditioner='jacobi')
            baselines['cases'][key] = actual[3]
            if family == 'fvm':
                check_exact_convex_rejects_changes(actual[3])
            # Save successful cases immediately, even when another case fails.
            args.baseline_output.parent.mkdir(parents=True, exist_ok=True)
            args.baseline_output.write_text(json.dumps(baselines, sort_keys=True, indent=2) + '\n')
            events = Path(tmp) / (name + '-baseline-' + family) / 'out/events.bin'
            if events.is_file():
                args.baseline_output.with_name(key + '.events.bin').write_bytes(events.read_bytes())
            repeat = t.run(name + '-repeat-' + family, ring,
                           outline_only=outline_only, family=family, preconditioner='jacobi')
            exact_convex(repeat[3], actual[3])
            third = t.run(name + '-third-' + family, ring,
                          outline_only=outline_only, family=family, preconditioner='jacobi')
            exact_convex(third[3], actual[3])
            walls = sorted(run[3]['wall_seconds'] for run in (actual, repeat, third))
            baselines['cases'][key]['wall_seconds_median'] = walls[1]
            args.baseline_output.write_text(json.dumps(baselines, sort_keys=True, indent=2) + '\n')
            if name in ('no-region', 'outline-only'):
                if args.main_executable:
                    main_t = Acceptance(Path(tmp), args.main_executable, args.mpiexec)
                    main_t.evidence = t.evidence
                    main_run = main_t.run(name + '-main-' + family, ring,
                                          outline_only=outline_only, family=family,
                                          preconditioner='jacobi')
                    payload = dict(comparison_base=args.comparison_base or '')
                    for side, executable, run, run_name in (
                            ('current', args.executable, actual, name + '-baseline-' + family),
                            ('main', args.main_executable, main_run, name + '-main-' + family)):
                        manifest = json.loads((Path(tmp) / run_name / 'out/manifest.json').read_text())
                        entries = {entry['name']: entry for entry in manifest['summary']}
                        payload[side + '_executable'] = executable
                        payload[side + '_summary'] = {
                            entry['name']: entry['value'] for entry in manifest['summary']}
                        payload[side + '_summary_bits'] = {
                            field: bits(run[3]['summary'][field]).hex()
                            for field in ('T_max', 'warpage_pv', 'U_mag_max')}
                        payload[side + '_mesh_sha256'] = run[3]['mesh_sha256']
                        payload[side + '_warpage_method'] = entries.get('warpage_pv', {}).get(
                            'method', '')
                        payload[side + '_U_mag_method'] = entries.get('U_mag_max', {}).get(
                            'method', '')
                    print('MAIN_REF_COMPARE ' + json.dumps(payload, sort_keys=True), flush=True)
                    exact_convex(actual[3], main_run[3])
                else:
                    assert reference is not None, (
                        'mandatory main comparison requires --main-executable or '
                        '--convex-reference', name)
                    exact_convex(actual[3], reference['cases'][key])
            elif reference is not None:
                exact_convex(actual[3], reference['cases'][key])
            else:
                print(f'未执行: {name} pre/post comparison requires --convex-reference', flush=True)

        if args.fvm_baselines_only:
            attempt('no-region FVM bitwise baseline', lambda: baseline(
                'no-region', None, family='fvm'))
            attempt('outline-only FVM bitwise baseline', lambda: baseline(
                'outline-only', None, True, family='fvm'))
            assert not failures, '\n'.join(failures)
            return

        # Keep independent gates so an unimplemented void-region loader cannot
        # hide the L-positive or self-intersection diagnostic acceptance failures.
        attempt('no-region FEM bitwise baseline', lambda: baseline('no-region', None))
        attempt('outline-only FEM bitwise baseline', lambda: baseline('outline-only', None, True))
        attempt('convex FEM bitwise baseline (main plus R1)', lambda: baseline('convex', SQUARE))
        attempt('no-region FVM bitwise baseline', lambda: baseline('no-region', None, family='fvm'))
        attempt('outline-only FVM bitwise baseline', lambda: baseline(
            'outline-only', None, True, family='fvm'))
        attempt('convex FVM bitwise baseline (main plus R1/R2)', lambda: baseline(
            'convex', SQUARE, family='fvm'))

        def convex_volume():
            convex = t.run('convex-fvm', SQUARE, family='fvm')
            near(convex[1][3], 1.28e-7, 1e-10, 'convex FVM volume m^3')
        attempt('convex FVM volume', convex_volume)

        l_summaries = {}

        def l_fem():
            one = t.run('L-fem-np1', L_SHAPE)
            l_summaries['fem'] = one[0]
            two = t.run('L-fem-np2', L_SHAPE, ranks=2)
            for key in ('T_max', 'warpage_pv'):
                near(two[0][key], one[0][key], 1e-9, 'FEM MPI ' + key)

        def l_fvm():
            one = t.run('L-fvm-np1', L_SHAPE, family='fvm')
            l_summaries['fvm'] = one[0]
            near(one[1][3], 9.9875e-8, 1e-10, 'L FVM volume m^3')
            two = t.run('L-fvm-np2', L_SHAPE, ranks=2, family='fvm')
            near(two[1][3], one[1][3], 1e-9, 'FVM MPI region volume')
            reverse = t.run('L-fvm-reverse', list(reversed(L_SHAPE)), family='fvm')
            near(reverse[1][3], one[1][3], 1e-12, 'FVM reversed winding volume')
            as_hex = t.run('L-fvm-as-hex', L_SHAPE, family='fvm', cut_as_hex=True)
            near(as_hex[1][3], 9.9875e-8, 1e-10, 'L FVM hex-export volume m^3')
            assert not as_hex[3]['cell_bits'].get('cut', {}).get('volume', []), (
                'hex fallback must store cut cells in the hex block')

        def mixed(ring, volume, thickness, name):
            # Identical footprint boxes preserve axes/GIDs in the convex control.
            common_box = region('lid', ring, 'lid_material')['footprint']['box']
            actual = t.run(name, ring, other=True, thickness=thickness,
                           target_box=common_box, family='fvm')
            control = t.run(name + '-convex', SQUARE, other=True, thickness=thickness,
                            target_box=common_box, family='fvm')
            near(actual[1][3], volume, 1e-12, name + ' target volume')
            near(control[1][3], .016 ** 2 * thickness, 1e-12,
                 name + ' convex target volume')
            for output in (actual, control):
                same_layer = output[3]['inputs']['stack']['layers'][1]['regions']
                assert {r['body'] for r in same_layer} == {'lid', 'other'}, same_layer
            for label, output in [('actual', actual), ('convex control', control)]:
                near(output[1][4], 1e-6 * thickness, 1e-12, name + ' other volume ' + label)
            assert actual[2][4] and actual[2][4] == control[2][4], (
                name, 'other-body parent GIDs and per-piece volume bits changed',
                actual[2][4], control[2][4])
            print(name + ': other-body parent GIDs and all volume bits unchanged', flush=True)

        def fixture_mixed():
            fixture = args.source / 'tests/contract/fixtures/cutgeom-nc-1.0/l_shape'
            data = json.loads((fixture / 'input.json').read_text())
            ring = [[float(v) for v in p] for p in data['outline']]
            expected = json.loads((fixture / 'expected.json').read_text())
            thickness = float(data['mesh_box'][1][2]) - float(data['mesh_box'][0][2])
            mixed(ring, float(expected['volume']), thickness, 'fixture-L-mixed')

        def fixture_volumes():
            errors = {}

            def fixture_volume(name):
                fixture = args.source / 'tests/contract/fixtures/cutgeom-nc-1.0' / name
                data = json.loads((fixture / 'input.json').read_text())
                expected = json.loads((fixture / 'expected.json').read_text())
                ring = [[float(v) for v in p] for p in data['outline']]
                thickness = float(data['mesh_box'][1][2]) - float(data['mesh_box'][0][2])
                output = t.run('fixture-' + name, ring, thickness=thickness, family='fvm')
                errors[name] = near(output[1][3], float(expected['volume']), 1e-12,
                                    name + ' CLI fixture volume')

            for name in ('l_shape', 'v_shape', 'r_shape', 'l1_corner'):
                attempt(name + ' CLI fixture volume', lambda name=name: fixture_volume(name))
            assert len(errors) == 4, ('missing fixture volumes', errors)
            maximum = max(errors.values())
            print(f'CLI four-fixture maximum relative error={maximum:.17g}', flush=True)
            assert maximum <= 1e-12, errors

        def compare_l_physics():
            assert set(l_summaries) == {'fem', 'fvm'}, ('missing L physics result', l_summaries)
            comparison = {}
            for key in ('T_max', 'warpage_pv'):
                fem, fvm = l_summaries['fem'][key], l_summaries['fvm'][key]
                assert math.isfinite(fem) and math.isfinite(fvm), (key, fem, fvm)
                comparison[key] = dict(fem=fem, fvm=fvm, difference=fvm - fem)
            print('实测 L FEM/FVM comparison (record only): ' +
                  json.dumps(comparison, sort_keys=True), flush=True)
            args.baseline_output.with_name('region-piece-union-physics-comparison.json').write_text(
                json.dumps(comparison, sort_keys=True, indent=2) + '\n')

        attempt('L FEM MPI/temperature/warpage', l_fem)
        attempt('L FVM MPI/winding/early-return/volume', l_fvm)
        attempt('L FEM/FVM temperature and warpage comparison', compare_l_physics)
        attempt('four CLI fixture volumes and maximum relative error', fixture_volumes)
        attempt('mixed analytic L', lambda: mixed(L_SHAPE, 9.9875e-8, .0005, 'L-mixed'))
        attempt('mixed fixture L', fixture_mixed)
        attempt('material-layer polygon remains unsupported', lambda: t.run(
            'material-layer', SQUARE, material_layer=True))
        attempt('bow-tie diagnostic', lambda: t.run('bow-tie', BOW_TIE, negative=True))
        attempt('nondegenerate self-intersection diagnostic', lambda: t.run(
            'asymmetric-bow-tie', ASYMMETRIC_BOW_TIE, negative=True))
        # FEM summary and FVM volume snapshots remain separate, including the
        # measured L temperatures, without making cross-family accuracy a gate.
        for family, snapshots in t.results.items():
            args.baseline_output.with_name('region-piece-union-' + family + '.json').write_text(
                json.dumps(snapshots, sort_keys=True, indent=2) + '\n')
    assert not failures, '\n'.join(failures)


class BaselinePolicyAcceptance(unittest.TestCase):
    """Exercise the real argument parsing and baseline selection without a solver."""

    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='baseline-policy-')
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.current = self.root / 'current-solver'
        self.reference_exe = self.root / 'main-solver'
        for executable in (self.current, self.reference_exe):
            executable.write_text('#!/bin/sh\nexit 0\n')
            executable.chmod(0o755)
        self.base = 'a' * 40
        self.output = self.root / 'output' / 'baselines.json'
        self.saved = self.root / 'saved.json'
        self.calls = []
        # Keep Acceptance.run's input writes and snapshot selection real. Only the
        # external solver and its file readback are replaced for policy tests.
        # Direct globals patches also work for unregistered importlib modules.
        for context in (patch.dict(globals(), region_union_run_process=Mock(side_effect=self.process)),
                        patch.dict(globals(), read_output=Mock(side_effect=self.readback)),
                        patch.dict(os.environ, {}, clear=True),
                        patch('sys.stdout', new_callable=io.StringIO)):
            context.start()
            self.addCleanup(context.stop)
        # Generate a valid saved reference with the real synthetic input builder.
        acceptance = Acceptance(self.root, str(self.current), 'unused-mpiexec')
        cases = {}
        for name in ('no-region', 'outline-only'):
            cases['fvm-' + name] = acceptance.run(
                'saved-' + name, None, family='fvm', outline_only=name == 'outline-only',
                preconditioner='jacobi')[3]
        self.saved.write_text(json.dumps(dict(base=self.base, cases=cases)))
        self.calls.clear()

    def process(self, command, timeout, env):
        self.calls.append(command)
        return SimpleNamespace(returncode=0, stdout='', stderr='',
                               wall_seconds=0.01, peak_rss_kib=1)

    def readback(self, out, family, **kwargs):
        summary = dict(T_max=300.0, warpage_pv=0.0, U_mag_max=0.0)
        out.mkdir(parents=True, exist_ok=True)
        (out / 'manifest.json').write_text(json.dumps(dict(
            summary=[dict(name=name, value=value) for name, value in summary.items()])))
        snapshot = dict(family=family, summary=summary,
                        summary_bits={key: bits(value).hex() for key, value in summary.items()},
                        mesh_sha256='synthetic-mesh', volumes={3: 0.0, 4: 0.0},
                        cell_bits={'hex': dict(layer_id=[1], material_id=[1], elem_gid=[0],
                                               volume=[bits(1.0).hex()])},
                        inputs={name: json.loads((out.parent / (name + '.json')).read_text())
                                for name in ('case', 'stack', 'materials', 'profile')})
        return summary, snapshot['volumes'], {3: {}, 4: {}}, snapshot

    def invoke(self, platform, options=()):
        argv = ['test_region_piece_union.py', str(self.current), 'unused-mpiexec',
                str(self.root), '--comparison-base', self.base,
                '--convex-reference', str(self.saved), '--baseline-output', str(self.output),
                *options]
        with patch.object(sys, 'argv', argv), patch.object(sys, 'platform', platform):
            main()

    def test_mac_requires_usable_main_before_output_or_solver(self):
        for mode in ((), ('--fvm-baselines-only',)):
            for source in ('environment', 'argument'):
                invalid_references = (None, '', str(self.root / 'missing'), str(self.saved),
                                      str(self.root))
                for index, invalid in enumerate(invalid_references):
                    with self.subTest(mode=mode, source=source, reference=invalid):
                        options = list(mode)
                        os.environ.pop('CHIPCAE_REGION_UNION_MAIN_EXECUTABLE', None)
                        if invalid is not None:
                            if source == 'environment':
                                os.environ['CHIPCAE_REGION_UNION_MAIN_EXECUTABLE'] = invalid
                            else:
                                options += ['--main-executable', invalid]
                        name = f'rejected-{bool(mode)}-{source}-{index}'
                        self.output = self.root / name / 'baselines.json'
                        self.calls.clear()
                        # A sentinel prevents entering any expensive full-mode gate
                        # when the missing preflight check incorrectly accepts input.
                        solver = Mock(side_effect=RuntimeError('solver reached'))
                        with patch.dict(globals(), region_union_run_process=solver):
                            try:
                                self.invoke('darwin', options)
                            except (AssertionError, SystemExit) as error:
                                if isinstance(error, SystemExit):
                                    self.assertNotIn(error.code, (None, 0, 77))
                            except RuntimeError:
                                self.fail('macOS accepted an unusable main and reached the solver')
                            else:
                                self.fail('macOS accepted an unusable main')
                            solver.assert_not_called()
                        self.assertFalse(self.output.parent.exists(),
                                         'invalid main must fail before creating output directories')

    def test_main_output_takes_precedence_over_saved_reference(self):
        stored = json.loads(self.saved.read_text())
        for snapshot in stored['cases'].values():
            snapshot['mesh_sha256'] += '-different-saved-mesh'
        self.saved.write_text(json.dumps(stored))
        for platform in ('darwin', 'linux'):
            for source in ('argument', 'environment'):
                with self.subTest(platform=platform, source=source):
                    self.calls.clear()
                    os.environ.pop('CHIPCAE_REGION_UNION_MAIN_EXECUTABLE', None)
                    options = ['--fvm-baselines-only']
                    if source == 'argument':
                        options += ['--main-executable', str(self.reference_exe)]
                    else:
                        os.environ['CHIPCAE_REGION_UNION_MAIN_EXECUTABLE'] = str(self.reference_exe)
                    self.invoke(platform, options)
                    self.assertEqual([command[0] for command in self.calls],
                                     [str(self.current)] * 3 + [str(self.reference_exe)] +
                                     [str(self.current)] * 3 + [str(self.reference_exe)])

    def test_different_main_output_fails_even_when_saved_reference_matches(self):
        def different_main(out, family, **kwargs):
            result = self.readback(out, family, **kwargs)
            if '-main-' in out.parent.name:
                result[3]['mesh_sha256'] += '-different-main-mesh'
            return result

        with patch.dict(globals(), read_output=Mock(side_effect=different_main)):
            with self.assertRaisesRegex(AssertionError, 'convex mesh digest changed'):
                self.invoke('darwin', ['--fvm-baselines-only', '--main-executable',
                                       str(self.reference_exe)])
        self.assertEqual([command[0] for command in self.calls].count(str(self.reference_exe)), 2)

    def test_different_main_prints_diagnostics_and_still_fails(self):
        expected_keys = {
            'comparison_base', 'current_executable', 'main_executable',
            'current_summary', 'main_summary', 'current_summary_bits', 'main_summary_bits',
            'current_mesh_sha256', 'main_mesh_sha256', 'current_warpage_method',
            'main_warpage_method', 'current_U_mag_method', 'main_U_mag_method',
        }
        # Keep summary order different from the requested field order: methods
        # must be looked up by name, and the extra entry must survive readback.
        fixtures = {
            'no-region': dict(
                summary=dict(T_max=300.0, warpage_pv=0.0, U_mag_max=0.125, extra_metric=7.0),
                current_entries=[
                    dict(name='extra_metric', value=7.0),
                    dict(name='U_mag_max', value=0.125, method='current no-region U'),
                    dict(name='T_max', value=300.0),
                    dict(name='warpage_pv', value=0.0, method='current no-region warpage')],
                main_entries=[
                    dict(name='warpage_pv', value=0.0),
                    dict(name='T_max', value=math.nextafter(300.0, math.inf)),
                    dict(name='U_mag_max', value=0.125, method='main no-region U'),
                    dict(name='extra_metric', value=7.0)],
                current_mesh='no-region-mesh', main_mesh='no-region-mesh',
                current_warpage='current no-region warpage', main_warpage='',
                current_U='current no-region U', main_U='main no-region U'),
            'outline-only': dict(
                summary=dict(T_max=320.0, warpage_pv=0.0, U_mag_max=0.25, extra_metric=11.0),
                current_entries=[
                    dict(name='U_mag_max', value=0.25),
                    dict(name='extra_metric', value=11.0),
                    dict(name='warpage_pv', value=0.0, method='current outline warpage'),
                    dict(name='T_max', value=320.0)],
                # An absent entry, as well as an absent method above, yields ''.
                main_entries=[
                    dict(name='extra_metric', value=11.0),
                    dict(name='T_max', value=math.nextafter(320.0, math.inf)),
                    dict(name='U_mag_max', value=0.25, method='main outline U')],
                current_mesh='outline-mesh', main_mesh=None,
                current_warpage='current outline warpage', main_warpage='',
                current_U='', main_U='main outline U'),
        }
        stored = json.loads(self.saved.read_text())
        for name, fixture in fixtures.items():
            snapshot = stored['cases']['fvm-' + name]
            snapshot['summary'] = fixture['summary']
            snapshot['summary_bits'] = {key: struct.pack('>d', value).hex()
                                        for key, value in fixture['summary'].items()}
            snapshot['mesh_sha256'] = fixture['current_mesh']
            snapshot['inputs']['case']['solver']['linear']['preconditioner'] = 'jacobi'
        self.saved.write_text(json.dumps(stored))

        def different_main(out, family, **kwargs):
            result = self.readback(out, family, **kwargs)
            name = 'outline-only' if out.parent.name.startswith('outline-only-') else 'no-region'
            fixture = fixtures[name]
            is_main = '-main-' in out.parent.name
            summary = dict(fixture['summary'])
            if is_main:
                summary['T_max'] = math.nextafter(summary['T_max'], math.inf)
            result[0].update(summary)
            result[3]['summary_bits'].update(
                {key: bits(value).hex() for key, value in summary.items()})
            result[3]['mesh_sha256'] = fixture['main_mesh' if is_main else 'current_mesh']
            (out / 'manifest.json').write_text(json.dumps(dict(
                summary=fixture['main_entries' if is_main else 'current_entries'])))
            return result

        for platform in ('linux', 'darwin'):
            with self.subTest(platform=platform):
                self.calls.clear()
                self.output = self.root / platform / 'baselines.json'
                with patch('sys.stdout', new_callable=io.StringIO) as stdout, \
                        patch.dict(globals(), read_output=Mock(side_effect=different_main)):
                    with self.assertRaisesRegex(AssertionError, 'convex summary differs bitwise'):
                        self.invoke(platform, ['--fvm-baselines-only', '--main-executable',
                                               str(self.reference_exe)])
                self.assertEqual([command[0] for command in self.calls],
                                 [str(self.current)] * 3 + [str(self.reference_exe)] +
                                 [str(self.current)] * 3 + [str(self.reference_exe)])
                actual = json.loads(self.output.read_text())
                for name in fixtures:
                    key = 'fvm-' + name
                    exact_convex(actual['cases'][key], stored['cases'][key])
                lines = stdout.getvalue().splitlines()
                diagnostics = [(index, line) for index, line in enumerate(lines)
                               if line.startswith('MAIN_REF_COMPARE ')]
                failures = [(index, line) for index, line in enumerate(lines)
                            if line.startswith('FAIL ')]
                self.assertEqual(len(failures), 2, stdout.getvalue())
                for name, (_, failure) in zip(fixtures, failures):
                    self.assertTrue(failure.startswith(f'FAIL {name} FVM bitwise baseline:'))
                    self.assertIn('convex summary differs bitwise', failure)
                self.assertFalse(any(line.startswith('PASS ') for line in lines),
                                 'a saved-reference fallback must not hide the main mismatch')
                self.assertEqual(len(diagnostics), 2, stdout.getvalue())
                for (name, fixture), (position, line), (fail_position, _) in zip(
                        fixtures.items(), diagnostics, failures):
                    self.assertLess(position, fail_position)
                    if name == 'outline-only':
                        self.assertGreater(position, failures[0][0])
                    payload = json.loads(line.removeprefix('MAIN_REF_COMPARE '))
                    self.assertEqual(set(payload), expected_keys)
                    self.assertEqual(payload['comparison_base'], self.base)
                    self.assertEqual(payload['current_executable'], str(self.current))
                    self.assertEqual(payload['main_executable'], str(self.reference_exe))
                    for side in ('current', 'main'):
                        summary = dict(fixture['summary'])
                        if side == 'main':
                            summary['T_max'] = math.nextafter(summary['T_max'], math.inf)
                        expected_summary = dict(summary)
                        if side == 'main' and name == 'outline-only':
                            del expected_summary['warpage_pv']
                        self.assertEqual(payload[side + '_summary'], expected_summary)
                        for field in ('T_max', 'warpage_pv', 'U_mag_max'):
                            self.assertEqual(payload[side + '_summary_bits'][field],
                                             struct.pack('>d', summary[field]).hex())
                        self.assertEqual(payload[side + '_mesh_sha256'], fixture[side + '_mesh'])
                        self.assertEqual(payload[side + '_warpage_method'],
                                         fixture[side + '_warpage'])
                        self.assertEqual(payload[side + '_U_mag_method'], fixture[side + '_U'])

    def test_repeat_and_third_runs_are_compared_bitwise(self):
        for stage in ('repeat', 'third'):
            with self.subTest(stage=stage):
                def changed_repeat(out, family, **kwargs):
                    result = self.readback(out, family, **kwargs)
                    if '-' + stage + '-' in out.parent.name:
                        result[3]['cell_bits']['hex']['volume'][0] = bits(2.0).hex()
                    return result

                with patch.dict(globals(), read_output=Mock(side_effect=changed_repeat)):
                    with self.assertRaisesRegex(AssertionError, 'FVM cell fields changed bitwise'):
                        self.invoke('linux', ['--fvm-baselines-only'])

    def test_same_executable_and_wrong_saved_base_are_rejected(self):
        with self.assertRaisesRegex(AssertionError, 'separately built executable'):
            self.invoke('darwin', ['--fvm-baselines-only', '--main-executable', str(self.current)])
        self.assertFalse(self.calls)
        stored = json.loads(self.saved.read_text())
        stored['base'] = 'b' * 40
        self.saved.write_text(json.dumps(stored))
        with self.assertRaisesRegex(AssertionError, 'same main base'):
            self.invoke('linux', ['--fvm-baselines-only'])
        self.assertFalse(self.calls)

    def test_linux_can_use_saved_reference_without_main(self):
        self.invoke('linux', ['--fvm-baselines-only'])
        self.assertEqual([command[0] for command in self.calls], [str(self.current)] * 6)
        actual = json.loads(self.output.read_text())
        saved = json.loads(self.saved.read_text())
        for name in saved['cases']:
            exact_convex(actual['cases'][name], saved['cases'][name])


def check_exact_convex_rejects_changes(snapshot):
    """Use measured snapshots, never hand-written expected floating-point bits."""
    test = unittest.TestCase()
    for field, replacement in (('inputs', {}), ('family', 'fem'),
                               ('mesh_sha256', snapshot['mesh_sha256'] + '-changed'),
                               ('cell_bits', {})):
        changed = copy.deepcopy(snapshot)
        changed[field] = replacement
        with test.assertRaises(AssertionError, msg=field + ' must compare exactly'):
            exact_convex(changed, snapshot)
    for field in ('T_max', 'warpage_pv'):
        changed = copy.deepcopy(snapshot)
        original = float(snapshot['summary'][field])
        before = int(snapshot['summary_bits'][field], 16)
        adjacent = math.nextafter(original, math.inf)
        if bin(before ^ int(struct.pack('>d', adjacent).hex(), 16)).count('1') != 1:
            adjacent = math.nextafter(original, -math.inf)
        changed['summary'][field] = adjacent
        changed['summary_bits'][field] = struct.pack('>d', adjacent).hex()
        after = int(changed['summary_bits'][field], 16)
        test.assertEqual(bin(before ^ after).count('1'), 1,
                         'measured fixture must allow a one-bit adjacent-value mutation')
        with test.assertRaises(AssertionError, msg=field + ' must reject even one bit'):
            exact_convex(changed, snapshot)


def run_baseline_policy_acceptance():
    # Reuse the existing CTest entry; no extra CLI, registration or full FEM run.
    utility = Path(__file__).resolve().parents[1] / 'integration/fvm_case_e2e/fvm_case_util.py'
    spec = importlib.util.spec_from_file_location('region_union_path_acceptance', utility)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    suite = unittest.TestSuite(unittest.defaultTestLoader.loadTestsFromTestCase(cls)
                               for cls in (BaselinePolicyAcceptance,
                                           module.NormalizePathsAcceptance))
    return unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful()


if __name__ == '__main__':
    if not run_baseline_policy_acceptance():
        raise SystemExit(1)
    main()
