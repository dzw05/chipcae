"""Public CLI acceptance for body PieceUnions; all geometry is synthetic.

Catches missing union coverage/early return, accidental cutting of other bodies,
loss of physical cut volume, winding dependence and MPI partition dependence.

The convex baseline is saved before the nonconvex checks, including summary bits,
mesh digest, inputs and the existing event log. Use --convex-reference with that
JSON after a production change to check the before/after convex contract.
"""
import argparse
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

try:
    import h5py
    import numpy as np
except ImportError as error:
    print(f'未执行: numpy/h5py unavailable: {error}', file=sys.stderr)
    sys.exit(77)

SQUARE = [[.002, .002], [.018, .002], [.018, .018], [.002, .018]]
L_SHAPE = [[.002, .002], [.018, .002], [.018, .0105],
           [.0105, .0105], [.0105, .018], [.002, .018]]
OTHER = [[.0185, .0185], [.0195, .0185], [.0195, .0195], [.0185, .0195]]
BOW_TIE = [[.002, .002], [.018, .018], [.018, .002], [.002, .018]]
# Also cover a crossing with nonzero signed area. Revision R4 requires the
# self-intersection diagnostic for both this ring and the equal-lobed bow tie.
ASYMMETRIC_BOW_TIE = [[.002, .002], [.018, .018], [.018, .002], [.002, .014]]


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


def bits(value):
    return struct.pack('>d', float(value))


def exact_convex(actual, reference):
    assert actual['inputs'] == reference['inputs'], 'convex comparison inputs changed'
    for name in ('T_max', 'warpage_pv'):
        assert actual['summary_bits'][name] == reference['summary_bits'][name], (
            'convex summary differs bitwise', name, actual['summary_bits'][name],
            reference['summary_bits'][name])
    assert actual['mesh_sha256'] == reference['mesh_sha256'], (
        'convex mesh digest changed', actual['mesh_sha256'], reference['mesh_sha256'])
    print('convex T_max/warpage_pv bits and mesh_sha256 unchanged', flush=True)


def hex_volumes(group):
    """Connectivity and offsets restart within each VTKHDF MPI partition."""
    points, conn, offsets = (group[key][:] for key in ('Points', 'Connectivity', 'Offsets'))
    volumes = []
    point_base = cell_base = conn_base = offset_base = 0
    counts = zip(group['NumberOfPoints'][:], group['NumberOfCells'][:],
                 group['NumberOfConnectivityIds'][:])
    for npoint, ncell, nconn in counts:
        npoint, ncell, nconn = int(npoint), int(ncell), int(nconn)
        for local in range(ncell):
            start, end = offsets[offset_base + local:offset_base + local + 2]
            ids = conn[conn_base + int(start):conn_base + int(end)]
            assert len(ids) == 8 and np.all((ids >= 0) & (ids < npoint)), ids
            xyz = points[point_base + ids]
            volumes.append(float(np.prod(xyz.max(axis=0) - xyz.min(axis=0))))
        point_base += npoint
        cell_base += ncell
        conn_base += nconn
        offset_base += ncell + 1
    assert cell_base == len(group['CellData/elem_gid'])
    assert point_base == len(points) and conn_base == len(conn) and offset_base == len(offsets)
    return np.asarray(volumes)


