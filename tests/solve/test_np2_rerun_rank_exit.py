"""A rejected MPI rerun must exit promptly and preserve every completed output file."""

import hashlib
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time


def card(name, elastic_modulus, alpha):
    def table(values):
        return {'temperatures': [300],
                'columns': {key: [value] for key, value in values.items()},
                'interpolation': 'constant', 'extrapolation': 'clamp'}

    return {'id': name, 'schema_version': '1', 'unit_system': 'SI',
            'model': 'thermo_elastic', 'density': 2000, 'conductivity': 1,
            'elastic': {'symmetry': 'isotropic',
                        'table': table({'E': elastic_modulus, 'nu': .3})},
            'thermal_expansion': {'symmetry': 'isotropic', 'cte_type': 'tangent',
                                  'stress_free_temperature': 300,
                                  'table': table({'alpha': alpha})},
            'provenance': {'source_type': 'illustrative', 'confidence': 'illustrative'}}


def write_inputs(root):
    case = {'schema': 'chipcae.case/1.0', 'stack': {'ref': 'stack.json'},
            'materials': {'ref': 'materials.json'},
            'mesh': {'type': 'aligned_cartesian_cut', 'nx': 8, 'ny': 8, 'levels': 1,
                     'min_elems_per_layer': 1, 'max_ratio': 10},
            'physics': [{'id': 'mech', 'solver': 'fem.solid'}],
            'loads': [{'type': 'uniform_temperature', 'T_ref': 400, 'T_target': 300}],
            'constraints': {'rigid': '3-2-1'},
            'solver': {'linear': {'preconditioner': 'direct'}},
            'output': {'format': 'vtkhdf'}}
    stack = {'id': 'acceptance', 'unit': 'm', 'outline': {'box': [0, 0, 1, 1]},
             'symmetry': 'none', 'package_type': 'FCBGA',
             'layers': [{'name': name, 'kind': 'Explicit', 'material': name,
                         'thickness': .05, 'n_elem_min': 1, 'grading': 1}
                        for name in ('substrate', 'silicon')]}
    materials = {'schema': 'chipcae.material_library/1',
                 'materials': [card('substrate', 25e9, 15e-6),
                               card('silicon', 130e9, 2.6e-6)]}
    for name, value in (('case', case), ('stack', stack), ('materials', materials)):
        (root / f'{name}.json').write_text(json.dumps(value))
    for ranks in (1, 2):
        profile = {'schema': 'chipcae.run_profile/1.0', 'ranks': ranks,
                   'backend': 'cpu', 'gpus': 0}
        (root / f'profile-{ranks}.json').write_text(json.dumps(profile))


def snapshot(output):
    return {path.relative_to(output).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
            for path in sorted(output.rglob('*')) if path.is_file()}


def captured_output(stdout, stderr):
    def decode(value):
        return value.decode(errors='replace') if isinstance(value, bytes) else (value or '')

    return f'stdout:\n{decode(stdout)}\nstderr:\n{decode(stderr)}'


def run(command, timeout, label):
    start = time.monotonic()
    child = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                             text=True, start_new_session=True)
    try:
        stdout, stderr = child.communicate(timeout=timeout)
        return subprocess.CompletedProcess(command, child.returncode, stdout, stderr)
    except subprocess.TimeoutExpired:
        # Give the launcher time to terminate its ranks, then kill the whole session's group.
        try:
            os.killpg(child.pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        try:
            stdout, stderr = child.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            try:
                os.killpg(child.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            try:
                stdout, stderr = child.communicate(timeout=5)
            except subprocess.TimeoutExpired as error:
                stdout, stderr = error.output, error.stderr
                child.poll()
        raise AssertionError(f'{label} timed out after {timeout} seconds\n'
                             f'command: {command!r}\n'
                             f'{captured_output(stdout, stderr)}') from None
    finally:
        child.stdout.close()
        child.stderr.close()
        print(f'{label} elapsed seconds={time.monotonic() - start:.3f}', flush=True)


def main():
    solver, mpiexec = sys.argv[1:]
    with tempfile.TemporaryDirectory(prefix='solve-np2-rerun-') as tmp:
        root = Path(tmp)
        write_inputs(root)
        output = root / 'completed'
        output.mkdir()

        def command(ranks):
            return [solver, '--case', str(root / 'case.json'), '--profile',
                    str(root / f'profile-{ranks}.json'), '--out', str(output)]

        initial = run(command(1), 180, 'np=1 setup')
        setup_output = captured_output(initial.stdout, initial.stderr)
        assert initial.returncode == 0, f'np=1 setup exited {initial.returncode}\n{setup_output}'
        for name in ('events.bin', 'manifest.json', 'out/step-0.vtkhdf'):
            assert (output / name).is_file(), f'missing regular file: {name}\n{setup_output}'
        before = snapshot(output)

        rerun = run([mpiexec, '-np', '2', *command(2)], 60, 'np=2 rerun')
        rerun_output = captured_output(rerun.stdout, rerun.stderr)
        assert rerun.returncode != 0, f'np=2 rerun unexpectedly succeeded\n{rerun_output}'
        assert rerun.returncode != 124, f'np=2 rerun returned timeout code 124\n{rerun_output}'
        assert 'event seq must increase' in rerun.stdout + rerun.stderr, (
            f'np=2 rerun exited {rerun.returncode} without sequence diagnostic\n{rerun_output}')
        after = snapshot(output)
        assert after == before, (f'completed output changed after rejected rerun\n'
                                 f'before: {before!r}\nafter: {after!r}\n{rerun_output}')


if __name__ == '__main__':
    main()
