"""Deterministic PUBLIC synthetic vectors; expected values never use the SUT.

Run from any directory: python3 -B generate.py. This writes only alongside itself.
The adapter envelope is private test transport, not screen/1 or comparison/1.
"""
import copy
import hashlib
import json
import math
import pathlib

ROOT = pathlib.Path(__file__).resolve().parent
CASES = []


def encoded(value):
    return json.dumps(value, ensure_ascii=False, separators=(',', ':'), allow_nan=False)


def add(name, request, assertions, **extra):
    CASES.append(dict(name=name, request=request, assertions=assertions, **extra))


def key(**changes):
    value = dict(source_result_id='R01', die_id='D1', frame='design',
                 xyz_um=[10, 20, 30], material_side='silicon', read_method='cv-cell/1')
    value.update(changes)
    return value


def die(name, peak, xyz, power):
    return dict(die_id=name, native_region_id=name, peak_C=peak, peak_xyz_um=xyz,
                power_W=power, volume_m3=1e-12, material_side='silicon',
                read_method='cv-cell/1', candidates=[dict(temperature_C=peak,
                xyz_um=xyz, material_side='silicon', support_key='cv:1')])


def result(rid, did, peak, xyz, neighbor):
    payload = dict(result_id=rid, design_id=did, method='cc_struct_tpfa/1',
                   native_mesh_sig='a'*64, read_method='cv-cell/1',
                   temperature_reference=dict(kind='absolute_C', ambient_C=35),
                   dies=[die('D1', peak, xyz, .08), die('D2', neighbor, [1, 2, 3], 0)],
                   probes=[dict(key=key(), temperature_C=60 if rid == 'R01' else 58,
                                origins=['previous_peak'], valid=True)],
                   files=[dict(name='field', path=rid+'.bin', bytes=3,
                               sha256=hashlib.sha256(b'abc').hexdigest())])
    raw = encoded(payload)
    return dict(raw=raw, result_hash=hashlib.sha256(raw.encode()).hexdigest(),
                binding={k: payload[k] for k in ('result_id', 'design_id', 'method',
                         'native_mesh_sig', 'read_method')}, payload=payload)


SOURCE = dict(project_id='P', results={
    'R01': result('R01', 'V01', 60, [10, 20, 30], 40),
    'R02': result('R02', 'V02', 62, [13, 18, 35], 41)},
    relations=dict(design_parent_id='V00', reuse_sources=['reuse:actual-branch']),
    rules={'rule:60': dict(version='rules/1', limit_C=60)},
    validation={'validation:unsigned': dict(signed=False, source='synthetic-only')},
    costs={'cost:R01': dict(result_id='R01'), 'cost:R02': dict(result_id='R02')},
    reuse={'reuse:actual-branch': dict(source_result_id='R00', object_id='K')})
REQUEST = dict(op='compare', project_id='P', comparison_id='CMP01', left='R01', right='R02',
               purpose='hypothesis', rule_ref='rule:60',
               validation_refs=['validation:unsigned'], cost_refs=['cost:R02', 'cost:R01'],
               source=SOURCE)
COMMON = {'/comparison/schema': 'comparison/1', '/comparison/additional_heat_solves': 0,
          '/comparison/eligible': False, '/comparison/comparability/status': 'unverified',
          '/observations/solver_calls': 0, '/observations/result_id_allocations': 0,
          '/comparison/relations/design_parent_id': 'V00',
          '/comparison/relations/reuse_sources': ['reuse:actual-branch'],
          '/comparison/relations/comparison_baseline_result_id': 'R01',
          '/comparison/evidence/rule_version': 'rules/1',
          '/comparison/evidence/validation_refs': ['validation:unsigned'],
          '/comparison/cost_refs': ['cost:R01', 'cost:R02']}


def positive(name, change=None, expected=None, checks=None):
    req = copy.deepcopy(REQUEST)
    if change:
        change(req)
    assertions = dict(COMMON)
    assertions.update(expected or {})
    add(name, req, assertions, checks=checks or [], writes=True)