def read_output(out):
    manifest = json.loads((out / 'manifest.json').read_text())
    summary = {entry['name']: entry['value'] for entry in manifest['summary']}
    for name in ('T_max', 'warpage_pv'):
        assert math.isfinite(summary[name]), (name, summary)
    assert summary['warpage_pv'] > 0, summary
    # Exported material IDs follow stack registration: solid=1, void=2,
    # lid_material=3, other_material=4. Distinct materials identify each body
    # even though the public cell output has no body_id field.
    cells = {3: {}, 4: {}}
    cut_count = 0
    with h5py.File(out / 'out/step-0.vtkhdf') as file:
        vtk = file['VTKHDF']
        assert 'cut' in vtk, 'box-only outer outline with a body union must export cut block'
        for block in ('hex', 'cut'):
            group = vtk[block]
            ncell = int(sum(group['NumberOfCells'][:]))
            if block == 'cut':
                cut_count += ncell
            if not ncell:
                continue
            data = group['CellData']
            volumes = data['volume'][:] if 'volume' in data else hex_volumes(group)
            assert len(volumes) == ncell
            assert np.all(np.isfinite(volumes)) and np.all(volumes > 0), (block, volumes)
            for lid, mat, gid, volume in zip(data['layer_id'][:], data['material_id'][:],
                                            data['elem_gid'][:], volumes):
                if int(lid) == 2:
                    assert int(mat) in cells, ('unexpected lidl body material', mat)
                    # A parent can export several pieces. Preserve multiplicity;
                    # sorted bit lists ignore only output order, never sum them.
                    cells[int(mat)].setdefault(int(gid), []).append(float(volume))
    assert cut_count > 0, 'nonempty cut block proves body-only path did not return early'
    totals = {mat: math.fsum(v for pieces in rows.values() for v in pieces)
              for mat, rows in cells.items()}
    signatures = {mat: {gid: sorted(bits(v) for v in pieces) for gid, pieces in rows.items()}
                  for mat, rows in cells.items()}
    print(json.dumps(dict(summary=summary, volumes=totals,
                          mesh=manifest.get('mesh', {})), sort_keys=True), flush=True)
    snapshot = dict(summary=summary,
                    summary_bits={name: bits(summary[name]).hex()
                                  for name in ('T_max', 'warpage_pv')},
                    mesh_sha256=manifest.get('mesh', {}).get('mesh_sha256'),
                    volumes=totals)
    # Store the exact synthetic inputs so a changed mesh axis or solver setting
    # cannot masquerade as a before/after comparison of the same case.
    snapshot['inputs'] = {name: json.loads((out.parent / (name + '.json')).read_text())
                          for name in ('case', 'stack', 'materials', 'profile')}
    return summary, totals, signatures, snapshot


