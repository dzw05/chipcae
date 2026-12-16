"""FVM partial shared-face remainders must export fixture lid volumes.

Exercises vertex displacement reconstruction during pure thermal result output.
Expected volumes and tolerances come from the independent cutgeom fixtures.
"""
import argparse
import json
import math
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

try:
    import h5py
    import numpy as np
except ImportError as error:
    print(f'missing required dependency: {error}', file=sys.stderr, flush=True)
    sys.exit(1)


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


def write_case(folder, ring, thickness):
    # Copied from test_region_piece_union.py's FVM construction; keep material
    # registration (solid=1, void=2, lid_material=3) and layer IDs unchanged.
    case = dict(
        schema='chipcae.case/1.0', stack=dict(ref='stack.json'),
        materials=dict(ref='materials.json'),
        mesh=dict(type='aligned_cartesian_cut', nx=8, ny=8, levels=1,
                  min_elems_per_layer=1, max_ratio=10),
        physics=[dict(id='thermal', solver='fvm.conduction', mode='steady')],
        loads=[dict(type='fixed_temperature', target='face:zmin', T=300),
               dict(type='convection', target='layer:lidl', h=1000, T_inf=350)],
        constraints=dict(rigid='3-2-1'),
        solver=dict(linear=dict(preconditioner='jacobi', rtol=1e-12)),
        output=dict(format='vtkhdf', fields=['T', 'layer_id', 'material_id', 'cell_kind',
                                           'elem_gid', 'volume']))
    materials = dict(
        schema='chipcae.material_library/1',
        materials=[material('solid', 1e-5), material('lid_material', 2e-5),
                   material('other_material', 3e-5)])
    stack = dict(id='synthetic-region-piece-union', unit='m',
                 outline=dict(box=[0, 0, .02, .02]), symmetry='none', package_type='FCBGA',
                 layers=[layer('base', .001, 'solid', minimum=2),
                         layer('lidl', thickness,
                               regions=[region('lid', ring, 'lid_material')])])
    for key, data in [('stack', stack), ('case', case), ('materials', materials),
                      ('profile', dict(schema='chipcae.run_profile/1.0', ranks=1,
                                       backend='cpu', gpus=0))]:
        (folder / (key + '.json')).write_text(json.dumps(data))


def check_output(out, expected_json):
    selected_volumes = []
    with h5py.File(out / 'out/step-0.vtkhdf') as file:
        vtk = file['VTKHDF']
        assert 'cut' in vtk, 'missing VTKHDF/cut block'
        assert sum(vtk['cut/NumberOfCells'][:]) > 0, 'no exported cut cells'
        for block in ('hex', 'cut'):
            if block not in vtk:
                continue
            group = vtk[block]
            ncell = int(sum(group['NumberOfCells'][:]))
            data = group['CellData']
            volumes = data['volume'][:]
            assert volumes.shape == (ncell,), (block, 'volume', volumes.shape, ncell)
            assert np.all(np.isfinite(volumes)) and np.all(volumes > 0), (block, volumes)
            for key in ('material_id', 'layer_id', 'elem_gid', 'cell_kind'):
                assert data[key].shape == (ncell,), (block, key, data[key].shape, ncell)
            selected = (data['material_id'][:] == 3) & (data['layer_id'][:] == 2)
            selected_volumes.extend(float(v) for v in volumes[selected])
    actual = math.fsum(selected_volumes)
    expected = float(expected_json['volume'])
    tolerance = float(expected_json['tolerance']['area_volume_rel'])
    error = abs(actual - expected) / abs(expected)
    assert math.isfinite(actual) and error <= tolerance, (
        'lid volume', actual, expected, error, tolerance)
    print(f'lid volume={actual:.17g} relative_error={error:.17g}', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('executable', type=Path)
    parser.add_argument('source', type=Path)
    args = parser.parse_args()
    executable = str(args.executable.resolve())
    failures = []
    for name in ('l_shape', 'v_shape', 'r_shape'):
        with tempfile.TemporaryDirectory(prefix='fvm-psf-' + name + '-') as temporary:
            folder = Path(temporary)
            out = folder / 'out'
            command = [executable, '--case', str(folder / 'case.json'),
                       '--profile', str(folder / 'profile.json'), '--out', str(out)]
            status, stderr = 'not run', ''
            print(f'{name}: COMMAND {shlex.join(command)}', flush=True)
            try:
                fixture = args.source / 'tests/contract/fixtures/cutgeom-nc-1.0' / name
                data = json.loads((fixture / 'input.json').read_text())
                expected = json.loads((fixture / 'expected.json').read_text())
                ring = [[float(v) for v in p] for p in data['outline']]
                thickness = float(data['mesh_box'][1][2]) - float(data['mesh_box'][0][2])
                write_case(folder, ring, thickness)
                env = dict(os.environ, OMPI_ALLOW_RUN_AS_ROOT='1',
                           OMPI_ALLOW_RUN_AS_ROOT_CONFIRM='1', OMP_NUM_THREADS='2',
                           OPENBLAS_NUM_THREADS='1', OMP_PROC_BIND='false')
                result = subprocess.run(command, capture_output=True, text=True,
                                        timeout=240, env=env)
                status, stderr = result.returncode, result.stderr
                # Report both CLI requirements together, including the original
                # stderr even when the solver failed before writing VTKHDF.
                assert status == 0 and 'missing embedded boundary ring' not in stderr, (
                    'expected CLI exit 0 and no missing embedded boundary ring diagnostic')
                check_output(out, expected)
                print(f'{name}: PASS exit status={status}', flush=True)
            except Exception as error:
                if isinstance(error, subprocess.TimeoutExpired):
                    status, stderr = 'timeout', error.stderr or ''
                diagnostic = (f'{name}: FAIL: {error}\n'
                              f'command: {shlex.join(command)}\n'
                              f'exit status: {status}\nstderr:\n{stderr}')
                failures.append(diagnostic)
                print(diagnostic, file=sys.stderr, flush=True)
    if failures:
        print(f'{len(failures)}/3 fixtures failed', file=sys.stderr, flush=True)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