def mutate_payload(req, side, path, value):
    obj = req['source']['results'][side]
    target = obj['payload']
    for part in path[:-1]:
        target = target[part]
    target[path[-1]] = value
    if len(path) == 1 and path[0] in obj['binding']:
        obj['binding'][path[0]] = value
    obj['raw'] = encoded(obj['payload'])
    obj['result_hash'] = hashlib.sha256(obj['raw'].encode()).hexdigest()


def negative(name, op, code, pointer):
    add(name, op, {'/diagnostics/0/code': code, '/diagnostics/0/pointer': pointer,
                  '/observations/solver_calls': 0, '/observations/result_id_allocations': 0},
        checks=[dict(kind='nonempty', path='/diagnostics/0/reason'),
                dict(kind='nonempty', path='/diagnostics/0/object')], writes=False)


positive('old_point_cools_new_peak_heats_and_zero_power_neighbor', expected={
    '/comparison/dies/0/die_id': 'D1', '/comparison/dies/0/old_point/left_C': 60,
    '/comparison/dies/0/old_point/right_C': 58, '/comparison/dies/0/old_point/delta_K': -2,
    '/comparison/dies/0/peak_delta_K': 2, '/comparison/dies/0/peak_shift_um': [3, -2, 5],
    '/comparison/dies/1/die_id': 'D2', '/comparison/dies/1/peak_delta_K': 1,
    '/comparison/dies/1/left_power_W': 0, '/comparison/dies/1/right_power_W': 0})
for side in ('left', 'right'):
    for field in ('result_id', 'result_hash', 'design_id', 'method', 'native_mesh_sig', 'read_method'):
        src = SOURCE['results'][REQUEST[side]]
        positive('binding_'+side+'_'+field, expected={
            '/comparison/'+side+'/'+field: src['result_hash'] if field == 'result_hash'
            else src['binding'][field]})


def union(req):
    mutate_payload(req, 'R01', ['dies'], [die('é', 55, [1, 2, 3], 0),
                   die('A', 60, [10, 20, 30], .08), die('𐀀', 50, [1, 2, 3], 0)])
    mutate_payload(req, 'R02', ['dies'], [die('\ue000', 55, [1, 2, 3], 0),
                   die('A', 62, [13, 18, 35], .08)])


positive('utf8_die_union_and_missing_sides', union,
         {'/comparison/dies/0/die_id': 'A', '/comparison/dies/1/die_id': 'é',
          '/comparison/dies/2/die_id': '\ue000', '/comparison/dies/3/die_id': '𐀀',
          '/comparison/dies/1/right_peak_C': None, '/comparison/dies/2/left_peak_C': None},
         [dict(kind='missing', path='/comparison/dies/1/missing', field='right_peak_C'),
          dict(kind='missing', path='/comparison/dies/2/missing', field='left_peak_C')])
for part, wrong in [('source_result_id', 'R99'), ('die_id', 'd1'), ('frame', 'material'),
                    ('xyz_um', [10, 20, 30.0001]), ('material_side', 'copper'),
                    ('read_method', 'another/1')]:
    def mismatch(req, part=part, wrong=wrong):
        mutate_payload(req, 'R02', ['probes', 0, 'key', part], wrong)
    positive('complete_probe_key_'+part, mismatch,
             {'/comparison/dies/0/old_point/right_C': None,
              '/comparison/dies/0/old_point/delta_K': None},
             [dict(kind='missing', path='/comparison/dies/0/old_point/missing',
                   field='right_C', code='POINT_MISSING')])
for name, probes in [('absent', []), ('invalidated', [dict(key=key(), temperature_C=58,
                                                       valid=False, origins=['invalidated'])])]:
    positive('stored_point_'+name, lambda r, p=probes: mutate_payload(r, 'R02', ['probes'], p),
             {'/comparison/dies/0/old_point/right_C': None},
             [dict(kind='missing', path='/comparison/dies/0/old_point/missing',
                   field='right_C', code='POINT_MISSING')])
positive('duplicate_identical_probe_merges_origins', lambda r: mutate_payload(r, 'R02', ['probes'],
         [dict(key=key(), temperature_C=58, valid=True, origins=['z', 'a']),
          dict(key=key(), temperature_C=58, valid=True, origins=['a', 'b'])]),
         checks=[dict(kind='equal', path='/evidence/probes/0/origins', value=['a', 'b', 'z'])])
