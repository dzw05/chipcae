"""RED acceptance driver. Each request crosses the compiled leaf test bridge.

Bridge protocol is test-local JSON, never an exchange format for production arrays.
All cases execute even when an earlier assertion fails. Nothing is skipped.
"""
import copy
import importlib.util
import json
import math
from pathlib import Path
import resource
import subprocess
import sys
import time
import traceback

from independent_check import check_face, read_roundtrip, read_structured, same_bits

spec = importlib.util.spec_from_file_location('synthetic', Path(__file__).parents[1] / 'fixtures/generate.py')
fixture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixture)
bridge, evidence = sys.argv[1], Path(sys.argv[2])
evidence.mkdir(parents=True, exist_ok=True)
cases = {}


def case(name, operation, payload, verify):
    assert name not in cases, 'duplicate case id'
    cases[name] = (operation, payload, verify)


def equal(key, want):
    def verify(result):
        assert key in result and result[key] == want, (key, want, result)
    return verify


def call(operation, payload):
    run = subprocess.run([bridge], input=json.dumps({'op': operation, 'input': payload}),
                         text=True, capture_output=True, timeout=10, check=False)
    assert run.returncode == 0, ('bridge transport failed', run.returncode, run.stderr)
    result = json.loads(run.stdout)
    assert result.get('error') != 'NOT_IMPLEMENTED', result
    return result


case('index.forward.all24', 'adapt_indices', {'shape': [2, 3, 4], 'values': list(range(24)),
     'from': 'prototype-ijk/1', 'to': 'contract-jik/1'}, equal('values', fixture.FORWARD))
case('index.inverse.all24', 'adapt_indices', {'shape': [2, 3, 4], 'values': list(range(24)),
     'from': 'contract-jik/1', 'to': 'prototype-ijk/1'}, equal('values', fixture.INVERSE))


def topology(result):
    faces = result['faces']
    assert len(faces) == 98
    assert sum(f['hi'] >= 0 for f in faces) == 46
    assert [sum(f['side'] == s for f in faces) for s in range(1, 7)] == [12, 12, 8, 8, 6, 6]
    keys = [(f['axis'], f['j'], f['i'], f['k']) for f in faces]
    assert keys == sorted(keys) and len(set(keys)) == 98
    for f in faces:
        assert 0 <= f['lo'] < 24
        assert f['hi'] == -1 or 0 <= f['hi'] < 24 and f['hi'] != f['lo']
        assert (f['side'] == 0) == (f['hi'] >= 0)


case('faces.complete.stable', 'enumerate_faces', fixture.grid(), topology)
for name, vector in [('exact', [2., 6., 4., 0.]), ('rounded', [0.1, 0.7, 1.3, -0.2])]:
    case('recovery.' + name, 'recover_internal', dict(zip(('g1', 'g2', 'x1', 'x2'), vector)),
         lambda r, v=vector: check_face(r, *v))


def mutation_checker(_):
    good = {'xf': 1., 'out_lo_W': 6., 'out_hi_W': -6.}
    check_face(good, 2., 6., 4., 0.)
    for broken in [dict(good, out_hi_W=-5.), dict(good, out_lo_W=5., out_hi_W=-5.)]:
        try:
            check_face(broken, 2., 6., 4., 0.)
        except AssertionError:
            continue
        raise AssertionError('independent checker accepted damaged side')


# Local checker mutation test also executes when every production operation is missing.
cases['checker.detects.one_side.and.mirrored_damage'] = (None, None, mutation_checker)


def halfcell(r):
    # A=6, d1=.5, d2=1.5, normal conductivities 2 and 6 => g1=g2=24, G=12.
    for key, want in [('g1', 24.), ('g2', 24.), ('G', 12.)]:
        assert same_bits(r[key], want), (key, r)
    assert r['production_G'] == 13. and r['difference'] == 1.
    assert r['status'] == 'UNVERIFIED' and r['reason'] and r['owner'] == 'Zhiwei'


case('conductance.independent.material_jump', 'check_halfcell',
     {'area_m2': 6., 'd1_m': .5, 'd2_m': 1.5, 'k1': [2., 3., 4.],
      'k2': [6., 7., 8.], 'axis': 0, 'production_G': 13., 'signed_tolerance': None}, halfcell)
