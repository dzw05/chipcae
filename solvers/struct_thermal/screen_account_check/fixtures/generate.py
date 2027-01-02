"""Independent SI rational oracles; never imports or executes the checker.

Leaf protocol: argv[1] is a JSON fixture (schema screen-account-fixture/1).
Report columns contain rows {case_id, expected, actual, status, missing_reason}.
Negative fixtures must exit nonzero and identify the violated accounting item.
"""
import copy
from fractions import Fraction as F
import json
from pathlib import Path

cases = []
base = dict(schema='screen-account-fixture/1',
            units=dict(length='m', power='W', temperature='K', conductivity='W/(m*K)'),
            axes=dict(x=[0, 1, 2], y=[0, 1], z=[0, 1]),
            cells=[dict(cell_id=i, block_id=i, die_id=d, volume=1,
                        center=[float(F(2*i+1, 2)), .5, .5], Q=q, T=300)
                   for i, (d, q) in enumerate([('A', 2), ('B', 6)])],
            blocks=[dict(block_id=i, source_id=-1, region=i, tensor=i) for i in range(2)],
            tensor=[[2, 2, 2], [2, 2, 2]],
            sources=[dict(die_id=d, kind='background', power=q) for d, q in [('A', 2), ('B', 6)]],
            equation=dict(rhs=[2, 6], x=[0, 0], reference=300, precision='f8',
                          order=['x-', 'x+', 'y-', 'y+', 'z-', 'z+']),
            evidence=dict(lock=None, signatures=[], engineering_limits=None))

def add(name, expected, fixture=None, reject=False, item=None):
    cases.append(dict(case_id=name, fixture=copy.deepcopy(fixture or base),
                      expected=expected, reject=reject, item=item or name))

# Scalar probes explicitly isolate a subsystem; full physical cases are separate.
powers = [F(2), F(6)]
centers = [(F(1,2),F(1,2),F(1,2)), (F(3,2),F(1,2),F(1,2))]
add('source.total', int(sum(powers)))
add('source.load_moment', [int(sum(q*c[d] for q,c in zip(powers,centers))) for d in range(3)])
add('source.background', [2, 6])
add('constant.flux', [0, 0, 0], dict(base, field=dict(kind='constant', T=300, Q=0)))
add('constant.cell_balance', [0, 0], dict(base, field=dict(kind='constant', T=300, Q=0)))
add('constant.original_residual', [0, 0], dict(base, field=dict(kind='constant', T=300, Q=0)))
add('affine.fourier', -4, dict(base, field=dict(kind='affine', axis='x', offset=300, gradient=2)))
add('affine.side_power', [4, -4, 0, 0, 0, 0], dict(base, field=dict(kind='affine', axis='x', offset=300, gradient=2)))
add('robin.series', dict(B=int(1/(1/F(4)+1/F(4))), face_T=302, outward=-4),
    dict(base, axes=dict(x=[0,1], y=[0,1], z=[0,1]),
         field=dict(kind='affine', axis='z', offset=300, gradient=2),
         boundary=dict(bottom_T=300, top_h=4, ambient_T=303, cell_T=301)))
add('eccentric.moments', dict(geometry=[.25,.5,.5], load=[.5,.5,.5]),
    dict(base, spot=dict(bounds=[0,.5,0,1,0,1], power=1)))
add('overlap.outside', .25, dict(base, spots=[[0,.5], [.25,.75]], domain=[0,1]))
add('overlap.power', 2, dict(base, spots=[[0,.5], [.25,.75]], spot_power=[1,1]))
r = copy.deepcopy(base)
r['cells'][0].update(volume=1, T=300, Q=0)
r['cells'][1].update(volume=3, T=304, Q=0, die_id='A')
r['probe'] = dict(coordinates=[.5,.5,.5], material_side='A', read_method='cv-cell/1')
for name, expected in [('readout.mean',303), ('readout.peak',304), ('readout.original_hotspot',300),
                       ('readout.new_peak',1), ('readout.outside_spot_peak',304)]:
    add(name, expected, r)