positive('ties_preserved_and_deterministic', lambda r: mutate_payload(r, 'R02',
         ['dies', 0, 'candidates'], [dict(temperature_C=62, xyz_um=[14, 18, 35],
         material_side='silicon', support_key='cv:2'), dict(temperature_C=62,
         xyz_um=[13, 18, 35], material_side='silicon', support_key='cv:1')]),
         {'/comparison/dies/0/peak_shift_um': None, '/evidence/peaks/D1/ambiguous': True,
          '/evidence/peaks/D1/candidates/0/xyz_um': [13, 18, 35],
          '/evidence/peaks/D1/candidates/1/xyz_um': [14, 18, 35]},
         [dict(kind='length', path='/evidence/peaks/D1/candidates', value=2)])
for limit, margin in [(60, -0.6376821684623586), (61, 0.3623178315376414)]:
    def margin_case(req, limit=limit):
        req['source']['rules']['rule:60']['limit_C'] = limit
        for rid in ('R01', 'R02'):
            mutate_payload(req, rid, ['dies', 0, 'peak_C'], 60.63768216846236)
    positive('R03_unrounded_margin_'+str(limit), margin_case,
             {'/comparison/dies/0/left_margin_K': margin,
              '/comparison/dies/0/right_margin_K': margin})
positive('missing_limit_attributed', lambda r: r['source']['rules']['rule:60'].pop('limit_C'),
         {'/comparison/dies/0/left_margin_K': None, '/comparison/dies/0/right_margin_K': None},
         [dict(kind='missing', path='/comparison/dies/0/missing', field='left_margin_K'),
          dict(kind='missing', path='/comparison/dies/0/missing', field='right_margin_K')])
positive('empty_spots_and_requested_points_valid', lambda r: r.update(spots=[], requested_points=[]))
positive('unknown_mesh_effect_unverified', lambda r: mutate_payload(r, 'R02',
         ['native_mesh_sig'], 'b'*64), {'/comparison/comparability/status': 'unverified'})
# Method values used here must be known frozen methods, not unknown enum injections.
positive('different_discretization_incomparable', lambda r: mutate_payload(r, 'R02',
         ['method'], 'fvm_hmm_face/1'), {'/comparison/comparability/status': 'incomparable',
         '/comparison/dies/0/peak_delta_K': None, '/comparison/dies/0/old_point/delta_K': None})
positive('different_read_method_incomparable', lambda r: mutate_payload(r, 'R02',
         ['read_method'], 'fe-side/1'), {'/comparison/comparability/status': 'incomparable',
         '/comparison/dies/0/peak_delta_K': None})

# Strict read/validation negatives: raw text mutations exercise pre-object duplicate detection.
for name, path, value, code, pointer in [
    ('duplicate_die', ['dies'], [SOURCE['results']['R02']['payload']['dies'][0]]*2, 'INPUT_INVALID', '/dies/1/die_id'),
    ('empty_dies', ['dies'], [], 'INPUT_INVALID', '/dies'),
    ('nonpositive_volume', ['dies', 0, 'volume_m3'], 0, 'INPUT_INVALID', '/dies/0/volume_m3'),
    ('negative_volume', ['dies', 0, 'volume_m3'], -1, 'INPUT_INVALID', '/dies/0/volume_m3'),
    ('wrong_peak_type', ['dies', 0, 'peak_C'], '62', 'INPUT_INVALID', '/dies/0/peak_C'),
    ('unknown_method', ['method'], 'unregistered/1', 'UNSUPPORTED', '/method'),
    ('missing_reference', ['temperature_reference'], None, 'REFERENCE_MISSING', '/temperature_reference'),
    ('duplicate_logical_file', ['files'], [SOURCE['results']['R02']['payload']['files'][0]]*2, 'INPUT_INVALID', '/files/1/name')]:
    req = copy.deepcopy(REQUEST)
    mutate_payload(req, 'R02', path, value)
    negative(name, req, code, pointer)
req = copy.deepcopy(REQUEST)
for i in (0, 1):
    mutate_payload(req, 'R02', ['dies', i, 'power_W'], 0)