class Acceptance:
    def __init__(self, root, executable, mpiexec):
        self.root, self.executable, self.mpiexec = root, executable, mpiexec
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
                                               'cell_kind', 'elem_gid', 'volume']))
        (root / 'materials.json').write_text(json.dumps(dict(
            schema='chipcae.material_library/1',
            materials=[material('solid', 1e-5), material('lid_material', 2e-5),
                       material('other_material', 3e-5)])))

    def run(self, name, ring, ranks=1, other=False, thickness=.0005, negative=False,
            target_box=None, material_layer=False):
        regions = [region('lid', ring, 'lid_material')]
        if target_box is not None:
            regions[0]['footprint']['box'] = target_box
        if other:
            regions.append(region('other', OTHER, 'other_material'))
        stack = dict(id='synthetic-region-piece-union', unit='m',
                     outline=dict(box=[0, 0, .02, .02]), symmetry='none', package_type='FCBGA',
                     layers=[layer('base', .001, 'solid', minimum=2),
                             layer('lidl', thickness, regions=regions)])
        if material_layer:
            stack['layers'][1]['material'] = 'solid'
        for key, data in [('stack', stack), ('case', self.case),
                          ('profile', dict(schema='chipcae.run_profile/1.0', ranks=ranks,
                                           backend='cpu', gpus=0))]:
            (self.root / (key + '.json')).write_text(json.dumps(data))
        out = self.root / name
        command = [self.executable, '--case', str(self.root / 'case.json'),
                   '--profile', str(self.root / 'profile.json'), '--out', str(out)]
        if ranks > 1:
            command = [self.mpiexec, '-np', str(ranks), *command]
        env = dict(os.environ, OMPI_ALLOW_RUN_AS_ROOT='1', OMPI_ALLOW_RUN_AS_ROOT_CONFIRM='1',
                   OMP_NUM_THREADS='2', OMP_PROC_BIND='false')
        result = subprocess.run(command, capture_output=True, text=True, timeout=240, env=env)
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
        assert result.returncode == 0, (name, result.returncode, tail)
        return read_output(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('executable')
    parser.add_argument('mpiexec')
    parser.add_argument('source', type=Path)
    parser.add_argument('--baseline-output', type=Path,
                        default=Path.cwd() / 'region-piece-union-convex.json')
    parser.add_argument('--convex-reference', type=Path,
                        help='saved pre-change convex JSON; never regenerated as an expectation')
    args = parser.parse_args()
    reference = None
    if args.convex_reference is not None:
        assert args.convex_reference.resolve() != args.baseline_output.resolve(), (
            'baseline output must not overwrite the pre-change reference')
        reference = json.loads(args.convex_reference.read_text())
    with tempfile.TemporaryDirectory(prefix='region-piece-union-') as tmp:
        t = Acceptance(Path(tmp), args.executable, args.mpiexec)
        # Baseline gate runs first; only revision R1's void-layer loader fix is
        # permitted before recording the pre-coverage/early-return baseline.
        convex = t.run('convex-baseline', SQUARE)
        near(convex[1][3], 1.28e-7, 1e-10, 'convex volume m^3')
        args.baseline_output.parent.mkdir(parents=True, exist_ok=True)
        args.baseline_output.write_text(json.dumps(convex[3], sort_keys=True, indent=2) + '\n')
        # Preserve existing stage/timing evidence without adding a timer or
        # deriving numeric expectations from timings. Some backends omit it.
        events = Path(tmp) / 'convex-baseline/events.bin'
        if events.is_file():
            shutil.copyfile(events, args.baseline_output.with_suffix('.events.bin'))
        print(f'convex baseline saved: {args.baseline_output}', flush=True)
        if reference is not None:
            exact_convex(convex[3], reference)
        else:
            print('未执行: pre/post-change convex comparison requires --convex-reference',
                  flush=True)
        failures = []

        def attempt(name, function):
            try:
                function()
                print(f'PASS {name}', flush=True)
            except (AssertionError, OSError, ValueError, KeyError, subprocess.TimeoutExpired) as e:
                failures.append(f'{name}: {e}')
                print(f'FAIL {name}: {e}', flush=True)

        def l_checks():
            one = t.run('L-np1', L_SHAPE)
            near(one[1][3], 9.9875e-8, 1e-10, 'L volume m^3')
            two = t.run('L-np2', L_SHAPE, ranks=2)
            near(two[1][3], one[1][3], 1e-9, 'MPI region volume')
            for key in ('T_max', 'warpage_pv'):
                near(two[0][key], one[0][key], 1e-9, 'MPI ' + key)
            reverse = t.run('L-reverse', list(reversed(L_SHAPE)))
            near(reverse[1][3], one[1][3], 1e-12, 'reversed winding volume')

        def mixed(ring, volume, thickness, name):
            # Keep box-driven grid axes identical when changing only the target
            # polygon, including the full-box l_shape fixture. Otherwise a GID
            # comparison would conflate grid regeneration with body dispatch.
            common_box = region('lid', ring, 'lid_material')['footprint']['box']
            reference = t.run(name + '-convex', SQUARE, other=True, thickness=thickness,
                              target_box=common_box)
            actual = t.run(name, ring, other=True, thickness=thickness,
                           target_box=common_box)
            near(actual[1][3], volume, 1e-12, name + ' target volume')
            near(actual[1][4], 1e-6 * thickness, 1e-10, name + ' other volume')
            assert actual[2][4] and actual[2][4] == reference[2][4], (
                name, 'other-body parent GIDs and per-piece volume bits changed',
                actual[2][4], reference[2][4])
            print(name + ': other-body parent GIDs and all volume bits unchanged', flush=True)

        def fixture_mixed():
            fixture = args.source / 'tests/contract/fixtures/cutgeom-nc-1.0/l_shape'
            ring = [[float(v) for v in p] for p in
                    json.loads((fixture / 'input.json').read_text())['outline']]
            expected = json.loads((fixture / 'expected.json').read_text())
            mixed(ring, float(expected['volume']), .001, 'fixture-L-mixed')

        def convex_repeat():
            repeat = t.run('convex-repeat', SQUARE)
            near(repeat[1][3], 1.28e-7, 1e-10, 'repeated convex volume m^3')
            exact_convex(repeat[3], convex[3])

        attempt('convex bitwise repeat', convex_repeat)
        attempt('L MPI/winding/early-return', l_checks)
        attempt('mixed analytic L', lambda: mixed(L_SHAPE, 9.9875e-8, .0005, 'L-mixed'))
        attempt('mixed fixture L', fixture_mixed)
        attempt('material-layer polygon remains unsupported', lambda: t.run(
            'material-layer', SQUARE, material_layer=True))
        # Revision R4 keeps the exact I11 diagnostic even for zero signed area.
        attempt('bow-tie diagnostic', lambda: t.run('bow-tie', BOW_TIE, negative=True))
        attempt('nondegenerate self-intersection diagnostic', lambda: t.run(
            'asymmetric-bow-tie', ASYMMETRIC_BOW_TIE, negative=True))
        assert not failures, '\n'.join(failures)


if __name__ == '__main__':
    main()
