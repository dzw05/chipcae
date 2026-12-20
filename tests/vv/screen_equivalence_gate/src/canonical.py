"""Independent binary transport and canonical JSON encoding."""
import copy
import hashlib
import json
import math
import struct
from contracts import strict_json


def encode(value):
    if value is None:
        return 'null'
    if isinstance(value, bool):
        return 'true' if value else 'false'
    if isinstance(value, (int,float)):
        x = float(value)
        if not math.isfinite(x):
            raise ValueError('nonfinite')
        if x == 0:
            return '0'
        s = repr(x).lower()
        from decimal import Decimal
        if 1e-6 <= abs(x) < 1e21:
            return format(Decimal(s), 'f').rstrip('0').rstrip('.') if '.' in format(Decimal(s), 'f') else format(Decimal(s),'f')
        mantissa, exponent = s.split('e')
        return mantissa.removesuffix('.0') + 'e' + ('+' if int(exponent)>=0 else '-') + str(abs(int(exponent)))
    if isinstance(value, str):
        value.encode('utf-8')
        return json.dumps(value, ensure_ascii=False)
    if isinstance(value, list):
        return '[' + ','.join(map(encode,value)) + ']'
    if isinstance(value, dict):
        return '{' + ','.join(encode(k)+':'+encode(value[k]) for k in sorted(value,key=lambda s:s.encode('utf-16be'))) + '}'
    raise ValueError('unsupported type')


def normalized(case):
    case = copy.deepcopy(case)
    for name,key in [('materials','material_id'),('dies','die_id')]:
        if name in case:
            case[name].sort(key=lambda item:item[key].encode())
    return encode(case)


def canonicalize(request):
    if 'raw_json' in request:
        raw = request['raw_json']
        canonical = encode(strict_json(raw))
        return dict(canonical=canonical, raw_sha256=hashlib.sha256(raw.encode()).hexdigest(), sha256=hashlib.sha256(canonical.encode()).hexdigest(), version='screen-c14n/1')
    a = copy.deepcopy(request['case'])
    b = copy.deepcopy(a)
    mutation = request['mutation']
    if mutation == 'unordered_materials':
        b['materials'].reverse()
    elif mutation == 'layer_order':
        a['layers'].append(dict(a['layers'][0],layer_id='extra'))
        b = copy.deepcopy(a)
        b['layers'].reverse()
    elif mutation == 'connection_order':
        a['connections'] = ['top','bottom']
        b['connections'] = ['bottom','top']
    elif mutation == 'physical_content':
        b['footprint_um'][0] *= 2
    elif mutation == 'raw_whitespace':
        return dict(equal=hashlib.sha256(encode(a).encode()).digest()==hashlib.sha256((' '+encode(a)).encode()).digest(), version='screen-c14n/1')
    else:
        raise ValueError('unknown mutation')
    return dict(equal=normalized(a)==normalized(b), version='screen-c14n/1')


def permute(request):
    nx,ny,nz = request['shape']
    values = request['values']
    if min(nx,ny,nz)<=0 or len(values)!=nx*ny*nz:
        raise ValueError('shape mismatch')
    result = [None]*len(values)
    for i in range(nx):
        for j in range(ny):
            for k in range(nz):
                a,b = (i*ny+j)*nz+k,(j*nx+i)*nz+k
                if request['direction']=='v3_to_prototype':
                    a,b = b,a
                elif request['direction']!='prototype_to_v3':
                    raise ValueError('direction')
                result[b]=values[a]
    return dict(values=result)


def roundtrip(request):
    data = bytearray()
    for bits in request['bits']:
        raw = bytes.fromhex(bits)
        value, = struct.unpack('>d',raw)
        if not math.isfinite(value):
            return dict(status='REJECTED')
        data.extend(struct.pack('>d',value))
    return dict(bits=[data[i:i+8].hex() for i in range(0,len(data),8)])
