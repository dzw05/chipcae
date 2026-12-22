"""Independent acceptance vectors. No mutation dispatch and no production solver.

Exact integer/dyadic references follow Fourier and CV balance, not checker output.
The legacy manifest is deliberately preserved as historical evidence.
"""
import copy
from fractions import Fraction
import itertools
import json
import math
from pathlib import Path
import subprocess
import tempfile
import time

from run_cases import exact


def physical():
    return dict(
        schema='screen-account-fixture/1',
        units=dict(length='m', power='W', temperature='K', conductivity='W/(m*K)'),
        axes=dict(x=[0, 1, 2], y=[0, 1], z=[0, 1]),
        cells=[dict(cell_id=i, block_id=i, die_id=d, volume=1,
                    center=[float(Fraction(2*i+1, 2)), .5, .5], Q=0, T=300)
               for i, d in enumerate(['A', 'B'])],
        blocks=[dict(block_id=i, source_id=-1, region=i, tensor=i) for i in range(2)],
        tensor=[[2, 2, 2], [2, 2, 2]], sources=[], layers=[0],
        die_ids=['A', 'B'],
        equation=dict(rhs=[0, 0], x=[0, 0], reference=300, precision='f8',
                      order=['x-', 'x+', 'y-', 'y+', 'z-', 'z+'],
                      dof_cv=[0, 1], cv_dof=[0, 1], gx_W_K=[2]),
        field=dict(kind='constant', T=300, Q=0),
        face_outward=[0, 0, 0, 0, 0, 0], internal_outward=[0, 0],
        evidence=dict(lock=None, signatures=[], engineering_limits=None))


