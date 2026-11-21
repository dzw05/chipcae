"""Public CLI acceptance for body PieceUnions; all geometry is synthetic.

Catches missing union coverage/early return, accidental cutting of other bodies,
loss of physical cut volume, winding dependence and MPI partition dependence.
"""
import json
import math
import os
from pathlib import Path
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
    return summary, totals, signatures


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
            target_box=None):
        regions = [region('lid', ring, 'lid_material')]
        if target_box is not None:
            regions[0]['footprint']['box'] = target_box
        if other:
            regions.append(region('other', OTHER, 'other_material'))
        stack = dict(id='synthetic-region-piece-union', unit='m',
                     outline=dict(box=[0, 0, .02, .02]), symmetry='none', package_type='FCBGA',
                     layers=[layer('base', .001, 'solid', minimum=2),
                             layer('lidl', thickness, regions=regions)])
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
        if negative:
            assert result.returncode == 13, (name, result.returncode, tail)
            assert not list(out.rglob('manifest.json')), name
            assert 'lid: self-intersecting polygon' in result.stderr, (name, tail)
            assert 'outline.unsupported' not in result.stderr, (name, tail)
            return None
        assert result.returncode == 0, (name, result.returncode, tail)
        return read_output(out)


def main():
    executable, mpiexec, source = sys.argv[1:]
    with tempfile.TemporaryDirectory(prefix='region-piece-union-') as tmp:
        t = Acceptance(Path(tmp), executable, mpiexec)
        # Baseline gate runs first. A failure here must never prompt a solve fix.
        convex = t.run('convex-baseline', SQUARE)
        near(convex[1][3], 1.28e-7, 1e-10, 'convex volume m^3')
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
            fixture = Path(source) / 'tests/contract/fixtures/cutgeom-nc-1.0/l_shape'
            ring = [[float(v) for v in p] for p in
                    json.loads((fixture / 'input.json').read_text())['outline']]
            expected = json.loads((fixture / 'expected.json').read_text())
            mixed(ring, float(expected['volume']), .001, 'fixture-L-mixed')

        attempt('L MPI/winding/early-return', l_checks)
        attempt('mixed analytic L', lambda: mixed(L_SHAPE, 9.9875e-8, .0005, 'L-mixed'))
        attempt('mixed fixture L', fixture_mixed)
        # This literal brief fixture has zero signed area. Keep its requested
        # diagnostic visible: R4's degenerate-first rule needs an architect ruling.
        attempt('bow-tie diagnostic', lambda: t.run('bow-tie', BOW_TIE, negative=True))
        assert not failures, '\n'.join(failures)


if __name__ == '__main__':
    main()
