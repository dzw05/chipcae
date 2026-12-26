"""Synthetic acceptance. Expectations never call the component under test.

The executable is only a small-array test transport for the internal v1 seam.
Every vector executes, even after failures. No unittest asserts (python -O safe).
"""
import copy
from fractions import Fraction
import json
import math
import struct
import subprocess
import sys
import time

CASES = []


def case(key, operation, payload, expected):
    if any(c[0] == key for c in CASES):
        raise RuntimeError('duplicate case ID: ' + key)
    CASES.append((key, dict(op=operation, **payload), expected))


def bounds(key, phases, tensor, status, lower=None, upper=None):
    want = {'status': status}
    if lower is not None:
        want.update(lower=lower, upper=upper, tensor=tensor)
    case(key, 'wiener', dict(phases=phases, tensor=tensor), want)


# A1/A6: exact rational references, and each axis independently crossing a bound.
phases = [{'f': .5, 'k': 1}, {'f': .5, 'k': 4}]
bounds('A6.rational', phases, [2, 2, 2], 'PASS', float(Fraction(8, 5)), 2.5)
for axis in range(3):
    for edge, inside, outside in [(1.5, math.inf, 0), (2., 0, math.inf)]:
        for suffix, value, status in [('equal', edge, 'PASS'),
                                      ('inside', math.nextafter(edge, inside), 'PASS'),
                                      ('outside', math.nextafter(edge, outside), 'FAIL')]:
            tensor = [1.75] * 3
            tensor[axis] = value
            bounds(f'A6.boundary.{axis}.{edge}.{suffix}',
                   [{'f': .5, 'k': 1}, {'f': .5, 'k': 3}], tensor, status, 1.5, 2.)
for ratio in [1, 100, 1000, 10000]:
    for fraction in [Fraction(0), Fraction(1, 2), Fraction(1, 2**30),
                     Fraction(2**30-1, 2**30), Fraction(1)]:
        lo = 1 / ((1-fraction) + fraction / ratio)
        hi = (1-fraction) + fraction * ratio
        for split in [1, 2, 8]:
            p = ([{'f': float((1-fraction)/split), 'k': 1}] * split +
                 [{'f': float(fraction/split), 'k': ratio}] * split)
            bounds(f'A6.scan.{ratio}.{fraction}.{split}', p,
                   [float((lo+hi)/2)]*3, 'PASS', float(lo), float(hi))
for name, p in [('negative', [{'f': -.5, 'k': 1}, {'f': 1.5, 'k': 4}]),
                ('sum', [{'f': .5, 'k': 1}]), ('empty', []),
                ('zero_k', [{'f': 1, 'k': 0}]),
                ('negative_k', [{'f': 1, 'k': -1}]),
                ('overflow', [{'f': 1, 'k': 5e-324}])]:
    bounds('A1.' + name, p, [2]*3, 'INPUT_INVALID')
for value in [-1, 0, 'NaN', 'Infinity', '-Infinity']:
    # Non-finite transport tokens are decoded as binary64 by the future v1 adapter.
    bounds('A1.tensor.' + str(value), phases, [value, 2, 2], 'INPUT_INVALID')
for field in ['f', 'k']:
    for value in ['NaN', 'Infinity', '-Infinity']:
        p = copy.deepcopy(phases)
        p[0][field] = value
        bounds(f'A1.{field}.{value}', p, [2]*3, 'INPUT_INVALID')

# Full, ordered provenance; all fixtures are synthetic.
def evidence():
    def item(source):
        return dict(version='synthetic/1', source=source, sha256='a'*64,
                    depends_on=['f'*64, 'b'*64])
    return dict(layout=item('layout'), equivalent=item('supplier'),
                projection=item('projection'), recovery=item('recovery'),
                applicability='synthetic-domain', risks=[])


def valid():
    return dict(tensor=dict(kind='diag3', values_W_mK=[12, 12, 12]),
                material_evidence=evidence(),
                copper_fraction=0, block_ids=[2, 10], layers=['top', 'bottom'])


case('A4.M1.diag3', 'validate', valid(), {'status': 'PASS', 'material_evidence': evidence()})
s = valid()
s['tensor'] = dict(kind='scalar', values_W_mK=[12])
case('A4.M1.scalar', 'validate', s, {'status': 'PASS', 'material_evidence': evidence()})
for kind, arrays in [('scalar', [[], [1, 2], [0], [-1], ['NaN'], ['Infinity']]),
                     ('diag3', [[], [1], [1, 2], [1, 2, 3, 4], [0, 1, 1],
                                [-1, 1, 1], ['NaN', 1, 1], [1, 'Infinity', 1]])]:
    for i, values in enumerate(arrays):
        s = valid()
        s['tensor'] = dict(kind=kind, values_W_mK=values)
        case(f'A4.shape.{kind}.{i}', 'validate', s, {'status': 'INPUT_INVALID'})