for side, want in [('bottom', {'diag': 12., 'rhs': -120., 'xf': -10., 'out_W': 168.}),
                   ('top', {'diag': 3., 'rhs': 30., 'xf': 5.5, 'out_W': -18.}),
                   ('xmin', {'diag': 0., 'rhs': 0., 'xf': 4., 'out_W': 0.})]:
    def boundary(r, expected=want):
        for k, v in expected.items():
            assert same_bits(r[k], v), (k, v, r)
        assert r['halfcell_source'] == 'axes+block_tensor'
    case('boundary.' + side, 'recover_boundary', {'side': side, 'g_cell': 12., 'hA': 4.,
         'x_cell': 4., 'reference_K': 300., 'bottom_K': 290., 'ambient_K': 310.}, boundary)

for gate, threshold, inclusive in [('residual', 3e-10, True), ('cell', 1e-8, False),
                                    ('global', 1e-9, False), ('side', 1e-9, False)]:
    for position, value in [('below', math.nextafter(threshold, 0.)), ('equal', threshold),
                            ('above', math.nextafter(threshold, math.inf))]:
        for sign in [1, -1]:
            passed = position == 'below' or inclusive and position == 'equal'
            case(f'comparator.{gate}.{position}.{sign}', 'synthetic_compare',
                 {'gate': gate, 'value': sign*value}, equal('pass', passed))
case('balance.no_side_cancellation', 'balance', {'side_W': [2e-9, -2e-9, 0., 0., 1., -1.],
     'source_W': [0.], 'rated_input_W': 0.}, equal('side_pass', [False, False, True, True]))
case('balance.signed.rated_vs_injected', 'balance',
     {'side_W': [0., 0., 0., 0., -1., 5.], 'source_W': [2.], 'rated_input_W': 3.,
      'cell_balance_W': [2.], 'internal_jump_W': []},
     lambda r: (equal('global_W', 1.)(r), equal('external_minus_injected_W', 2.)(r)))
case('balance.argmax.smallest_id', 'argmax_balance', {'balance_W': [-2., 2., 1.]}, equal('cv_id', 0))
for name, rhs, x, expected in [('zero', [0.], [0.], True),
                              ('nonzero_underflow', [5e-324], [0.], False)]:
    case('residual.' + name, 'replay', {'rhs_W': rhs, 'x_K': x, 'diag': [0.],
         'native_exit': 0}, equal('zero_rhs', expected))
case('residual.native_exit_not_masked', 'replay', {'rhs_W': [1.], 'x_K': [1.],
     'diag': [1.], 'native_exit': 7}, equal('pass', False))
case('replay.production_row', 'replay', {'rhs_W': [11., -5.], 'source_W': [5., -5.],
     'x_K': [4., 1.], 'edges': [[0, 1, 2.]], 'boundary': [[0, 1., 6.]],
     'order': ['internal', 'boundary'], 'native_exit': 0}, equal('residual_W', [1., 1.]))

# Mutate one otherwise valid input at a time; rejection cannot be satisfied by NOT_IMPLEMENTED.
mutations = {
    'temperature': ('temperature_kind', 'Celsius'), 'units': ('equation_unit', 'K'),
    'truncated_rhs': ('rhs_W', [0.]), 'nan': ('x_K', [float('nan')]*24),
    'infinity': ('source_W', [float('inf')]*24), 'negative_volume': ('volume_m3', [-1.]*24),
    'zero_volume': ('volume_m3', [0.]*24), 'decreasing_axis': ('x_m', [0., 2., 1.]),
    'tensor_reserved': ('tensor_kind', [2]), 'tensor_unknown': ('tensor_kind', [3]),
    'bad_tensor_ref': ('block_tensor', [1]), 'bad_region': ('block_region', [-1]),
    'overlap': ('block_bounds', [[0, 2, 0, 3, 0, 4], [0, 1, 0, 1, 0, 1]]),
    'hole': ('block_bounds', [[0, 1, 0, 3, 0, 4]]), 'unordered_blocks': ('block_id', [1, 0]),
    'missing_mg_arrays': ('mg', {'arrays': ['/struct/mg_arrays/missing']}),
    'fake_csr': ('row_off', [0, 1]), 'wrong_method': ('method', 'CC_STRUCT_TPFA/1'),
    'wrong_boundary_side': ('boundary_side', [7]), 'duplicate_boundary': ('boundary_cv', [0, 0]),
    'wrong_rhs': ('rhs_W', [1.]*24), 'wrong_dof': ('cv_dof', [0]*24),
}
for name, (key, value) in mutations.items():
    data = fixture.grid()
    data[key] = value
    case('reject.' + name, 'validate', data, equal('accepted', False))
