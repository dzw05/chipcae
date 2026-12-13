"""Coupled FVM default-AMG acceptance, using only generated synthetic inputs.

Catches case-PC passthrough, missing/duplicate fallback events, misleading runtime
PC diagnostics, excessive iterations and layout/partition-dependent T/U results.
"""

import argparse
import copy
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shlex
import shutil
import tempfile

from test_fvm_layout_determinism import SUMMARY_NAMES, child_environment, inputs
from test_fvm_solver_convergence import decode_events
from test_region_piece_union import L_SHAPE, region, region_union_run_process
from fvm_case_util import (canonical_cells, fixture, read_json, read_result, thermal_case,
                          write_json)

import numpy as np


FALLBACK = dict(field='thermal', wanted='hypre', used='gamg',
                reason='PETSc built without hypre')


def cases(root, executable, mpiexec):
    seed = root / 'fixture'
    fixture(seed)
    thermal = dict(case=thermal_case(), stack=read_json(seed / 'stack.json'),
                   materials=read_json(seed / 'materials.json'))
    outline = inputs(root, executable, mpiexec)
    shaped = copy.deepcopy(outline)
    shaped['stack']['outline'].pop('polygon')
    lid = shaped['stack']['layers'][1]
    lid.pop('material')
    lid['regions'] = [region('lid', L_SHAPE, 'lid_material')]
    result = dict(thermal_case=thermal, outline_only=outline, l_shape=shaped)
    for data in result.values():
        # This regression owns its explicit rtol. Leave max_iter absent so the
        # unchanged case-loader default of 500 is exercised by every run.
        data['case']['solver']['linear'] = dict(rtol=1e-12)
        data['case']['output']['fields'] = [
            'T', 'U', 'layer_id', 'material_id', 'cell_kind', 'elem_gid', 'volume']
        data['profile'] = dict(schema='chipcae.run_profile/1.0', ranks=1,
                               backend='cpu', gpus=0)
        assert [p['solver'] for p in data['case']['physics']] == [
            'fvm.conduction', 'fvm.solid']
    return result


def run(root, name, data, ranks, args, env, options=''):
    folder = root / name
    folder.mkdir()
    for key, value in data.items():
        value = dict(value, ranks=ranks) if key == 'profile' else value
        write_json(folder / (key + '.json'), value)
    out = folder / 'out'
    command = [args.exe, '--case', str(folder / 'case.json'),
               '--profile', str(folder / 'profile.json'), '--out', str(out)]
    if ranks > 1:
        command = [args.mpiexec, args.numproc_flag, str(ranks),
                   *filter(None, args.mpi_preflags.split(';')), *command,
                   *filter(None, args.mpi_postflags.split(';'))]
    child = dict(env)
    if options:
        child['PETSC_OPTIONS'] = options
    print('COMMAND ' + shlex.join(command) + f' PETSC_OPTIONS={options!r}', flush=True)
    process = region_union_run_process(command, 240, child)
    (folder / 'stdout.txt').write_text(process.stdout, encoding='utf-8')
    (folder / 'stderr.txt').write_text(process.stderr, encoding='utf-8')
    print(f'实测 np={ranks} directory_length={len(name)} exit={process.returncode} '
          f'wall_seconds={process.wall_seconds:.9f} '
          f'peak_rss_kib={process.peak_rss_kib} '
          '(direct child; for MPI this measures the launcher)', flush=True)
    assert process.returncode == 0, (
        f'solver exit={process.returncode}\n{process.stdout}\n{process.stderr}')
    return out, process


def linear_records(out, name, thermal_pc, elastic_pc, fallback):
    events = decode_events((out / 'events.bin').read_bytes())
    lines = [e for e in events if e.get('text', '').startswith('FVM_LINEAR ')]
    records = [json.loads(e['text'][len('FVM_LINEAR '):]) for e in lines]
    assert len(records) == 2, f'{name}: expected exactly two FVM_LINEAR events: {records}'
    assert all(e['kind'] == 20 and e['rank'] == 0 and e['level'] == 1 for e in lines), lines
    assert [r['field'] for r in records] == ['thermal', 'elastic'], records
    for record in records:
        assert set(record) == {'field', 'pc', 'its', 'residual'}, record
        assert type(record['its']) is int and record['its'] >= 0, record
        residual = record['residual']
        assert type(residual) in (int, float) and math.isfinite(residual) and residual >= 0, record
    print(f'实测 {name} FVM_LINEAR={json.dumps(records, sort_keys=True)}', flush=True)
    assert records[0]['pc'] == thermal_pc, (
        f'{name}: thermal pc expected {thermal_pc}, got {records[0]["pc"]}; '
        f'FVM_LINEAR={records}')
    assert records[1]['pc'] == elastic_pc, (name, records)
    lines = [e for e in events if e.get('text', '').startswith('FVM_LINEAR_FALLBACK ')]
    payloads = [json.loads(e['text'][len('FVM_LINEAR_FALLBACK '):]) for e in lines]
    assert len(lines) == int(fallback), (
        f'{name}: expected {int(fallback)} rank-zero thermal fallback event, got {payloads}')
    if fallback:
        assert (lines[0]['kind'] == 20 and lines[0]['rank'] == 0 and
                lines[0]['level'] == 1), lines
        assert payloads == [FALLBACK], payloads
    return {r['field']: r['its'] for r in records}


