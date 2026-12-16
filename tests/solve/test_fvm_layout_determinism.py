"""Catch heap-layout-dependent elastic projections and ignored PETSc diagnostics.

All inputs are synthetic. The layout sweep invokes no fixture runner or GEMV options.
The optional checks exercise diagnostics and option isolation through the public CLI.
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
import subprocess
import tempfile
import time

try:
    import h5py
    import numpy as np
except ImportError as error:
    raise SystemExit(f'missing required layout-determinism dependency: {error}') from error

from test_region_piece_union import Acceptance, SQUARE, layer, material


SUMMARY_NAMES = ('T_max', 'warpage_pv', 'U_mag_max')
EXIT = re.compile(
    r'FVM_ELASTIC_EXIT rtol=(\S+) residual=(\S+) attainable=(\S+) '
    r'refinements=(\d+) iterations=(\d+) pc=(\S+) verdict=(pass|red)')


def inputs(root, executable, mpiexec):
    fixture = Acceptance(root, executable, mpiexec)
    case = copy.deepcopy(fixture.case)
    materials = copy.deepcopy(fixture.materials)
    # Keep the shared material schema, including its illustrative provenance.
    materials['materials'][:2] = [material('solid', 1e-5), material('lid_material', 2e-5)]
    case['physics'] = [dict(id='thermal', solver='fvm.conduction', mode='steady'),
                       dict(id='mech', solver='fvm.solid', temp_from='thermal', T_ref=300)]
    case['solver']['linear'] = dict(preconditioner='jacobi', rtol=1e-12)
    case['output']['fields'] = ['T', 'U', 'layer_id', 'material_id', 'cell_kind',
                                'elem_gid', 'volume']
    lid = layer('lidl', .0005)
    lid['material'] = 'lid_material'
    stack = dict(id='synthetic-region-piece-union', unit='m', symmetry='none',
                 package_type='FCBGA', outline=dict(box=[0, 0, .02, .02], polygon=SQUARE),
                 layers=[layer('base', .001, 'solid', minimum=2), lid])
    return dict(case=case, stack=stack, materials=materials,
                profile=dict(schema='chipcae.run_profile/1.0', ranks=1, backend='cpu', gpus=0))


def child_environment():
    env = dict(os.environ)
    if 'PETSC_OPTIONS' in env:
        del env['PETSC_OPTIONS']
        print('Removed inherited PETSC_OPTIONS from solver children for an unmasked baseline.',
              flush=True)
    env.update(OMPI_ALLOW_RUN_AS_ROOT='1', OMPI_ALLOW_RUN_AS_ROOT_CONFIRM='1',
               OMP_NUM_THREADS='2', OPENBLAS_NUM_THREADS='1', OMP_PROC_BIND='false')
    return env


def run(root, name, data, executable, env, options=''):
    folder = root / name
    folder.mkdir()
    for key, value in data.items():
        (folder / (key + '.json')).write_text(json.dumps(value), encoding='utf-8')
    out = folder / 'out'
    command = [executable, '--case', str(folder / 'case.json'),
               '--profile', str(folder / 'profile.json'), '--out', str(out)]
    child = dict(env)
    if options:
        child['PETSC_OPTIONS'] = options
    print('COMMAND ' + shlex.join(command) + f' PETSC_OPTIONS={options!r}', flush=True)
    start = time.perf_counter()
    result = subprocess.run(command, capture_output=True, text=True, env=child, timeout=240)
    elapsed = time.perf_counter() - start
    (folder / 'stdout.txt').write_text(result.stdout, encoding='utf-8')
    (folder / 'stderr.txt').write_text(result.stderr, encoding='utf-8')
    print(f'directory_length={len(name)} exit={result.returncode} wall_seconds={elapsed:.9f}',
          flush=True)
    return out, result


def require_success(result):
    assert result.returncode == 0, (
        f'solver failed with exit {result.returncode}\n{result.stdout}\n{result.stderr}')


def no_published_step(out):
    manifest = out / 'manifest.json'
    if manifest.exists():
        assert json.loads(manifest.read_text())['steps'] == [], 'failed solve published a step'
    assert not list(out.rglob('*.vtkhdf')), 'failed solve published a VTKHDF step'


def signatures(out):
    manifest = out / 'manifest.json'
    assert manifest.is_file(), f'missing manifest: {manifest}'
    summary = {entry['name']: entry['value']
               for entry in json.loads(manifest.read_text())['summary']}
    result = {}
    for name in SUMMARY_NAMES:
        assert name in summary, f'missing summary {name}: {manifest}'
        value = float(summary[name])
        assert math.isfinite(value), f'nonfinite summary {name}: {value}'
        result[name] = value.hex()
    path = out / 'out' / 'step-0.vtkhdf'
    assert path.is_file(), f'missing requested VTKHDF output: {path}'
    with h5py.File(path, 'r') as file:
        for field in ('T', 'U'):
            key = f'VTKHDF/hex/PointData/{field}'
            assert key in file, f'missing requested dataset {key}: {path}'
            values = file[key][:]
            assert values.size > 0 and np.all(np.isfinite(values)), (key, path)
            result[field] = hashlib.sha256(values.tobytes()).hexdigest()
    return result


def determinism(root, data, executable, env):
    raw_count = os.environ.get('CHIPCAE_LAYOUT_DETERMINISM_RUNS', '12')
    try:
        count = int(raw_count)
    except ValueError as error:
        raise AssertionError('CHIPCAE_LAYOUT_DETERMINISM_RUNS must be an integer >= 3') from error
    assert count >= 3, 'CHIPCAE_LAYOUT_DETERMINISM_RUNS must be >= 3'
    rows = []
    for i in range(count):
        length = 1 + 6 * i
        out, process = run(root, 'r' * length, data, executable, env)
        require_success(process)
        row = signatures(out)
        rows.append(row)
        print(f'directory_length={length} signatures={json.dumps(row, sort_keys=True)}', flush=True)
    distinct = {key: len({row[key] for row in rows}) for key in rows[0]}
    print(f'实测 layout-determinism runs={count} distinct_T={distinct["T"]} '
          f'distinct_U={distinct["U"]} distinct_warpage={distinct["warpage_pv"]}', flush=True)
    mismatches = {key: value for key, value in distinct.items() if value != 1}
    assert not mismatches, f'layout-dependent result bits across successful solves: {mismatches}'


def exit_record(process, verdict, pc):
    text = process.stdout + '\n' + process.stderr
    records = EXIT.findall(text)
    assert len(records) == 1, f'expected one FVM_ELASTIC_EXIT on {verdict} path:\n{text}'
    rtol, residual, attainable, refinements, iterations, effective_pc, actual = records[0]
    assert float(rtol).hex() == float(1e-12).hex(), records[0]
    assert all(math.isfinite(float(v)) for v in (residual, attainable)), records[0]
    assert 1 <= int(refinements) <= 6 and int(iterations) > 0, records[0]
    assert effective_pc == pc and actual == verdict, records[0]
    if verdict == 'pass':
        assert float(residual) <= float(attainable), records[0]
    return int(iterations)


def diagnostics(root, data, executable, env, pc):
    data['case']['solver']['linear']['preconditioner'] = pc
    out, process = run(root, 'diagnostics', data, executable, env,
                       '-info -fvm_elastic_ksp_converged_reason -fvm_elastic_ksp_view')
    require_success(process)
    signatures(out)
    iterations = exit_record(process, 'pass', pc)
    text = process.stdout + '\n' + process.stderr
    reasons = re.findall(r'Linear fvm_elastic_ solve converged due to \S+ iterations (\d+)', text)
    assert reasons and sum(map(int, reasons)) == iterations, text
    expected = 'fgmres' if pc == 'gamg' else 'cg'
    assert re.search(r'KSP Object:.*fvm_elastic_', text), text
    assert re.search(rf'type: {expected}\b', text), text
    # PETSc may accept these options, but the refinement loop owns the tolerances
    # and the remaining iteration budget. They must not shorten the solve.
    out, overridden = run(root, 'tolerances', data, executable, env,
                          '-info -fvm_elastic_ksp_converged_reason '
                          '-fvm_elastic_ksp_rtol 0.5 -fvm_elastic_ksp_atol 1e10 '
                          '-fvm_elastic_ksp_max_it 1')
    require_success(overridden)
    signatures(out)
    assert exit_record(overridden, 'pass', pc) == iterations, 'options changed iteration count'


def failure_diagnostics(root, data, executable, env):
    # The shared linear budget applies to both fields. Prescribe temperature
    # directly so a one-iteration thermal failure cannot hide elastic logging.
    data['case']['physics'] = [dict(id='mech', solver='fvm.solid')]
    data['case']['loads'] = [dict(type='uniform_temperature', T_ref=300, T_target=350)]
    data['case']['solver']['linear']['max_iter'] = 1
    out, process = run(root, 'nonconvergence', data, executable, env,
                       '-info -fvm_elastic_ksp_converged_reason '
                       '-fvm_elastic_ksp_max_it 20000 -fvm_elastic_ksp_rtol 0.5 '
                       '-fvm_elastic_ksp_atol 1e10')
    assert process.returncode != 0, 'one-iteration elastic solve unexpectedly succeeded'
    assert ('chipcae-solve: fvm.elastic: Krylov residual='
            in process.stderr), process.stderr
    assert re.search(r'KSP failure reason=-\d+ iterations=1 physical residual=',
                     process.stderr), process.stderr
    no_published_step(out)
    assert exit_record(process, 'red', 'jacobi') == 1, 'options changed the one-iteration budget'


def reject(root, data, executable, env, option):
    forbidden = dict(pc_type='jacobi', ksp_type='gmres', ksp_pc_side='right',
                     ksp_norm_type='preconditioned')
    out, process = run(root, 'rejected', data, executable, env,
                       f'-fvm_elastic_{option} {forbidden[option]} '
                       '-fvm_elastic_ksp_monitor -info')
    text = process.stdout + '\n' + process.stderr
    assert process.returncode != 0, f'forbidden outer {option} silently accepted:\n{text}'
    assert 'chipcae-solve: fvm.elastic:' in process.stderr, text
    assert not re.search(r'^\s*\d+ KSP Residual norm', text, re.MULTILINE), text
    assert 'FVM_ELASTIC_EXIT' not in text, 'forbidden setting reached the solve loop'
    no_published_step(out)


def inner_override(root, data, executable, env):
    data['case']['solver']['linear']['preconditioner'] = 'gamg'
    # A bogus inner type must be diagnosed: a successful solve means the prefix
    # was ignored. Then exercise the permitted GAMG -> bjacobi override to catch
    # dispatch that still calls PCMGGetCoarseSolve on the effective non-MG base.
    # Block Jacobi is built into PETSc and needs no optional HYPRE package.
    _, invalid = run(root, 'invalid-inner', data, executable, env,
                     '-fvm_elastic_inner_pc_type chipcae_nonexistent_pc')
    text = invalid.stdout + '\n' + invalid.stderr
    assert invalid.returncode != 0 and 'chipcae_nonexistent_pc' in text, text
    out, process = run(root, 'inner-bjacobi', data, executable, env,
                       '-info -fvm_elastic_inner_pc_type bjacobi')
    require_success(process)
    signatures(out)
    exit_record(process, 'pass', 'gamg')


def reject_numerical_options(root, data, executable, env):
    # SetFromOptions must not turn a diagnostic prefix into an alternate solver.
    # Exercise options beyond the four structural guards, including ones without
    # a getter that could be compared after parsing (e.g. convergence callbacks).
    data['case']['solver']['linear']['preconditioner'] = 'gamg'
    for option, value in [('ksp_gmres_restart', '12'),
                          ('ksp_gmres_modifiedgramschmidt', ''),
                          ('ksp_gmres_cgs_refinement_type', 'never'),
                          ('ksp_divtol', '1e8'),
                          ('ksp_initial_guess_nonzero', 'false'),
                          ('ksp_convergence_test', 'skip'),
                          ('ksp_reuse_preconditioner', 'true'),
                          ('ksp_error_if_not_converged', 'true')]:
        out, process = run(root, option, data, executable, env,
                           f'-fvm_elastic_{option} {value} -info')
        text = process.stdout + '\n' + process.stderr
        assert process.returncode != 0, f'numerical option silently accepted: {option}\n{text}'
        assert 'chipcae-solve: fvm.elastic:' in process.stderr, text
        assert option in process.stderr, text
        assert 'FVM_ELASTIC_EXIT' not in text, 'numerical override reached the solve loop'
        no_published_step(out)


def option_state(root, data, executable, env):
    # PetscFinalize prints this table after solve_elastic has returned. Leaving
    # fallback defaults in it would change subsequent solves in the same process.
    mdot, maxpy = '-vec_mdot_use_gemv', '-vec_maxpy_use_gemv'
    for name, explicit, outcome in [
            ('defaults', {}, 'pass'),
            ('explicit-mdot', {mdot: 'true'}, 'pass'),
            ('explicit-maxpy', {maxpy: 'false'}, 'pass'),
            ('explicit-flags', {mdot: '', maxpy: ''}, 'pass'),
            ('nonconvergence', {}, 'red'),
            ('explicit-nonconvergence', {mdot: '0', maxpy: '1'}, 'red'),
            ('rejected-options', {}, 'rejected')]:
        case = copy.deepcopy(data)
        options = '-options_view -options_left false'
        options += ''.join(f' {key} {value}' for key, value in explicit.items())
        if outcome == 'red':
            case['case']['physics'] = [dict(id='mech', solver='fvm.solid')]
            case['case']['loads'] = [dict(type='uniform_temperature', T_ref=300, T_target=350)]
            case['case']['solver']['linear']['max_iter'] = 1
        elif outcome == 'rejected':
            options += ' -fvm_elastic_pc_type jacobi'
        out, process = run(root, name, case, executable, env, options)
        if outcome == 'pass':
            require_success(process)
            signatures(out)
        else:
            assert process.returncode != 0, f'{name} unexpectedly succeeded'
            reason = ('Krylov residual=' if outcome == 'red' else
                      'FVM elastic options cannot change outer PC, KSP, side or norm')
            assert reason in process.stderr, process.stderr
            no_published_step(out)
        text = process.stdout + '\n' + process.stderr
        tables = re.findall(r'#PETSc Option Table entries:\n(.*?)'
                            r'#End of PETSc Option Table entries', text, re.DOTALL)
        assert tables, f'missing final PETSc options table on {name}:\n{text}'
        actual = {}
        for line in tables[-1].splitlines():
            entry = line.split(' #', 1)[0].split(maxsplit=1)
            if entry and entry[0] in (mdot, maxpy):
                actual[entry[0]] = entry[1] if len(entry) == 2 else ''
        assert actual == explicit, (
            f'elastic solve changed global GEMV options on {name}: '
            f'expected {explicit}, got {actual}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('exe')
    parser.add_argument('mpiexec')
    parser.add_argument('--check', default='layout', choices=[
        'layout', 'diagnostics-jacobi', 'diagnostics-gamg', 'failure', 'inner',
        'pc_type', 'ksp_type', 'ksp_pc_side', 'ksp_norm_type', 'numerical', 'option-state'])
    args = parser.parse_args()
    env = child_environment()
    with tempfile.TemporaryDirectory(prefix='fvm-layout-') as temporary:
        root = Path(temporary)
        data = inputs(root, args.exe, args.mpiexec)
        if args.check == 'layout':
            determinism(root, data, args.exe, env)
        elif args.check.startswith('diagnostics-'):
            diagnostics(root, data, args.exe, env, args.check.removeprefix('diagnostics-'))
        elif args.check == 'failure':
            failure_diagnostics(root, data, args.exe, env)
        elif args.check == 'inner':
            inner_override(root, data, args.exe, env)
        elif args.check == 'numerical':
            reject_numerical_options(root, data, args.exe, env)
        elif args.check == 'option-state':
            option_state(root, data, args.exe, env)
        else:
            reject(root, data, args.exe, env, args.check)


if __name__ == '__main__':
    main()