def vectors():
    cases = []

    def add(name, item, expected, f=None, diagnostic=None):
        cases.append((name, item, expected, copy.deepcopy(f or physical()), diagnostic))

    for item, expected in [('constant.flux', [0, 0, 0]),
                           ('constant.cell_balance', [0, 0]),
                           ('constant.original_residual', [0, 0])]:
        add('physical.'+item, item, expected)
    f = physical()
    f['cells'][1]['T'] = 302
    f['equation']['x'] = [0, 2]
    # Internal G=2 W/K; outward internal powers -4,+4, insulated exterior.
    add('changed_temperature.balance', 'constant.cell_balance', [-4, 4], f)
    add('changed_temperature.residual', 'constant.original_residual', [4, -4], f)
    f = physical()
    f['field'] = dict(kind='affine', axis='x', offset=300, gradient=2)
    for i, cell in enumerate(f['cells']):
        cell['T'] = 301 + 2*i
    f['equation']['x'] = [1, 3]
    f['boundary'] = dict(xmin_T=300, xmax_T=304)
    f['face_outward'] = [4, -4, 0, 0, 0, 0]
    add('physical.affine_flux', 'affine.fourier', -4, f)
    add('physical.affine_sides', 'affine.side_power', [4, -4, 0, 0, 0, 0], f)
    bad_flux = copy.deepcopy(f)
    bad_flux['face_outward'][1] = 4
    add('direct.sign_flip', 'affine.side_power', 'REJECT', bad_flux, 'face.direction')
    load = physical()
    load['sources'] = [dict(die_id=d, kind='background', power=q)
                       for d, q in [('A', 2), ('B', 6)]]
    for cell, q in zip(load['cells'], [2, 6]):
        cell['Q'] = q
    load['equation']['rhs'] = [2, 6]
    add('physical.total', 'source.total', 8, load)
    add('physical.load_moment', 'source.load_moment', [10, 4, 4], load)
    for name, diagnostic, change in [
        ('missing_source', 'source.total', lambda f: f['sources'].pop()),
        ('duplicate_die', 'identity', lambda f: f.update(die_ids=['A', 'A'])),
        ('wrong_unit', 'UNIT_MISMATCH', lambda f: f['units'].update(power='kW')),
        ('wrong_die', 'source.per_die', lambda f: f['sources'][0].update(die_id='B')),
        ('same_watts_wrong_die', 'source.per_die', lambda f: (f['sources'][0].update(die_id='B'), f['sources'][1].update(die_id='A'))),
        ('rhs', 'operator.rhs', lambda f: f['equation'].update(rhs=[3, 6])),
        ('conductance', 'operator.conductance', lambda f: f['equation'].update(gx_W_K=[4])),
        ('dof', 'validation.reference', lambda f: f['equation'].update(dof_cv=[0, 99])),
        ('reference', 'validation.reference', lambda f: f['equation'].update(reference=None)),
        ('layers', 'validation.layer', lambda f: f.update(layers=[])),
        ('material', 'validation.material', lambda f: f.update(tensor=[])),
        ('empty_cv', 'validation.cells', lambda f: f.update(cells=[])),
        ('volume', 'validation.volume', lambda f: f['cells'][0].update(volume=-1)),
        ('duplicate_cell', 'identity', lambda f: f['cells'][1].update(cell_id=0)),
    ]:
        f = copy.deepcopy(load)
        change(f)
        add('direct.'+name, 'source.total', 'REJECT', f, diagnostic)
    f = physical()
    f['boundary'] = dict(top_h=4, cell_T=301, ambient_T=303)
    add('physical.robin', 'robin.series', dict(B=2, face_T=302, outward=-4), f)
    f = physical()
    f['spot'] = dict(bounds=[0, .5, 0, 1, 0, 1], power=1)
    f['cells'][0]['Q'] = 1
    add('physical.eccentric', 'eccentric.moments',
        dict(geometry=[.25, .5, .5], load=[.5, .5, .5]), f)
    f = physical()
    f.update(spots=[[0, .5], [.25, .75]], spot_power=[1, 1], domain=[0, 1])
    add('physical.overlap_outside', 'overlap.outside', .25, f)
    add('physical.overlap_power', 'overlap.power', 2, f)
    for item, key in [('empty.spots', 'spots'), ('empty.refinements', 'refinements')]:
        f = physical()
        f[key] = []
        add('physical.'+item, item, 2, f)
    f = physical()
    f['die_ids'] = ['a', 'A']
    add('physical.case_sensitive', 'identifiers.case_sensitive', ['A', 'a'], f)
    f = physical()
    f['selected_cells'], f['temperatures'] = [1, 0], [304, 304]
    for c in f['cells']:
        c['T'] = 304
    add('physical.tie_order', 'peak.tie_order', [0, 1], f)
    f = physical()
    f['cells'][0]['Q'], f['cells'][1]['Q'] = -1, 1
    add('local.cancelled_global', 'constant.cell_balance', [1, -1], f)
    f = physical()
    f['axes']['x'] = [0, 1, 4]
    f['cells'][1].update(volume=3, center=[2.5, .5, .5], T=304, die_id='A')
    f['probe'] = dict(coordinates=[.5, .5, .5], material_side='A', read_method='cv-cell/1')
    for item, expected in [('readout.mean', 303), ('readout.peak', 304),
                           ('readout.original_hotspot', 300)]:
        add('physical.'+item, item, expected, f)
    f['cells'][0]['cell_id'], f['cells'][1]['cell_id'] = 10, 42
    add('identity.new_peak', 'readout.new_peak', 42, f)
    f = physical()
    add('physical.zero_source', 'zero_source.readout',
        dict(mean=300, peak=300, candidates=[0], volume=1), dict(f, selected_die='A'))
    # A occupies (1,0,0), B (0,1,0): linear consecutive CVs share no face.
    f = physical()
    f['axes'] = dict(x=[0, 1, 2], y=[0, 1, 2, 3], z=[0, 1, 2, 3, 4])
    f['cells'] = []
    for j, i, k in itertools.product(range(3), range(2), range(4)):
        c = (j*2+i)*4+k
        d = 'A' if c == 7 else 'B' if c == 8 else 'C'
        f['cells'].append(dict(cell_id=c, block_id=0, die_id=d, volume=1,
                               center=[i+.5, j+.5, k+.5], Q=0, T=300))
    # Complete the physical mapping after expanding from two to 24 CVs.
    f['equation'].update(dof_cv=list(range(24)), cv_dof=list(range(24)),
                         rhs=[0]*24, x=[0]*24)
    f['selected_die'] = 'A'
    add('topology.no_row_wrap', 'neighbors.ids', ['C'], f)
    f['index_queries'] = [[i, j, k] for j, i, k in itertools.product(range(3), range(2), range(4))]
    add('topology.all_24', 'index.non_square', list(range(24)), f)
    for name, threshold, inclusive in [('global_W', 1e-9, False), ('cell_W', 1e-8, False),
                                        ('brief_residual', 1e-12, True)]:
        for sign in [1, -1]:
            for n, v in enumerate([0, math.nextafter(threshold, 0), threshold,
                                   math.nextafter(threshold, math.inf)]):
                f = physical()
                f['gate'] = dict(name=name, value=sign*v)
                ok = v <= threshold if inclusive else v < threshold
                add(f'locked.{name}.{sign}.{n}', 'gate.'+name, 'PASS' if ok else 'FAIL', f)
    return cases