for kind, status in [('inplane2_kz', 'UNSUPPORTED'), ('DIAG3', 'INPUT_INVALID'),
                     ('unknown', 'INPUT_INVALID')]:
    s = valid()
    s['tensor']['kind'] = kind
    case('A2.enum.' + kind, 'validate', s, {'status': status})
for angle in [-45, 45]:
    case(f'A2.angle.{angle}', 'direction', dict(angle=angle, tensor=[12]*3),
         dict(status='UNVERIFIED', reason='方向性未表达、需局部精算或升级', directional_verified=False))
for name, update in [('exclusive', {'k_W_mK': 12}), ('null', {'material_evidence': None}),
 ('no_layers', {'layers': []}),
                     ('volume', {'volume': -1})]:
    s = valid()
    s.update(update)
    case('A4.invalid.' + name, 'validate', s, {'status': 'INPUT_INVALID'})
for field in ['material_evidence', 'layers', 'tensor']:
    s = valid()
    del s[field]
    case('A4.missing.' + field, 'validate', s, {'status': 'INPUT_INVALID'})
for field in ['applicability', 'risks']:
    for mode in ['missing', 'null', 'empty_scope']:
        if mode == 'empty_scope' and field != 'applicability':
            continue
        s = valid()
        if mode == 'missing':
            del s['material_evidence'][field]
        else:
            s['material_evidence'][field] = None if mode == 'null' else ''
        case(f'A3.evidence.{field}.{mode}', 'validate', s, {'status': 'INPUT_INVALID'})
for layer in ['layout', 'equivalent', 'projection', 'recovery']:
    for field in ['version', 'source', 'sha256', 'depends_on']:
        s = valid()
        del s['material_evidence'][layer][field]
        case(f'A4.evidence.{layer}.{field}', 'validate', s, {'status': 'INPUT_INVALID'})
for kind in ['scalar', 'diag3']:
    for field in ['equivalent', 'projection', 'recovery']:
        for null in [False, True]:
            s = valid()
            s['tensor'] = dict(kind=kind, values_W_mK=[12] if kind == 'scalar' else [12]*3)
            if null:
                s['material_evidence'][field] = None
            else:
                del s['material_evidence'][field]
            case(f'A4.M1.{kind}.{field}.{null}', 'validate', s, {'status': 'INPUT_INVALID'})
s = valid()
s['material_evidence']['layout'] = None
s['material_evidence']['risks'] = ['NO_LAYOUT']
case('A4.no_layout', 'validate', s,
     dict(status='PASS', material_evidence=s['material_evidence'], risks=['NO_LAYOUT']))
for supplied in [False, True]:
    s = dict(k_W_mK=12)
    if supplied:
        s['material_evidence'] = evidence()
    case(f'A4.legacy.{supplied}', 'validate', s,
         dict(status='PASS', material_evidence=evidence() if supplied else None))
for ids in [[10, 2], [2, 2], [0], [-1], [1.5], [9007199254740992]]:
    s = valid()
    s['block_ids'] = ids
    case('ORDER.blocks.' + str(ids), 'validate', s, {'status': 'INPUT_INVALID'})
for name, mats, ids, status in [
        ('case', [{'id': 'Cu', 'conductivity': 4}, {'id': 'cu', 'conductivity': 1}], ['cu', 'Cu'], 'PASS'),
        ('duplicate', [{'id': 'Cu', 'conductivity': 4}]*2, ['Cu'], 'INPUT_INVALID'),
        ('missing', [], ['Cu'], 'INPUT_INVALID'),
        ('missing_k', [{'id': 'Cu'}], ['Cu'], 'INPUT_INVALID')]:
    want = dict(status=status)
    if status == 'PASS':
        want['resolved'] = [{'id': 'Cu', 'conductivity': 4}, {'id': 'cu', 'conductivity': 1}]
    case('RESOLVE.' + name, 'resolve', dict(materials=mats, ids=ids), want)
case('PARSE.duplicate_key', 'parse', {'raw': '{"k_W_mK":1,"k_W_mK":4}'}, {'status': 'INPUT_INVALID'})