add('zero_source.readout', dict(mean=300, peak=300, candidates=[0], volume=1),
    dict(base, selected_die='A', source_override=0))
add('neighbors.ids', ['B'], dict(base, selected_die='A'))
add('identifiers.case_sensitive', ['A','a'], dict(base, die_ids=['A','a']))
add('empty.spots', 2, dict(base, spots=[]))
add('empty.refinements', 2, dict(base, refinements=[]))
add('peak.tie_order', [0,1], dict(base, selected_cells=[0,1], temperatures=[304,304]))
add('index.non_square', [4,8], dict(base, axes=dict(x=[0,1,2], y=[0,1,2,3], z=[0,1,2,3,4]), index_queries=[[1,0,0],[0,1,0]]))

# Each fault is its own process; the declared mutation is applied to the fixture.
faults = {
 'missing_source': ('sources', base['sources'][:1], 'source.total'),
 'duplicate_die': ('die_ids', ['A','A'], 'identity'),
 'wrong_unit': ('units', dict(base['units'], power='kW'), 'UNIT_MISMATCH'),
 'sign_flip': ('face_outward', [4,4], 'face.direction'),
 'scaled_power': ('Q', [2000,6000], 'source.total'),
 'wrong_die': ('source_die_ids', ['B','A'], 'source.per_die'),
 'geometry_as_load': ('load_moment', [.25,.5,.5], 'source.load_moment'),
 'rhs_tamper': ('rhs', [3,6], 'operator.rhs'),
 'conductance_tamper': ('gx_W_K', [4,0], 'operator.conductance'),
 'mirrored_flux': ('internal_outward', [4,4], 'face.jump'),
 'cancelled_local': ('cell_balance', [1,-1], 'balance.local'),
 'wrong_peak': ('reported_peak', 301, 'readout.peak'),
 'duplicate_cell': ('cell_ids', [0,0], 'identity'),
 'missing_layer': ('layers', [], 'validation.layer'),
 'missing_material': ('tensor', [], 'validation.material'),
 'missing_reference': ('reference', None, 'validation.reference'),
 'empty_cv': ('cells', [], 'validation.cells'),
 'nan': ('T_bits', '7ff8000000000000', 'validation.finite'),
 'inf': ('T_bits', '7ff0000000000000', 'validation.finite'),
 'negative_volume': ('volume', -1, 'validation.volume'),
 'zero_volume': ('volume', 0, 'validation.volume'),
 'overflow': ('dimensions', [2**62,4,4], 'validation.overflow'),
 'illegal_reference': ('dof_cv', [0,99], 'validation.reference'),
 'old_index': ('index_values', [1,2], 'topology.index'),
}
for name, (key, value, item) in faults.items():
    f = copy.deepcopy(base)
    f['mutation'] = dict(field=key, value=value)
    add('reject.'+name, 'REJECT', f, True, item)

# Original inequalities are probes, not engineering certification.
import math
for name, threshold, inclusive in [('relative',3e-10,True), ('global_W',1e-9,False),
                                    ('cell_W',1e-8,False), ('brief_residual',1e-12,True)]:
    for sign in [1,-1]:
        for pos, value in enumerate([math.nextafter(threshold,0),threshold,math.nextafter(threshold,math.inf)]):
            passed = abs(value) <= threshold if inclusive else abs(value) < threshold
            add(f'gate.{name}.{sign}.{pos}', 'PASS' if passed else 'FAIL',
                dict(base, gate=dict(name=name, value=sign*value, threshold=threshold, inclusive=inclusive)))
for missing in ['lock','signature','method','check_item','limit','order','precision','production_stages','tree_RSS_PSS','integration']:
    add('evidence.'+missing, 'UNVERIFIED', dict(base, missing_evidence=missing))
add('cost.solver_calls',0)
add('cost.retain_baseline',True)
add('eligibility',False)
import argparse
parser = argparse.ArgumentParser()
parser.add_argument('--output-dir', type=Path, default=Path(__file__).parent)
out = parser.parse_args().output_dir
out.mkdir(parents=True, exist_ok=True)
(out / 'cases.json').write_text(json.dumps(cases, indent=2, allow_nan=False)+'\n')