for key in ['reference_K', 'method', 'order', 'mg', 'binding', 'tensor_kind']:
    data = fixture.grid()
    del data[key]
    case('reject.missing.' + key, 'validate', data, equal('accepted', False))
case('validate.valid_nonuniform_diag3', 'validate', fixture.grid(), equal('accepted', True))
case('reject.size_overflow', 'checked_shape', {'shape': [2**62, 8, 4]}, equal('accepted', False))

valid_lock = {'method': 'cc_struct_tpfa/1', 'checks': ['a'],
              'signatures': [{'signer': 'solver', 'signature': 'synthetic-a'},
                             {'signer': 'verifier', 'signature': 'synthetic-b'}]}
lock_mutations = [('missing', None), ('empty', []), ('duplicate', ['a', 'a']),
                  ('unsigned', []), ('mixed_method', 'fvm_hmm_face/1'),
                  ('missing_item', [])]
for name, value in lock_mutations:
    lock = copy.deepcopy(valid_lock)
    if name == 'missing':
        lock.pop('checks')
    else:
        field = 'method' if name == 'mixed_method' else 'signatures' if name == 'unsigned' else 'checks'
        lock[field] = value
    reason = 'missing or mismatched method' if name == 'mixed_method' else 'missing dual signatures' if name == 'unsigned' else 'invalid or duplicate check' if name == 'duplicate' else 'missing checks'
    case('lock.reject.' + name, 'publish', {'lock': lock, 'method': 'cc_struct_tpfa/1'},
         lambda r, reason=reason: (equal('executable', False)(r), equal('eligible', False)(r),
                                  equal('reason', reason)(r)))
case('lock.unverified.keeps_provenance', 'check_evidence',
     {'status': 'UNVERIFIED', 'source': 'checker-lock section 5.1', 'owner': 'Zhiwei',
      'reason': 'no signed tolerance'},
     lambda r: (equal('status', 'UNVERIFIED')(r), equal('eligible', False)(r),
                equal('owner', 'Zhiwei')(r), equal('source', 'checker-lock section 5.1')(r)))
case('lock.conflict.keeps_both', 'check_evidence', {'code': 'a <= b', 'contract': 'a < b'},
     lambda r: (equal('status', 'CONFLICT')(r), equal('code', 'a <= b')(r),
                equal('contract', 'a < b')(r), equal('eligible', False)(r)))

values = [0., -0., 5e-324, -5e-324, math.nextafter(1., 2.), sys.float_info.max]
case('hdf5.binary64.chunked_roundtrip', 'write_audit',
     {'path': str(evidence / 'roundtrip.h5'), 'x_K': values, 'chunk_size': 7},
     lambda r: read_roundtrip(r['path'], values))
for name, payload in [('write_failure', {'path': str(evidence), 'x_K': values}),
                      ('logical_name_conflict', {'logical_names': ['/eq/x_K', '/eq/x_K']}),
                      ('truncated', {'bytes_hex': '894844460d0a1a0a'})]:
    case('hdf5.reject.' + name, 'persist_or_read', payload,
         lambda r: (equal('accepted', False)(r), equal('failure_cost_retained', True)(r)))
case('exact.lossless_and_correct_rounding', 'exact_roundtrip',
     {'hex': '0x1.0000000000000002p+0', 'width': 96},
     lambda r: (equal('hex', '0x1.0000000000000002p+0')(r),
                equal('width', 96)(r), equal('f8_hex', '0x1.0000000000000p+0')(r)))
for name, payload, want in [('zero_power', {'power_W': 0., 'volume_m3': 2.}, 2.),
                            ('empty_spot', {'power_W': 0., 'volume_m3': 0., 'die_volume_m3': 2.}, 2.)]:
    case('source.' + name, 'source_overlap', payload, equal('retained_geometry_m3', want))
case('source.eccentric.distinct_moments', 'source_overlap',
     {'power_W': 2., 'overlap_centroid_m': [.25, .5, .5], 'cv_centroid_m': [.5, .5, .5]},
     lambda r: (equal('geometry_moment_Wm', [.5, 1., 1.])(r),
                equal('load_moment_Wm', [1., 1., 1.])(r)))