# A5: evaluate both versions; compare independent observable bindings, not fixed hashes.
case('A5.M3', 'provenance_pair', dict(before=valid(), after_source='other-supplier',
     model={'ambient_K': 300.0, 'bottom_K': 300.0, 'h': 20.0, 'id': 'synthetic', 'layers': [{'material': 'FR4', 'name': 'L1', 'thickness_m': 3.9999999999999996e-05}, {'material': 'FR4', 'name': 'L2', 'thickness_m': 3.9999999999999996e-05}], 'outline_um': [[0, 0], [320, 0], [320, 240], [0, 240]], 'sources': [{'hi': [7.999999999999999e-05, 7.999999999999999e-05, 3.9999999999999996e-05], 'lo': [0.0, 0.0, 0.0], 'watts': 0.0}], 'x_m': [0.0, 7.999999999999999e-05, 0.00015999999999999999, 0.00023999999999999998, 0.00031999999999999997], 'y_m': [0.0, 7.999999999999999e-05, 0.00015999999999999999, 0.00023999999999999998], 'z_m': [0.0, 3.9999999999999996e-05, 7.999999999999999e-05]}),
     dict(status='PASS', changed=['input_hash', 'preview_sha256', 'command_hash', 'model_hash'],
          unchanged=['physics_hash'], projection_rechecked=True, recovery_rechecked=True,
          old_dependency_reusable=False))
case('A5.supplier_no_layout', 'mapping', dict(supplier=True, layout=None, applicability='domain'),
     dict(status='UNVERIFIED', mapping='UNVERIFIED', line_modification_verified=False))
for duplicate in ['copper', 'dielectric', 'vertical']:
    case('A3.duplicate.' + duplicate, 'mapping', dict(contributions=[duplicate, duplicate]),
         dict(status='FAIL', duplicate_conductivity=True))

# Mapping reference uses integer prism intersections, independently of the component.
def volume(a, b):
    return math.prod(max(0, min(a[i+3], b[i+3])-max(a[i], b[i])) for i in range(3))


cells = [[0, 0, 0, 4, 4, 1], [4, 0, 0, 8, 4, 1]]
for name, prisms in [('horizontal', [[0, 0, 0, 8, 1, 1]]),
                     ('vertical', [[0, 0, 0, 1, 4, 1]]),
                     ('slit', [[0, 0, 0, 3, 1, 1], [4, 0, 0, 8, 1, 1]]),
                     ('islands', [[0, 0, 0, 1, 1, 1], [6, 0, 0, 8, 1, 1]])]:
    ref = [sum(volume(p, c) for p in prisms) for c in cells]
    case('MAP.integral.' + name, 'mapping', dict(prisms=prisms, cells=cells, projected=ref),
         dict(mapping='PASS', copper_volumes=ref, equivalent='UNVERIFIED'))
    if name in ['slit', 'islands']:
        case('MAP.bridge.' + name, 'mapping', dict(prisms=prisms, cells=cells, claimed_bridge=True),
             dict(status='FAIL', bridge=False))
# Empty copper must not bypass validation of the cell geometry.
case('MAP.empty_valid', 'mapping',
     dict(prisms=[], cells=[[0, 0, 0, 1, 1, 1]], projected=[0]), dict(mapping='PASS'))
for cell in [[1, 0, 0, 0, 1, 1], [0, 0, 0, 'Infinity', 1, 1]]:
    case('MAP.empty_invalid.' + str(cell), 'mapping',
         dict(prisms=[], cells=[cell], projected=[0]), dict(status='INPUT_INVALID'))
for axis in range(3):
    prism = [0, 0, 0, 1, 1, 1]
    prism[axis+3] = 0
    case('MAP.degenerate.' + str(axis), 'mapping',
         dict(prisms=[prism], cells=cells, claimed_bridge=True,
              endpoints=[prism, prism]), dict(status='INPUT_INVALID'))

# RFC 8785 Appendix B binary64 values and independent decimal spellings.
for bits, spelling in [
        ('43abc16d674ec801', '1000000000000000100'),
        ('0000000000000001', '5e-324'),
        ('8000000000000000', '0'),
        ('7fefffffffffffff', '1.7976931348623157e+308'),
        ('444b1ae4d6e2ef50', '1e+21'),
        ('3eb0c6f7a0b5ed8d', '0.000001')]:
    value = struct.unpack('>d', bytes.fromhex(bits))[0]
    case('CANONICAL.' + bits, 'canonical', dict(value=value),
         dict(status='PASS', canonical=spelling))

case('MAP.overlap', 'mapping',
     dict(prisms=[[0, 0, 0, 1, 1, 1]]*2, cells=[[0, 0, 0, 1, 1, 1]], projected=[2]),
     dict(status='INPUT_INVALID'))