negative('whole_package_zero', req, 'INPUT_INVALID', '/dies')
for name, raw, code, pointer in [
    ('empty_input', '', 'INPUT_INVALID', ''),
    ('duplicate_json_key', '{"schema":"screen/1","schema":"screen/1"}', 'INPUT_INVALID', '/schema'),
    ('unknown_schema', '{"schema":"screen/999"}', 'UNSUPPORTED', '/schema'),
    ('nan', '{"peak_C":NaN}', 'INPUT_INVALID', '/peak_C'),
    ('infinity', '{"peak_C":Infinity}', 'INPUT_INVALID', '/peak_C'),
    ('overflow', '{"peak_C":1e999}', 'INPUT_INVALID', '/peak_C'),
    ('wrong_root_type', '[]', 'INPUT_INVALID', '')]:
    negative(name, dict(op='validate_result', raw=raw), code, pointer)
for field in ('result_id', 'design_id', 'method', 'native_mesh_sig', 'read_method'):
    req = copy.deepcopy(REQUEST)
    req['source']['results']['R02']['binding'][field] = 'wrong'
    negative('binding_mismatch_'+field, req, 'INTEGRITY_FAILED', '/right/'+field)
for kind, pointer in [('result_hash', '/right/result_hash'), ('attachment', '/files/0/sha256')]:
    req = copy.deepcopy(REQUEST)
    if kind == 'result_hash':
        req['source']['results']['R02']['result_hash'] = '0'*64
    else:
        mutate_payload(req, 'R02', ['files', 0, 'sha256'], '0'*64)
    negative('wrong_'+kind, req, 'INTEGRITY_FAILED', pointer)
positive('missing_signatures_no_capability', lambda r: r['source'].update(validation={}),
         {'/evidence/capability/status': 'UNVERIFIED'})

# Persistence exercises a series against ONE store and one immutable source.
for change in ('limit', 'rule', 'baseline'):
    steps = [copy.deepcopy(REQUEST), copy.deepcopy(REQUEST)]
    if change == 'limit':
        steps[1]['source']['rules']['rule:60']['limit_C'] = 61
    elif change == 'rule':
        steps[1]['source']['rules']['rule:60']['version'] = 'rules/2'
    else:
        steps[1]['left'] = 'R02'
    add('same_id_changed_'+change, dict(op='scenario', steps=steps),
        {'/steps/1/diagnostics/0/code': 'REQUEST_CONFLICT'}, writes=True,
        checks=[dict(kind='nonempty', path='/steps/1/diagnostics/0/reason'),
                dict(kind='nonempty', path='/steps/1/diagnostics/0/pointer'),
                dict(kind='nonempty', path='/steps/1/diagnostics/0/object'),
                dict(kind='equal_paths', paths=['/steps/0/store_hash', '/steps/1/store_hash'])])
add('identical_retry_original_bytes_and_hash', dict(op='scenario', steps=[REQUEST, REQUEST]), {},
    writes=True, checks=[dict(kind='equal_paths', paths=['/steps/0/assessment_bytes', '/steps/1/assessment_bytes']),
                       dict(kind='equal_paths', paths=['/steps/0/assessment_hash', '/steps/1/assessment_hash'])])
for change in ('limit', 'baseline'):
    second = copy.deepcopy(REQUEST)
    second['comparison_id'] = 'CMP02'
    if change == 'limit':
        second['source']['rules']['rule:60']['limit_C'] = 61
    else:
        second['left'] = 'R02'
    add('reevaluate_'+change+'_preserves_result_and_relations', dict(op='scenario', steps=[REQUEST, second]),
        {'/steps/1/comparison/relations/design_parent_id': 'V00',
         '/steps/1/comparison/relations/reuse_sources': ['reuse:actual-branch'],
         '/steps/1/comparison/additional_heat_solves': 0}, writes=True,
        checks=[dict(kind='equal_paths', paths=['/steps/0/result_bytes', '/steps/1/result_bytes']),
                dict(kind='equal_paths', paths=['/steps/0/result_hashes', '/steps/1/result_hashes'])])

