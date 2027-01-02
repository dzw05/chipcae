"""Deterministic synthetic inputs and handwritten expectations; no SUT imports."""
import copy
import json
from pathlib import Path

CASES = []

def add(name, steps):
    CASES.append({'name': name, 'steps': steps})

def step(op, expect, **args):
    return {'request': {'op': op, **args}, 'expect': expect}

def good(**fields):
    return {'ok': True, **fields}

def bad(code, field='/'):
    return {'ok': False, 'errors.0.code': code, 'errors.0.field': field,
            'errors.0.reason': {'nonempty': True},
            'errors.0.affected_object': {'nonempty': True},
            'errors.0.next_action': {'nonempty': True},
            'errors.0.scope': {'nonempty': True}, 'state_unchanged': True}

def source(sid, namespace='board', **extra):
    return dict(project_id='P', namespace=namespace, source_id=sid,
                object_type='die', display_name='same', layer_id='L2',
                material_id='M3', rect_um=[0, 0, 160, 160], **extra)

A, B = source('a'), source('b')
initial = step('reconcile', good(), candidates=[A, B])
add('identity/reorder-and-rename', [initial,
    step('reconcile', good(identity={'a': 'die-1', 'b': 'die-2'}),
         candidates=[dict(B, display_name='renamed'), A])])
add('identity/persist-reload', [initial, step('save_map', good(), path='map.json'),
    step('load_map', good(), path='map.json'),
    step('reconcile', good(identity={'a': 'die-1', 'b': 'die-2'}), candidates=[B, A])])
add('identity/ambiguous-name', [initial, step('reconcile', bad('IDENTITY_AMBIGUOUS'),
    candidates=[dict(A, source_id=None), dict(B, source_id=None)])])
add('identity/namespace-case-utf8', [step('reconcile', good(ids=['die-1', 'die-2', 'die-3', 'die-4']),
    candidates=[source('é'), source('a'), source('A'), source('a', 'other')])])
add('identity/idempotent', [initial, step('reconcile', good(identity={'a': 'die-1', 'b': 'die-2'}), candidates=[A, A, B])])
for name, candidates in [('conflicting-evidence', [A, dict(A, material_id='M1')]),
                         ('duplicate-engineering-id', [dict(A, die_id='x'), dict(B, die_id='x')])]:
    add('identity/'+name, [initial, step('reconcile', bad('CONFLICT'), candidates=candidates)])
add('identity/delete-no-reuse', [initial, step('reconcile', good(), candidates=[B]),
    step('reconcile', good(identity={'b': 'die-2', 'c': 'die-3'}), candidates=[B, source('c')])])
add('identity/explicit-restore', [initial, step('reconcile', good(), candidates=[B]),
    step('restore', good(die_id='die-1'), source=A, evidence={'deleted_source': A})])
add('identity/restore-without-evidence', [initial, step('restore', bad('IDENTITY_AMBIGUOUS'), source=A)])
add('identity/reintroduced-source-is-new', [initial, step('reconcile', good(), candidates=[B]),
    step('reconcile', good(identity={'a': 'die-3', 'b': 'die-2'}), candidates=[A, B])])
add('identity/spot-parent-fixed', [step('reconcile', good(), candidates=[dict(A, object_type='spot', parent='D1')]),
    step('reconcile', bad('CONFLICT'), candidates=[dict(A, object_type='spot', parent='D2')])])
add('identity/counter-overflow', [step('reconcile', bad('OVERFLOW'), next_id=18446744073709551615, candidates=[A, B])])
for failure in ['write', 'sync', 'rename']:
    add('persistence/atomic-'+failure, [initial, step('save_map', good(), path='map.json'),
        step('save_map', bad('IO_ERROR'), path='map.json', fault=failure),
        step('load_map', good(identity={'a': 'die-1', 'b': 'die-2'}), path='map.json')])