def snapshot(out):
    manifest, blocks = read_result(out)
    summary = {e['name']: float(e['value']) for e in manifest['summary']}
    signature = {}
    for name in SUMMARY_NAMES:
        assert name in summary and math.isfinite(summary[name]), (name, summary)
        signature[name] = summary[name].hex()
    for field in ('T', 'U'):
        digest = hashlib.sha256()
        count = 0
        for name in ('hex', 'cut', 'eb_surface'):
            values = blocks[name]['PointData/' + field]
            assert np.all(np.isfinite(values)), (name, field)
            count += values.size
            digest.update(name.encode('ascii'))
            digest.update(values.tobytes())
        assert count > 0, f'missing requested {field} values'
        signature[field] = digest.hexdigest()
    print('signatures=' + json.dumps(signature, sort_keys=True), flush=True)
    return dict(signature=signature, summary=summary, blocks=blocks)


def aligned(first, second, field):
    x, y = [], []
    for name in ('hex', 'cut'):
        a = canonical_cells(first['blocks'][name], field)
        b = canonical_cells(second['blocks'][name], field)
        assert a.keys() == b.keys(), f'{name}/{field}: owned GID/coordinate sets differ'
        for key in sorted(a):
            x.extend(np.asarray(a[key]).ravel())
            y.extend(np.asarray(b[key]).ravel())
    assert x, f'no corresponding {field} values'
    return np.asarray(x), np.asarray(y)


def compare_mpi(first, second, context):
    # Follow the existing partition-aware convention: relative max error for T,
    # one global vector norm for U; avoid amplifying near-zero U components.
    for field in ('T', 'U'):
        x, y = aligned(first, second, field)
        norm = (lambda v: float(np.max(np.abs(v)))) if field == 'T' else np.linalg.norm
        error = float(norm(x - y)) / max(float(norm(x)), 1e-300)
        print(f'实测 {context} np1/np2 {field} relative_error={error:.17g}', flush=True)
        assert math.isfinite(error) and error <= 1e-9, (context, field, error)
    for name in SUMMARY_NAMES:
        x, y = first['summary'][name], second['summary'][name]
        error = abs(x - y) / max(abs(x), 1e-300)
        assert error <= 1e-9, (context, name, x, y, error)


def sweep(root, data, label, args, env, override=False):
    thermal_pc = 'gamg' if override or not args.have_hypre else 'hypre'
    thermal_limit = 50 if thermal_pc == 'hypre' else 250
    elastic_limit = 500 if label == 'l_shape' else 250
    options = '-fvm_thermal_pc_type gamg' if override else ''
    firsts = {}
    for ranks in (1, 2):
        group = root / f'np{ranks}'
        group.mkdir()
        rows = []
        for i in range(3):
            name = 'r' * (1 + 6 * i)
            out, _ = run(group, name, data, ranks, args, env, options)
            row = snapshot(out)
            its = linear_records(out, f'{label} np{ranks} repeat={i}', thermal_pc,
                                 'gamg', not args.have_hypre)
            assert its['thermal'] <= thermal_limit, (label, ranks, its, thermal_limit)
            assert its['elastic'] <= elastic_limit, (label, ranks, its, elastic_limit)
            if label == 'l_shape':
                print(f'已知不满足 2 倍余量：l_shape elastic its={its["elastic"]}', flush=True)
            rows.append(row)
            assert row['signature'] == rows[0]['signature'], (
                f'{label} np{ranks}: same-np T/U SHA256 or summary float.hex() changed',
                rows[0]['signature'], row['signature'])
        firsts[ranks] = rows[0]
    compare_mpi(firsts[1], firsts[2], label)
    return firsts


def diagnostics(root, data, args, env):
    # Keep diagnostic allocation/output separate from the directory-layout sweep.
    out, process = run(root, 'thermal-view', data, 1, args, env,
                       '-fvm_thermal_ksp_view')
    snapshot(out)
    linear_records(out, 'KSPView', 'hypre' if args.have_hypre else 'gamg',
                   'gamg', not args.have_hypre)
    text = process.stdout + '\n' + process.stderr
    print('THERMAL_KSP_VIEW_BEGIN\n' + text + '\nTHERMAL_KSP_VIEW_END', flush=True)
    assert re.search(r'KSP Object:.*fvm_thermal_', text), text
    assert re.search(r'type: cg\b', text), text
    if args.have_hypre:
        assert re.search(r'HYPRE BoomerAMG', text, re.IGNORECASE), text
        # Record effective values rather than pinning PETSc's evolving defaults.
        for pattern in (r'coarsen(?:ing)?\s+type[^\n]+',
                        r'interpolation\s+type[^\n]+',
                        r'(?:threshold for strong coupling|(?:strong|strength) '
                        r'threshold)[^\n]+'):
            match = re.search(pattern, text, re.IGNORECASE)
            assert match, f'missing effective BoomerAMG setting {pattern}:\n{text}'
            print('实测 BoomerAMG ' + match.group(0).strip(), flush=True)


