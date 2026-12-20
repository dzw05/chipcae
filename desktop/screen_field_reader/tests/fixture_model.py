"""Independent synthetic preimage authoring; no production reader imports.

Canonical encoder covers only the finite ASCII-key/number subset used by these vectors.
It is fixture support, not an implementation of a general RFC8785 service.
"""
from decimal import Decimal
import hashlib
import json
import math


def canonical(value):
    if isinstance(value, dict):
        return '{'+','.join(json.dumps(k)+':'+canonical(value[k]) for k in sorted(value))+'}'
    if isinstance(value, list):
        return '['+','.join(canonical(v) for v in value)+']'
    if isinstance(value, float):
        if not math.isfinite(value):
            raise ValueError('nonfinite preimage')
        if value == 0:
            return '0'
        s = repr(value)
        if 1e-6 <= abs(value) < 1e21:
            return format(Decimal(s), 'f').rstrip('0').rstrip('.') if '.' in format(Decimal(s), 'f') else format(Decimal(s), 'f')
        mantissa, exponent = s.lower().split('e')
        return mantissa.rstrip('0').rstrip('.')+'e'+('+' if int(exponent) >= 0 else '-')+str(abs(int(exponent)))
    return json.dumps(value, ensure_ascii=False, separators=(',', ':'))


def signature(kind, payload):
    return hashlib.sha256(canonical([kind, 'screen-c14n/1', payload]).encode()).hexdigest()


def preimages(spec):
    axes = spec['axes_m']
    if isinstance(axes, dict):
        axes = [[axes['origin'][d]+i*axes['step_m'][d]
                 for i in range(spec['dimensions'][d]+1)] for d in range(3)]
    selection = dict(method='cc_struct_tpfa/1', axes_m=dict(zip('xyz', axes)),
                     partitions=[], refinements=[], method_version='1',
                     selection_constraints=dict(resolution_mode='global_structured'),
                     settings=dict(solver='cg', pc='none', tolerances={}, iteration_limit=100,
                                   transfer=[], process=dict(ranks=1, threads=1)))
    native = dict(method='cc_struct_tpfa/1', method_version='1', settings={},
                  regions=[dict(native_region_id=d['native_region_id'], layer_id='layer-1',
                                material_id=d['material_side'], material_side=d['material_side'],
                                die_id=d['die_id']) for d in spec['dies']], arrays=[])
    # Bind the real axes' little-endian logical bytes even on the synthetic table path.
    import struct
    for axis, values in zip('xyz', axes):
        raw = b''.join(struct.pack('<d', v) for v in values)
        native['arrays'].append(dict(path='/struct/'+axis+'_m', dtype='f8', shape=[len(values)],
                                     sha256=hashlib.sha256(raw).hexdigest()))
    definition = dict(read_method='cv-cell/1', temperature_kind='absolute_K',
                      selection_mesh_sig=signature('selection', selection),
                      native_mesh_sig=signature('native', native))
    preview = dict(selection=selection, planned_cells=math.prod(spec['dimensions']))
    return axes, selection, native, definition, preview