for fault, code in [('wrong-version', 'UNSUPPORTED'), ('corrupt-digest', 'INTEGRITY_FAILED'), ('duplicate-key', 'CONFLICT')]:
    add('persistence/'+fault, [initial, step('load_map', bad(code), fixture_fault=fault)])

case = {'schema': 'chipcae.screen-case/1', 'footprint_um': [320, 240],
    'materials': [{'material_id': 'M1', 'k_W_mK': 12}, {'material_id': 'M2', 'k_W_mK': 8}, {'material_id': 'M3', 'k_W_mK': 45}],
    'layers': [{'layer_id': 'L1', 'thickness_um': 40, 'material_id': 'M1'}, {'layer_id': 'L2', 'thickness_um': 40, 'material_id': 'M2'}],
    'dies': [{'die_id': 'D1', 'display_name': 'synthetic', 'layer_id': 'L2', 'material_id': 'M3', 'rect_um': [0, 0, 160, 160], 'power_W': 1,
              'spots': [{'spot_id': 'S1', 'rect_um': [20, 20, 60, 60], 'power_W': .25}, {'spot_id': 'S2', 'rect_um': [40, 40, 80, 80], 'power_W': .125}]},
             {'die_id': 'D2', 'display_name': 'other', 'layer_id': 'L2', 'material_id': 'M3', 'rect_um': [160, 0, 320, 160], 'power_W': 1, 'spots': []}],
    'boundary': {'ambient_C': 35, 'bottom_C': 35, 'top_W_m2K': 5000, 'stress_free_C': 25, 'sides': 'adiabatic', 'contact': 'none'},
    'metrics': ['die_peak', 'hotspot']}
# Rule responses below are handwritten synthetic adapter inputs, not a rule implementation.
rows = [{'die_id': 'D1', 'power_W': 1, 'background_W': .625,
         'spots': [{'spot_id': 'S1', 'power_W': .25}, {'spot_id': 'S2', 'power_W': .125}]},
        {'die_id': 'D2', 'power_W': 1, 'background_W': 1, 'spots': []}]
build = step('build_snapshot', good(), case=case, upstream_mW=[1000, 250, 125],
             rule_fixture={'ok': True, 'case': case, 'rows': rows, 'total_W': 2})
add('power/mW-once-overlap-background', [dict(build, expect=good(**{'case.dies.0.power_W': 1, 'rows': rows, 'upstream_mW': [1000, 250, 125]}))])
scaled = copy.deepcopy(case)
scaled['dies'][0]['power_W'] = 2
scaled['dies'][0]['spots'][0]['power_W'] = .5
scaled['dies'][0]['spots'][1]['power_W'] = .25
add('power/scale', [build, step('edit_snapshot', good(**{'case': scaled, 'rows.0.background_W': 1.25, 'history_unchanged': True}),
    edit={'op': 'set', 'die_id': 'D1', 'power_W': 2, 'distribution': 'scale'},
    rule_fixture={'ok': True, 'case': scaled, 'background_W': 1.25})])
zero = copy.deepcopy(case)
zero['dies'][0].update(power_W=0, spots=[])
clear = step('edit_snapshot', good(**{'case': zero, 'history_unchanged': True}),
    edit={'op': 'set', 'die_id': 'D1', 'power_W': 0, 'distribution': 'clear'}, rule_fixture={'ok': True, 'case': zero})
add('power/zero-keeps-geometry', [build, clear])
add('power/repower-needs-distribution', [build, clear, step('edit_snapshot', bad('INVALID_INPUT'), edit={'op': 'set', 'die_id': 'D1', 'power_W': 1})])
for distribution in ['uniform', case['dies'][0]['spots']]:
    restored = copy.deepcopy(case)
    if distribution == 'uniform':
        restored['dies'][0]['spots'] = []
    add('power/repower-'+('uniform' if isinstance(distribution, str) else 'explicit'), [build, clear,
        step('edit_snapshot', good(case=restored, history_unchanged=True),
             edit={'op': 'set', 'die_id': 'D1', 'power_W': 1, 'distribution': distribution}, rule_fixture={'ok': True, 'case': restored})])