for name, ps, endpoints, expected in [
        ('isolated', [[2, 0, 0, 3, 1, 1]], [[0, 0, 0, 1, 1, 1], [4, 0, 0, 5, 1, 1]], False),
        ('connected', [[1, 0, 0, 2, 1, 1], [2, 0, 0, 4, 1, 1]],
         [[0, 0, 0, 1, 1, 1], [4, 0, 0, 5, 1, 1]], True),
        ('gap', [[1, 0, 0, 2, 1, 1], [3, 0, 0, 4, 1, 1]],
         [[0, 0, 0, 1, 1, 1], [4, 0, 0, 5, 1, 1]], False)]:
    case('MAP.endpoint.' + name, 'mapping',
         dict(prisms=ps, cells=cells, endpoints=endpoints, claimed_bridge=True),
         dict(status='UNVERIFIED' if expected else 'FAIL', bridge=expected))
for name in ['reversed_via', 'false_through', 'missing_contact', 'duplicate_via']:
    case('MAP.' + name, 'mapping', dict(via_layers=['top', 'middle'], fault=name),
         dict(status='FAIL'))
for name, delta, status in [('below', math.nextafter(1e-12, 0), 'PASS'),
                            ('equal', 1e-12, 'PASS'),
                            ('above', math.nextafter(1e-12, math.inf), 'FAIL')]:
    # reference=1 and supplied difference avoid rounding away adjacent threshold vectors.
    case('MAP.threshold.' + name, 'volume_difference', dict(reference=1., difference=delta),
         dict(status=status, difference=delta))
case('MAP.zero_clean', 'volume_difference', dict(reference=0., difference=0.), dict(status='PASS'))
case('MAP.zero_polluted', 'volume_difference', dict(reference=0., difference=5e-324), dict(status='FAIL'))
case('MAP.cell_cancellation', 'mapping', dict(reference=[4, 4], projected=[3, 5]), dict(mapping='FAIL'))
for missing in ['reference', 'stable_reference', 'engineering_tolerance', 'zero_rule']:
    case('EVIDENCE.' + missing, 'equivalence', dict(missing=missing),
         dict(status='UNVERIFIED', eligible=False, missing=[missing], owner='Zhiwei'))
case('LOCK.missing', 'dispatch', dict(checker_lock=None), dict(status='UNSUPPORTED', dispatched=False, eligible=False))
for name in ['zero_power', 'empty_spots', 'empty_refinement']:
    case('GEOMETRY.' + name, 'preserve_geometry', dict(condition=name, cells=cells), dict(cells=cells))
for value in [0., -0., math.nextafter(1., 2.), 5e-324, 1.7976931348623157e308]:
    case('SERIALIZE.' + struct.pack('>d', value).hex(), 'roundtrip', dict(value=value),
         dict(bits=struct.pack('>d', value).hex()))


def subset(actual, expected, path='result'):
    for key, value in expected.items():
        if key not in actual:
            raise AssertionError(f'{path}.{key}: missing; expected {value!r}; got {actual!r}')
        if isinstance(value, dict):
            subset(actual[key], value, path + '.' + key)
        elif actual[key] != value:
            raise AssertionError(f'{path}.{key}: expected {value!r}; got {actual[key]!r}')


def main():
    started = time.monotonic()
    failed = 0
    for key, payload, expected in CASES:
        try:
            run = subprocess.run([sys.argv[1]], input=json.dumps(payload, allow_nan=False)+'\n',
                                 text=True, capture_output=True, timeout=5, check=True)
            result = json.loads(run.stdout)
            if key == 'A5.M3':
                for field in expected['changed']:
                    if result.get('before', {}).get(field) == result.get('after', {}).get(field):
                        raise AssertionError(field + ': source-only change did not invalidate binding')
                for field in expected['unchanged']:
                    if field not in result.get('before', {}) or result['before'][field] != result.get('after', {}).get(field):
                        raise AssertionError(field + ': physical identity changed or absent')
            subset(result, expected)
            print('PASS', key)
        except (AssertionError, ValueError, subprocess.SubprocessError) as exc:
            failed += 1
            print('FAIL', key, str(exc))
    print(f'executed={len(CASES)} failed={failed} skipped=0 wall_s={time.monotonic()-started:.6f}')
    # Empty or accidentally omitted entire acceptance groups are hard failures.
    for group in ['A1.', 'A2.', 'A3.', 'A4.', 'A5.', 'A6.', 'MAP.', 'LOCK.', 'EVIDENCE.']:
        if not any(key.startswith(group) for key, _, _ in CASES):
            raise RuntimeError('missing coverage: ' + group)
    return 1 if failed or not CASES else 0


if __name__ == '__main__':
    sys.exit(main())