# Each dependency is tested independently, including non-physical execution drift.
OBJECTS = ['M', 'L', 'K', 'b', 'RHS', 'recovery', 'metrics', 'evidence']
REUSE = [
    ('power_only', ['power'], ['RHS', 'recovery', 'metrics', 'evidence']),
    ('zero_power', ['power', 'support'], OBJECTS),
    ('restart_power', ['power', 'support'], OBJECTS),
    ('moved_spots', ['distribution', 'support'], OBJECTS),
    ('fixed_temperature', ['fixed_temperature'], ['b', 'RHS', 'recovery', 'metrics', 'evidence']),
    ('convection', ['convection'], ['K', 'RHS', 'recovery', 'metrics', 'evidence']),
    ('copper', ['copper'], OBJECTS), ('mesh', ['axes'], OBJECTS),
    ('model', ['model'], OBJECTS), ('method', ['method'], OBJECTS),
    ('discretization', ['discretization'], OBJECTS), ('properties', ['properties'], OBJECTS),
    ('pc', ['pc'], OBJECTS), ('solver', ['solver'], OBJECTS),
    ('tolerance', ['tolerance'], OBJECTS), ('process', ['process'], OBJECTS),
    ('transfer', ['transfer'], OBJECTS),
    ('combined', ['power', 'convection', 'fixed_temperature'],
     ['K', 'b', 'RHS', 'recovery', 'metrics', 'evidence'])]
for name, changes, invalid in REUSE:
    baseline = {x: 'original' for x in ['power', 'support', 'distribution', 'fixed_temperature',
                'convection', 'copper', 'axes', 'model', 'method', 'discretization', 'properties',
                'pc', 'solver', 'tolerance', 'process', 'transfer']}
    modified = dict(baseline, **{x: 'changed' for x in changes})
    add('reuse_'+name, dict(op='audit_reuse', left=baseline, right=modified, actual_records=[]),
        {**{'/audit/'+x+'/predicted': 'invalidate' if x in invalid else 'retain' for x in OBJECTS},
         **{'/audit/'+x+'/actual': 'unknown' for x in OBJECTS},
         **{'/audit/'+x+'/hit': False for x in OBJECTS},
         '/full_die_search_required': True}, writes=False)
add('actual_reuse_needs_traceable_record', dict(op='audit_reuse', left={}, right={},
    actual_records=[dict(object_id='K', action='reuse', source='missing:record')]),
    {'/audit/K/actual': 'unknown', '/audit/K/hit': False}, writes=False)
add('isolation_follows_reused_descendants_only', dict(op='affected_descendants', invalid='R01',
    edges=[dict(source='R01', target='R02', action='reuse', evidence_ref='reuse:1'),
           dict(source='R02', target='CMP01', action='derive', evidence_ref='comparison:1'),
           dict(source='R01', target='R03', action='rebuild', evidence_ref='rebuild:1')]),
    {'/affected': ['CMP01', 'R02']}, writes=False)

# nextafter supplies distinct binary64 values, avoiding decimal print rounding at bounds.
for metric, bound, inclusive in [('residual', 3e-10, True), ('cell_balance_W', 1e-8, False),
                                ('global_balance_W', 1e-9, False),
                                *[(f'adiabatic_side_{i}_W', 1e-9, False) for i in range(4)]]:
    for location, value, passed in [('below', math.nextafter(bound, 0), True),
                                   ('equal', bound, inclusive),
                                   ('above', math.nextafter(bound, math.inf), False)]:
        add('threshold_'+metric+'_'+location, dict(op='check_evidence', metric=metric,
            value=value, synthetic=True, signed=False),
            {'/predicate_satisfied': passed, '/capability': 'UNVERIFIED',
             '/verdict': 'UNVERIFIED' if passed else 'FAIL'}, writes=False)
for layer in ('mapping', 'discretization', 'equivalence'):
    add('missing_evidence_'+layer, dict(op='layer_verdicts', evidence={layer: None}),
        {'/'+layer+'/status': 'UNVERIFIED'}, writes=False,
        checks=[dict(kind='nonempty', path='/'+layer+'/source'),
                dict(kind='nonempty', path='/'+layer+'/reason')])

