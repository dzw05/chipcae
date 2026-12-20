"""Strict leaf input validation. No product imports."""
import json
import math
import hashlib


def strict_json(raw):
    def pairs(items):
        result = {}
        for key, value in items:
            if key in result:
                raise ValueError('duplicate JSON key')
            result[key] = value
        return result
    def invalid(value):
        raise ValueError('nonfinite JSON')
    return json.loads(raw, object_pairs_hook=pairs, parse_constant=invalid)


def finite_tree(value):
    if isinstance(value, float) and not math.isfinite(value):
        raise ValueError('nonfinite value')
    if isinstance(value, dict):
        for item in value.values():
            finite_tree(item)
    if isinstance(value, list):
        for item in value:
            finite_tree(item)


def validate_case(request):
    try:
        if 'domain' in request:
            if request['domain'] not in ('identity', 'request', 'logical_file'):
                raise ValueError('unknown duplicate domain')
            return dict(status='IDEMPOTENT' if request['first'] == request['second'] else 'CONFLICT')
        case = strict_json(request['raw_json']) if 'raw_json' in request else request.get('case', request)
        finite_tree(case)
        if case['schema'] != 'chipcae.screen-case/1':
            raise ValueError('schema')
        keys = {}
        for collection, identity in [('materials','material_id'), ('layers','layer_id'), ('dies','die_id')]:
            items = case[collection]
            ids = [item[identity] for item in items]
            if not ids or any(not isinstance(i,str) or not i for i in ids) or len(set(ids)) != len(ids):
                raise ValueError('empty or duplicate identity')
            keys[collection] = set(ids)
        for material in case['materials']:
            if not isinstance(material['k_W_mK'], (int,float)) or material['k_W_mK'] <= 0:
                raise ValueError('conductivity')
        for layer in case['layers']:
            if layer['material_id'] not in keys['materials'] or layer['thickness_um'] <= 0:
                raise ValueError('layer')
        for die in case['dies']:
            if die['material_id'] not in keys['materials'] or die['layer_id'] not in keys['layers']:
                raise ValueError('die reference')
            if not isinstance(die['power_W'],(int,float)) or die['power_W'] < 0:
                raise ValueError('power')
        boundary = case['boundary']
        if boundary['sides'] != 'adiabatic' or boundary['contact'] != 'none':
            raise ValueError('boundary enum')
        ids = request.get('block_ids', [])
        if any(type(i) is not int for i in ids) or any(a >= b for a,b in zip(ids,ids[1:])):
            raise ValueError('block order')
        count = 1
        for size in request.get('shape', []):
            if type(size) is not int or size <= 0 or count > (2**63-1)//size:
                raise ValueError('count overflow')
            count *= size
        return dict(status='VALID', die_count=len(case['dies']), layer_count=len(case['layers']))
    except (ValueError, KeyError, TypeError, OverflowError) as error:
        return dict(status='REJECTED', reason=str(error))


def load_locks(request):
    """A label alone is never a signed method lock."""
    result = dict(dispatch=False, eligible=False, status='UNVERIFIED')
    try:
        raw = request['raw_json']
        lock = strict_json(raw)
        digest = hashlib.sha256(raw.encode()).hexdigest()
        if digest != request['sha256'] or lock['schema'] != 'screen-checks/1':
            raise ValueError('lock digest or schema')
        checks = lock['checks']
        keys = [(c['check_id'],c['scope'],c['component']) for c in checks]
        if not checks or keys != sorted(set(keys), key=lambda k: tuple(v.encode() for v in k)):
            raise ValueError('empty, duplicate or unsorted checks')
        if any(c['method'] != request['method'] for c in checks):
            raise ValueError('mixed method')
        if lock['capability_version'] != request['capability_version']:
            raise ValueError('capability')
        # Signature validation is supplied by a controlled trust adapter, never a JSON boolean.
        result['reason'] = 'independent signature verification adapter unavailable'
    except (ValueError, KeyError, TypeError) as error:
        result['reason'] = str(error)
    return result