def run(exe, completed=None):
    completed = [] if completed is None else completed
    failed = 0
    cases = vectors()
    names = [c[0] for c in cases]
    assert len(names) == len(set(names)) and len(names) == 64, 'extended inventory missing/duplicate'
    from harness_integrity import inventory, validate_row
    inventory(json.loads(Path(__file__).with_name('required_extended.json').read_text()), names)
    bad = physical()
    bad['spot'] = dict(bounds=[0, .5], power=1)
    cases.append(('regression.truncated_spot', 'eccentric.moments', 'REJECT', bad, 'validation.reference'))
    bad = physical()
    bad['cells'][1]['T'] = 302
    bad['equation']['x'] = [0, 2]
    bad['equation']['gx_W_K'] = [4]
    cases.append(('regression.residual_recorded_conductance', 'constant.original_residual',
                  'REJECT', bad, 'operator.conductance'))
    for name, supplied, expected, diagnostic in [
        ('coherent', [3, 10], [3, 10], None),
        ('old_constants', [4, 8], 'REJECT', 'topology.index'),
    ]:
        bad = physical()
        bad['axes'] = dict(x=[0, 1, 2, 3], y=[0, 1, 2], z=[0, 1, 2])
        bad['cells'] = [dict(cell_id=(j*3+i)*2+k, block_id=0, die_id='A', volume=1,
                             center=[i+.5, j+.5, k+.5], Q=0, T=300)
                        for j, i, k in itertools.product(range(2), range(3), range(2))]
        bad['blocks'] = [dict(block_id=0, source_id=-1, region=0, tensor=0)]
        bad['die_ids'] = ['A']
        bad['equation'].update(dof_cv=list(range(12)), cv_dof=list(range(12)),
                               x=[0]*12, rhs=[0]*12, gx_W_K=[2]*8,
                               gy_W_K=[2]*6, gz_W_K=[2]*6)
        bad['index_queries'] = [[1, 0, 1], [2, 1, 0]]
        bad['mutation'] = dict(field='index_values', value=supplied)
        cases.append(('regression.topology.'+name, 'index.non_square', expected, bad, diagnostic))
    with tempfile.TemporaryDirectory(prefix='account-physical-') as directory:
        for name, item, expected, fixture, diagnostic in cases:
            started = time.monotonic()
            fixture.update(case_id=name, requested_item=item, reference_result=expected)
            path = Path(directory) / (name+'.json')
            path.write_text(json.dumps(fixture, allow_nan=False))
            try:
                p = subprocess.run([exe, str(path)], capture_output=True, text=True, timeout=5)
                report = json.loads(p.stdout)
                errors = []
                if p.returncode != (1 if diagnostic else 0):
                    errors.append(f'exit={p.returncode}, expected={1 if diagnostic else 0}')
                rows = report['implementation']
                row = next((r for r in rows if r['case_id'] == name), None)
                if row is None:
                    errors.append('missing structured finding')
                else:
                    if not exact(row['actual'], expected):
                        errors.append(f'actual={row["actual"]!r}, expected={expected!r}')
                    if not exact(row.get('expected'), expected):
                        errors.append('report expected differs from independent reference')
                    if row['status'] != ('FAIL' if diagnostic else 'PASS'):
                        errors.append(f'status={row["status"]}, expected={"FAIL" if diagnostic else "PASS"}')
                    if diagnostic and row.get('diagnostic') != diagnostic:
                        errors.append(f'diagnostic={row.get("diagnostic")}, expected={diagnostic}')
                assert report['solver_calls'] == 0
                assert report['eligible'] is False and report['retain_baseline'] is True
                assert not errors, '; '.join(errors)
                validate_row(report,name,expected,diagnostic)
                print('PASS extended.'+name)
            except (AssertionError, ValueError, KeyError, subprocess.TimeoutExpired) as error:
                failed += 1
                print(f'FAIL extended.{name}: {error}', flush=True)
            finally:
                completed.append(name)
                print(f'COST extended.{name} wall_s={time.monotonic()-started:.6f} cells={len(fixture["cells"])} sources={len(fixture["sources"])}')
    print(json.dumps(dict(extended_executed=len(completed), extended_failures=failed, skips=0)))
    return failed