# Literal canonical bytes, deliberately UTF-8 key order rather than JCS UTF-16 order.
VECTORS = [('-0', '0'), ('1e-7', '1e-7'), ('1e-6', '0.000001'),
           ('1e20', '100000000000000000000'), ('1e21', '1e+21'),
           ('333333333.33333329', '333333333.3333333'),
           ('5e-324', '5e-324'), ('1.7976931348623157e308', '1.7976931348623157e+308'),
           ('{"𐀀":1,"\ue000":2,"é":-0}', '{"é":0,"\ue000":2,"𐀀":1}')]
for i, (raw, canonical) in enumerate(VECTORS):
    add('canonical_vector_'+str(i), dict(op='canonical_bytes', raw=raw,
        domain='comparison-c14n/1'), {'/canonical': canonical,
        '/sha256': hashlib.sha256(canonical.encode()).hexdigest()}, writes=False,
        checks=[dict(kind='roundtrip', raw=raw, path='/canonical')])
for raw in ('0.1', '1.0000000000000002', '2.2250738585072014e-308', '9007199254740991'):
    add('binary64_'+raw, dict(op='canonical_bytes', raw=raw, domain='comparison-c14n/1'), {},
        writes=False, checks=[dict(kind='roundtrip', raw=raw, path='/canonical')])

# Copying these PUBLIC synthetic bytes preserves the raw-byte vs typed-digest distinction.
add('case_v3_LF_and_section_6_1', dict(op='contract_vectors', case_file='case-v3.json', vector_file='section-6-1.json'),
    {'/trailing_LF': True,
     '/source_hash': 'd962902d4b04ecd1b182a165d296cddc836e88a73c8681355de5fdebea016b28',
     '/input_hash': '6fc9816d3f0f12e393dadac3295f09d575149585f2e522d78309bcd67993aa23',
     '/physics_hash': '49949033fe3f5167d094e7fa8a8a20d39bff2f297eeda2cc6cb563a4bd729453',
     '/selection_mesh_sig': '9a5f944d624c6be73620178650ae9c4bf949c5bcbf50a4b6e7b3d01ff031a319',
     '/preview_sha256': '4176eb1f5d4f2eb1e181c05f333b90fe2336da7d0a1ddeee617689f73eb4dcc1',
     '/command_hash': '007837882536ba8a352f77db277bcd1699672db5c4633d3325cf357f289424fd',
     '/changed_preview_sha256': 'b58c106e8848501fd0454b80fcab0feef04cf76495956530f8d42afda4ab5336',
     '/changed_command_hash': '71f6df5131e0e19efab32a5e60688c6cb5ad3c83949e8e769b8de58bf7d7ab49'}, writes=False)
index = json.loads((ROOT/'non-square-index.json').read_text())
add('all_24_nonsquare_mappings', dict(op='index_adapter_test_only', input=index),
    {'/mappings': index['索引对照']}, writes=False)
negative('index_helper_rejected_at_production_entry', dict(op='validate_case', raw=encoded(index)),
         'INPUT_INVALID', '')

# Reader/writer use a fully populated independent comparison/1 fixture.
GOLDEN = dict(schema='comparison/1', comparison_id='CMP01',
    left=dict(SOURCE['results']['R01']['binding'], result_hash=SOURCE['results']['R01']['result_hash']),
    right=dict(SOURCE['results']['R02']['binding'], result_hash=SOURCE['results']['R02']['result_hash']),
    relations=dict(design_parent_id='V00', comparison_baseline_result_id='R01',
                   reuse_sources=['reuse:actual-branch']), purpose='hypothesis',
    comparability=dict(status='unverified', reasons=['synthetic unsigned evidence'], method_effect=None),
    dies=[dict(die_id='D1', material_side='silicon', read_method='cv-cell/1',
        left_peak_C=60, right_peak_C=62, peak_delta_K=2,
        left_peak_xyz_um=[10,20,30], right_peak_xyz_um=[13,18,35],
        old_point=dict(key=key(), left_C=60, right_C=58, delta_K=-2, missing=[]),
        peak_shift_um=[3,-2,5], left_power_W=1, right_power_W=1,
        left_margin_K=0, right_margin_K=-2, risks=['synthetic'], missing=[])],
    evidence=dict(rule_version='rules/1', validation_refs=['validation:unsigned'],
                  tolerance_lock_sha256=None), cost_refs=['cost:R01','cost:R02'],
    additional_heat_solves=0, eligible=False)