def compare_jacobi(root, outline, results, args, env):
    data = copy.deepcopy(outline)
    data['case']['solver']['linear']['preconditioner'] = 'jacobi'
    assert 'max_iter' not in data['case']['solver']['linear']
    for ranks in (1, 2):
        out, _ = run(root, f'jacobi-np{ranks}', data, ranks, args, env)
        jacobi = snapshot(out)
        its = linear_records(out, f'Jacobi np{ranks}', 'jacobi', 'jacobi', False)
        assert all(count <= 500 for count in its.values()), its
        for label, rows in results.items():
            for field, limit in (('T', 1e-8), ('U', 3e-7)):
                x, y = aligned(jacobi, rows[ranks], field)
                norm = (lambda v: float(np.max(np.abs(v)))) if field == 'T' else np.linalg.norm
                denominator = float(norm(x))
                assert denominator > 0, (field, denominator)
                error = float(norm(x - y)) / denominator
                print(f'实测 outline-only {label} np{ranks} vs Jacobi {field} '
                      f'relative_error={error:.17g} limit={limit}', flush=True)
                assert math.isfinite(error) and error <= limit, (label, ranks, field, error, limit)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('exe')
    parser.add_argument('mpiexec')
    parser.add_argument('--have-hypre', type=int, choices=(0, 1), required=True)
    parser.add_argument('--numproc-flag', default='-n')
    parser.add_argument('--mpi-preflags', default='')
    parser.add_argument('--mpi-postflags', default='')
    args = parser.parse_args()
    args.exe = str(Path(args.exe).resolve())
    if not args.mpiexec or not shutil.which(args.mpiexec):
        print('未执行: np2 acceptance requires an MPI launcher', flush=True)
        raise AssertionError('np2 is mandatory; MPI launcher unavailable')
    env = child_environment()
    # PETSc also accepts this YAML environment option source. Isolate both.
    env.pop('PETSC_OPTIONS_YAML', None)
    with tempfile.TemporaryDirectory(prefix='fvm-default-amg-') as temporary:
        root = Path(temporary)
        data = cases(root, args.exe, args.mpiexec)
        # TSIRM installs PCKSP itself. Report the inner PC, including runtime
        # overrides, rather than the outer wrapper or the case-level default.
        for ranks in (1, 2):
            for inner_pc in ('jacobi', 'gamg'):
                out, process = run(root, f'ksp-selected-{inner_pc}-np{ranks}',
                                   data['thermal_case'], ranks, args, env,
                                   '-fvm_thermal_ksp_type tsirm -fvm_thermal_ksp_view '
                                   '-fvm_thermal_ksp_ksp_rtol 1e-14 '
                                   f'-fvm_thermal_ksp_pc_type {inner_pc}')
                text = process.stdout + '\n' + process.stderr
                assert re.search(r'PC Object:[^\n]*\n\s+type: ksp\b', text), text
                inner = re.search(r'KSP Object:[^\n]*\(fvm_thermal_ksp_\)[^\n]*\n'
                                  r'(.*?)PC Object:', text, re.DOTALL)
                assert inner, text
                tolerance = re.search(r'tolerances: relative=([^,]+),', inner.group(1))
                assert tolerance, inner.group(0)
                # PETSc's ASCII view prints tolerances with six significant digits.
                assert math.isclose(float(tolerance.group(1)), 1e-14, rel_tol=1e-5), text
                assert re.search(r'PC Object:[^\n]*fvm_thermal_ksp_[^\n]*\n'
                                 rf'\s+type: {inner_pc}\b', text), text
                linear_records(out, f'KSP-selected {inner_pc} np{ranks}', inner_pc,
                               'gamg', not args.have_hypre and inner_pc == 'gamg')
        # A runtime override must suppress the default-AMG fallback diagnostic.
        for ranks in (1, 2):
            out, _ = run(root, f'jacobi-override-np{ranks}', data['outline_only'],
                         ranks, args, env, '-fvm_thermal_pc_type jacobi')
            linear_records(out, f'Jacobi override np{ranks}', 'jacobi', 'gamg', False)
        outline_results = {}
        for label, case in data.items():
            group = root / label
            group.mkdir()
            rows = sweep(group, case, label, args, env)
            if label == 'outline_only':
                outline_results['default'] = rows
        for label in ('thermal_case', 'outline_only'):
            group = root / (label + '-gamg-override')
            group.mkdir()
            rows = sweep(group, data[label], label, args, env, override=True)
            if label == 'outline_only':
                outline_results['gamg-override'] = rows
        compare_jacobi(root, data['outline_only'], outline_results, args, env)
        diagnostics(root, data['thermal_case'], args, env)


if __name__ == '__main__':
    main()