for name, edit, result in [
    ('transfer-insufficient', {'op': 'transfer', 'from_die_id': 'D1', 'to_die_id': 'D2', 'power_W': 2, 'receiver_distribution': 'scale'}, bad('INVALID_INPUT')),
    ('transfer-invalid-distribution', {'op': 'transfer', 'from_die_id': 'D1', 'to_die_id': 'D2', 'power_W': .5, 'receiver_distribution': []}, bad('INVALID_INPUT')),
    ('move-fractional', {'op': 'move', 'die_id': 'D1', 'spot_id': 'S1', 'delta_um': [.5, 0]}, bad('INVALID_INPUT')),
    ('move-outside', {'op': 'move', 'die_id': 'D1', 'spot_id': 'S1', 'delta_um': [200, 0]}, bad('INVALID_INPUT'))]:
    add('power/'+name, [build, step('edit_snapshot', result, edit=edit, rule_fixture={'ok': False, 'errors': [{'code': 'INVALID_INPUT'}]})])
add('power/all-zero', [build, clear, step('edit_snapshot', bad('INVALID_INPUT'), edit={'op': 'set', 'die_id': 'D2', 'power_W': 0, 'distribution': 'clear'}, rule_fixture={'ok': False, 'errors': [{'code': 'INVALID_INPUT'}]})])
moved = copy.deepcopy(case)
moved['dies'][0]['spots'][0]['rect_um'] = [21, 22, 61, 62]
add('power/move-integer', [build, step('edit_snapshot', good(case=moved, history_unchanged=True),
    edit={'op': 'move', 'die_id': 'D1', 'spot_id': 'S1', 'delta_um': [1, 2]}, rule_fixture={'ok': True, 'case': moved})])
transferred = copy.deepcopy(case)
transferred['dies'][0].update(power_W=.5, spots=[dict(case['dies'][0]['spots'][0], power_W=.125), dict(case['dies'][0]['spots'][1], power_W=.0625)])
transferred['dies'][1]['power_W'] = 1.5
add('power/transfer-atomic', [build, step('edit_snapshot', good(case=transferred, history_unchanged=True),
    edit={'op': 'transfer', 'from_die_id': 'D1', 'to_die_id': 'D2', 'power_W': .5, 'receiver_distribution': 'scale'}, rule_fixture={'ok': True, 'case': transferred})])
for field, value in [('dies', []), ('schema', 'wrong'), ('metrics', ['UNKNOWN']), ('loads', []), ('materials', []), ('layers', [])]:
    invalid = dict(case, **{field: value})
    add('input/'+field, [step('build_snapshot', bad('INVALID_INPUT', '/'+field), case=invalid)])
for name, field, value in [('missing-layer', 'layer_id', 'absent'), ('missing-material', 'material_id', 'absent'), ('degenerate', 'rect_um', [0, 0, 0, 160]), ('negative-volume', 'rect_um', [160, 0, 0, 160]), ('overflow', 'rect_um', [0, 0, 2**64, 160]), ('nan', 'power_W', 'NaN'), ('inf', 'power_W', 'Infinity')]:
    invalid = copy.deepcopy(case)
    invalid['dies'][0][field] = value
    add('input/'+name, [step('build_snapshot', bad('INVALID_INPUT', '/dies/0/'+field), case=invalid)])
for name, context in [('missing-bindings', {}), ('fractional-um', {'dbu_m': .0000005}), ('rotation', {'rotation_degrees': 45}), ('mirror', {'mirror': True}), ('nonrectangle', {'outline': [[0, 0], [10, 0], [5, 5]]})]:
    add('ecad/'+name, [step('adapt_ecad', bad('INVALID_INPUT'), component={'id': 'C1', 'package': 'P1', 'position': [1, 1]}, context=context)])