# This fixture contains only integer-valued numbers and ASCII object keys, so
# independent sorted serialization is exactly the specified preimage here.
preimage = json.dumps(GOLDEN, sort_keys=True, ensure_ascii=False, separators=(',', ':'))
GOLDEN['assessment_hash'] = hashlib.sha256(preimage.encode()).hexdigest()
(ROOT/'comparison.canonical').write_bytes(preimage.encode())
(ROOT/'comparison.json').write_text(json.dumps(GOLDEN, ensure_ascii=False, indent=2)+'\n')
add('comparison_codec_roundtrip_and_domain_digest', dict(op='codec_roundtrip', raw=encoded(GOLDEN)),
    {'/comparison': GOLDEN, '/canonical': preimage, '/assessment_hash': GOLDEN['assessment_hash']},
    writes=False)
for name, field, value, code, pointer in [
    ('unknown_key', 'surprise', True, 'INPUT_INVALID', '/surprise'),
    ('unknown_missing_code', 'dies', [dict(GOLDEN['dies'][0], missing=[dict(
        field='left_margin_K', code='INVENTED', reason='unknown')])], 'INPUT_INVALID', '/dies/0/missing/0/code'),
    ('duplicate_die_codec', 'dies', GOLDEN['dies']*2, 'INPUT_INVALID', '/dies/1/die_id'),
    ('unknown_schema_codec', 'schema', 'comparison/999', 'UNSUPPORTED', '/schema'),
    ('unknown_method_codec', 'left', dict(GOLDEN['left'], method='unknown/1'), 'UNSUPPORTED', '/left/method'),
    ('wrong_type_codec', 'eligible', 'false', 'INPUT_INVALID', '/eligible'),
    ('wrong_assessment_hash', 'assessment_hash', '0'*64, 'INTEGRITY_FAILED', '/assessment_hash')]:
    doc = copy.deepcopy(GOLDEN)
    doc[field] = value
    negative(name, dict(op='read_comparison', raw=encoded(doc)), code, pointer)
doc = copy.deepcopy(GOLDEN)
del doc['purpose']
negative('required_key_absent_codec', dict(op='read_comparison', raw=encoded(doc)),
         'INPUT_INVALID', '/purpose')
raw = encoded(GOLDEN).replace('"schema":"comparison/1"',
                             '"schema":"comparison/1","schema":"comparison/1"')
negative('duplicate_key_codec', dict(op='read_comparison', raw=raw), 'INPUT_INVALID', '/schema')
for field, values in [('objects', [{'object_id':'O1'}, {'object_id':'O1'}]),
                      ('files', [{'name':'f'}, {'name':'f'}])]:
    negative('duplicate_'+field, dict(op='validate_source', **{field:values}),
             'INPUT_INVALID', '/'+field+'/1/'+('object_id' if field == 'objects' else 'name'))
for drift in ('axes', 'discretization', 'properties', 'support', 'solver', 'pc', 'tolerance', 'process', 'transfer', 'method'):
    add('actual_claim_cannot_override_dependency_drift_'+drift,
        dict(op='audit_reuse', left={drift:'old'}, right={drift:'new'},
             actual_records=[dict(object_id='K', action='reuse', source='reuse:K',
                                  dependency_fingerprint='old', evidence_ref='record:K')]),
        {'/audit/K/hit': False}, writes=False)
add('traced_actual_reuse_is_independent_of_parent', dict(op='audit_reuse',
    left={'K':'same'}, right={'K':'same'}, design_parent_id='V-parent',
    records={'record:K':dict(object_id='K', source_result_id='R-other',
             dependency_fingerprint='same', action='reuse')},
    actual_records=[dict(object_id='K', action='reuse', source='R-other',
                         dependency_fingerprint='same', evidence_ref='record:K')]),
    {'/audit/K/actual':'reuse', '/audit/K/hit':True, '/audit/K/source':'R-other'}, writes=False)

(ROOT/'acceptance.json').write_text(json.dumps(CASES, ensure_ascii=False, indent=2)+'\n')
(ROOT/'source.json').write_text(json.dumps(SOURCE, ensure_ascii=False, indent=2)+'\n')
print(f'{len(CASES)} deterministic cases')