case('signature.source_change_preserves_operator', 'compare_signatures',
     {'before': fixture.grid(), 'after_source_W': [1.]*24},
     lambda r: (equal('operator_same', True)(r), equal('rhs_same', False)(r),
                equal('solution_reusable', False)(r)))
for component in ['axes', 'tensor', 'G', 'PC', 'tolerance', 'transfer', 'threads']:
    case('signature.invalidates.' + component, 'signature_mutation',
         {'baseline': fixture.grid(), 'change': component}, equal('operator_same', False))

def structured_streaming(_):
    output = evidence / ('structured-' + str(time.monotonic_ns()) + '.h5')
    run = subprocess.run([str(Path(bridge).with_name('screen_audit_bench')), '2', '3', '4', str(output)],
                         text=True, capture_output=True, timeout=30, check=False)
    assert run.returncode == 0, (run.returncode, run.stdout, run.stderr)
    report = json.loads(run.stdout)
    assert report['cells'] == 24 and report['faces'] == 98 and not report['eligible']
    read_structured(output)
    import h5py
    with h5py.File(output, 'r') as data:
        paths = json.loads(data['/diagnostic/exact_paths'][()].decode())
        assert paths and all(path in data for path in paths)
        assert data['/diagnostic/boundary_jump_semantics'][()].decode() == 'not applicable; always zero'
        boundary = data['/face/hi'][:] < 0
        assert boundary.any()
        assert (abs(data['/diagnostic/jump_W'][:][boundary]) <= 1e-10).all()



cases['structured.streaming.independent_read'] = (None, None, structured_streaming)

inventory = (Path(__file__).with_name('expected_cases.txt')).read_text().splitlines()
expected = frozenset(inventory)
assert expected and len(expected) == len(inventory), 'empty or duplicate inventory'
assert frozenset(cases) == expected, ('missing/extra registration', expected ^ frozenset(cases))
formal = "--formal" in sys.argv
expected = frozenset(n for n in expected if n.startswith("lock.reject.") == formal)
cases = {n: v for n, v in cases.items() if n in expected}
start = time.monotonic()
publication_control = None
if formal:
    publication_control = call('publish', {'lock': valid_lock, 'method': 'cc_struct_tpfa/1'})
    assert publication_control['status'] == 'UNVERIFIED', publication_control
    print('UNVERIFIED external signature and inventory verification unavailable', flush=True)
results = []
for name, (operation, payload, verify) in cases.items():
    tick = time.monotonic()
    try:
        verify(call(operation, payload) if operation else None)
        status, detail = 'PASS', ''
        if name.startswith('lock.reject.'):
            result = call(operation, payload)
            if result.get('status') == 'UNVERIFIED':
                status, detail = 'UNVERIFIED', result.get('reason', '')
            else:
                assert result.get('status') == 'REJECTED', result
    except Exception:
        status, detail = 'FAIL', traceback.format_exc()
    results.append({'name': name, 'status': status, 'wall_s': time.monotonic()-tick, 'detail': detail})
    print(status, name, detail, flush=True)
assert {r['name'] for r in results} == expected and len(results) == len(expected)
report = {'synthetic_only': True, 'eligible': False, 'results': results,
          'publication_control': publication_control,
          'wall_s': time.monotonic()-start, 'input_cells': 24,
          'peak_rss_bytes': resource.getrusage(resource.RUSAGE_SELF).ru_maxrss*1024,
          'exchange_bytes': sum(p.stat().st_size for p in evidence.glob('*.h5')),
          'skips': sum(r['status'] == 'UNSUPPORTED' for r in results), 'timeouts': sum('TimeoutExpired' in r['detail'] for r in results)}
(evidence / 'acceptance.json').write_text(json.dumps(report, indent=2))
failed = sum(r['status'] == 'FAIL' for r in results)
passed = sum(r['status'] == 'PASS' for r in results)
unsupported = sum(r['status'] == 'UNSUPPORTED' for r in results)
print(f'Synthetic functional checks: PASS={passed}, FAIL={failed}, UNSUPPORTED={unsupported}; formal acceptance incomplete')
sys.exit(1 if formal or failed or unsupported or any(r['status'] == 'UNVERIFIED' for r in results) else 0)