add('ecad/explicit-bindings', [step('adapt_ecad', good(**{'candidate.source_id': 'C1', 'candidate.rect_um': [0, 0, 160, 160]}),
    component={'id': 'C1', 'package': 'P1', 'position': [0, 0], 'outline': [[0, 0], [160, 0], [160, 160], [0, 160]]},
    context={'project_id': 'P', 'namespace': 'board', 'layer_id': 'L2', 'material_id': 'M3', 'dbu_m': .000001})])
for name, args, expect in [
    ('missing-lock', {'lock': None}, dict(bad('UNSUPPORTED'), eligible=False)),
    ('digest-mismatch', {'lock': {'digest': '0'*64, 'bytes': 'different'}}, dict(bad('INTEGRITY_FAILED'), eligible=False)),
    ('unverified', {'lock_status': 'UNVERIFIED'}, good(eligible=False, **{'evidence.0.status': 'UNVERIFIED', 'evidence.0.owner': 'Zhiwei', 'evidence.0.source': {'nonempty': True}})),
    ('conflict', {'lock_status': 'CONFLICT'}, good(eligible=False, **{'evidence.0.status': 'CONFLICT', 'evidence.0.owner': 'Zhiwei', 'evidence.0.source': {'nonempty': True}}))]:
    add('evidence/'+name, [step('production_request', expect, **args)])
add('evidence/missing-boundary-vectors', [step('collect_evidence', good(eligible=False, **{'evidence.0.status': 'UNVERIFIED', 'evidence.0.owner': 'Zhiwei', 'evidence.0.missing': ['B=0', 'original-boundary', 'adjacent-representable']}), lock_vectors=None)])
for blocks, ok in [([2, 10], True), ([10, 2], False), ([2, 2], False)]:
    add('ordering/blocks-'+str(blocks), [step('serialize', good(block_id=blocks) if ok else bad('INVALID_INPUT'), block_id=blocks)])
add('ordering/physical-order', [step('serialize', good(layer_ids=['L2', 'L1'], connectivity=[10, 2], coordinates=[160, 0]), layer_ids=['L2', 'L1'], connectivity=[10, 2], coordinates=[160, 0])])
add('ordering/utf8', [step('serialize', good(ids=['A', 'a', 'z', 'é', '中']), ids=['中', 'é', 'z', 'a', 'A'])])
add('serialization/f8-bits', [step('roundtrip', good(bits=['8000000000000000', '3fb999999999999a', '0000000000000001', '7fefffffffffffff']), bits=['8000000000000000', '3fb999999999999a', '0000000000000001', '7fefffffffffffff'])])
# RFC 8785 canonicalization known answer, SHA computed only from independent literal bytes.
import hashlib
canonical = b'["test","screen-c14n/1",{"a":1,"z":0}]'
add('serialization/canonical-digest', [step('digest', good(canonical=canonical.decode(), sha256=hashlib.sha256(canonical).hexdigest()), object_type='test', version='screen-c14n/1', payload={'z': 0, 'a': 1})])
add('serialization/original-byte-digest', [step('digest_raw', good(sha256=hashlib.sha256(b'a\n').hexdigest()), raw='a\n')])
for corruption in ['wrong-binding', 'wrong-shape', 'nonfinite', 'missing-errors']:
    add('adapter/response-'+corruption, [build, step('edit_snapshot', bad('INVALID_INPUT'), rule_response_fault=corruption, edit={'op': 'validate'})])

add('identity/name-only-unique-evidence', [initial, step('reconcile', good(identity={'a': 'die-1', 'b': 'die-2'}), candidates=[dict(A, source_id=None), B], explicit_matches=[{'candidate': 0, 'previous_source': A, 'evidence': ['layer', 'material', 'rect', 'provenance']}])])
add('input/empty-source-id', [step('reconcile', bad('INVALID_INPUT', '/candidates/0/source_id'), candidates=[source('')])])

if __name__ == '__main__':
    path = Path(__file__).parent / 'vectors' / 'acceptance.json'
    path.write_text(json.dumps(CASES, ensure_ascii=False, indent=2, allow_nan=False)+'\n', encoding='utf-8')
