#!/usr/bin/env python3
"""Frozen Reader §1–5 prototype. Emits ONLY §1 rows 1–12, never runnable native.

--out is a token FILE; its sibling mapping-report.json records detached conditions.
Exit 0 = partial conversion succeeded, 2 = invalid input / IO failure.
Only explicitly synthetic assembly JSON is opened; external references are never followed.
No unit conversion is performed. rb1_first_run remains a deferred mapped-only path.
"""
import argparse
from bisect import bisect_right
import copy
import hashlib
import json
import math
from pathlib import Path
import re
import sys

MAX_BYTES = 512 * 1024 * 1024
MAX_CELLS = 1_000_000
FLOAT = re.compile(r'-?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)(?:[eE][+-]?[0-9]+)?\Z')


def require(ok, message):
    if not ok:
        raise ValueError(message)


def read_file(path):
    require(path.is_file(), f'{path}: expected regular file')
    require(path.stat().st_size <= MAX_BYTES, f'{path}: file too large')
    data = path.read_bytes()
    require(len(data) <= MAX_BYTES, f'{path}: file too large')
    return data


def parse_mapped(path):
    data = read_file(path)
    text = data.decode('ascii')
    tokens = []
    for line, content in enumerate(text.split('\n'), 1):
        tokens.extend((m.group(), line) for m in re.finditer(r'[^ \t\r\v\f]+', content))
    fields, output = {}, []
    cursor = 0

    def take(name, row=None, integer=False, word=False):
        nonlocal cursor
        require(cursor < len(tokens), f'{path}: missing {name}')
        raw, line = tokens[cursor]
        cursor += 1
        require(len(raw) <= 96, f'{path}:{line}: oversized token')
        if word:
            value = raw
        elif integer:
            require(re.fullmatch(r'[0-9]+', raw), f'{path}:{line}: invalid integer {name}')
            value = int(raw)
            require(value <= 2**64-1, f'{name}: integer overflow')
        else:
            require(FLOAT.fullmatch(raw), f'{path}:{line}: invalid number {name}')
            value = float(raw)
            require(math.isfinite(value), f'{name}: nonfinite value')
        if row is not None:
            output.append(raw)
            fields[name] = {'value': value, 'source': {'file': str(path), 'line': line,
                'field': name}, 'contract_row': row, 'token_index': len(output)}
        return value

    require(take('header', word=True) == 'chipcae.mapped-problem/1', 'unsupported mapped version')
    kind = take('kind', word=True)
    kind_line = tokens[1][1]
    require(kind in ('scalar', 'diag3'), 'unsupported kind')
    dims = [take(n, row, integer=True) for row, n in enumerate(('nx','ny','nz'), 1)]
    nc = math.prod(dims)
    require(all(dims) and nc <= MAX_CELLS, 'invalid grid or cell limit exceeded')
    # Native dimensions(..., max_cells=1e6), limits.hpp slots uses default 2.5e6.
    require(math.prod(n+2 for n in dims) <= 4_000_000, 'ghost storage limit exceeded')
    for axis, n, row in zip('xyz', dims, (4,5,6)):
        values = [take(f'{axis}[{i}]', row) for i in range(n+1)]
        require(all(a < b for a,b in zip(values, values[1:])) and
                math.isfinite(values[-1]-values[0]), f'invalid {axis} axis')
    output.append(kind)
    fields['kind'] = {'value':kind, 'source':{'file':str(path), 'line':kind_line,
        'field':'kind'}, 'contract_row':7, 'token_index':len(output)}
    nm = take('Nm', 8, integer=True)
    require(0 < nm <= MAX_CELLS, 'invalid material count')
    for i in range(nm):
        k = [take(f'materials[{i}].k{a}', 9) for a in 'xyz']
        require(all(v > 0 for v in k), 'invalid conductivity')
        require(kind != 'scalar' or k[0] == k[1] == k[2], 'scalar must repeat k')
    for c in range(nc):
        require(take(f'material[{c}]', 10, integer=True) < nm, 'unknown material')
    warning = take('warning', 11, integer=True)
    flags = [take(f'direction[{c}]', 12, integer=True) for c in range(nc)]
    require(all(f <= 1 for f in flags), 'mapped direction flag must be 0/1')
    require(warning == sum(f != 0 for f in flags), 'direction count mismatch')
    require(cursor == len(tokens), 'trailing mapping data (conditions are not accepted here)')
    return ' '.join(output), fields, data


def reject_duplicate_keys(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, f'duplicate JSON key {key}')
        result[key] = value
    return result


def read_synthetic_assembly(path):
    """Synthetic adapter, NOT real_assembly / evidence verification (C++:110–147)."""
    data = read_file(path)
    a = json.loads(data, object_pairs_hook=reject_duplicate_keys,
                   parse_constant=lambda s: (_ for _ in ()).throw(ValueError(f'invalid JSON {s}')))
    require(isinstance(a, dict) and set(a) == {
        'schema', 'profile', 'units', 'placement_m', 'bodies'}, 'synthetic assembly fields required')
    require(a['schema'] == 'chipcae.synthetic-assembly/1' and a['profile'] == 'synthetic'
            and a['units'] == 'm', 'only synthetic assembly JSON in metres is accepted')
    return a, data


def assembly_number(value):
    require(type(value) in (int, float) and math.isfinite(value), 'invalid assembly number')
    return float(value)


def assembly_triple(value):
    require(isinstance(value, list) and len(value) == 3, 'expected assembly xyz triple')
    return [assembly_number(v) for v in value]


def prepare_bodies(a, board_axes):
    """C++:149–187,195–217: local bodies -> world once; PCB stays in mapped frame."""
    shift = assembly_triple(a['placement_m'])
    require(isinstance(a['bodies'], list) and a['bodies'], 'missing synthetic bodies')
    bodies, ids, roles = [], set(), set()
    for n, b in enumerate(a['bodies']):
        require(isinstance(b, dict) and set(b) == {
            'id', 'role', 'lo_m', 'hi_m', 'volume_m3', 'k_W_mK'}, 'invalid body fields')
        require(isinstance(b['id'], str) and isinstance(b['role'], str), 'invalid body identity')
        require(b['id'] and b['id'] not in ids and b['role'] not in roles,
                'duplicate body id or role')
        require(b['role'] in ('silicon', 'tim', 'lid', 'adhesive'), 'unknown body role')
        ids.add(b['id'])
        roles.add(b['role'])
        lo, hi = assembly_triple(b['lo_m']), assembly_triple(b['hi_m'])
        volume = 1.0
        for d in range(3):
            require(hi[d] > lo[d], 'invalid body box')
            volume *= hi[d] - lo[d]
            lo[d] += shift[d]
            hi[d] += shift[d]
            require(math.isfinite(lo[d]) and math.isfinite(hi[d]) and hi[d] > lo[d],
                    'invalid translated body box')
        measured = assembly_number(b['volume_m3'])
        # Finite volume is an explicit prototype guard, not a claimed C++ evidence extension.
        require(math.isfinite(volume) and measured > 0 and abs(volume-measured) <= 1e-9*volume,
                'body is not proven cuboid')
        k = assembly_number(b['k_W_mK'])
        require(k > 0, 'invalid body conductivity')
        bodies.append(dict(id=b['id'], role=b['role'], lo=lo, hi=hi, k=k, input_index=n))
    require(roles == {'silicon', 'tim', 'lid', 'adhesive'}, 'missing required body role')
    for i, b in enumerate(bodies):
        require(b['lo'][2] >= board_axes[2][-1], 'body overlaps PCB or below PCB top')
        for c in bodies[i+1:]:
            require(not all(min(b['hi'][d], c['hi'][d]) > max(b['lo'][d], c['lo'][d])
                            for d in range(3)), 'overlapping bodies')
    return bodies


# Floating-point duplicates from "body coordinate + placement_m" are a few ULP apart
# (chain1 12-28: y 2 and 4 ULP).  Merge only within this many ULP; a 1e-12 m gap
# stays a distinct interface (test_assembly_interface_insertion_exact_...).
NEAR_DUP_ULP = 8


def near_duplicate(a, b):
    return a != b and abs(a - b) <= NEAR_DUP_ULP * math.ulp(max(abs(a), abs(b)))


def merge_near_duplicate_edges(board_axes, bodies):
    """Snap translated body edges onto an existing coordinate within NEAR_DUP_ULP.

    Board (mapped) coordinates are never moved; a body edge snaps to the first
    existing coordinate (board, then earlier body edges in input order).
    Returns the list of merges for the mapping report."""
    merges = []
    for d, axis in enumerate(board_axes):
        pool = list(axis)
        for b in bodies:
            for side in ('lo', 'hi'):
                v = b[side][d]
                target = next((u for u in pool if near_duplicate(u, v)), None)
                if target is not None:
                    merges.append(dict(axis='xyz'[d], body=b['id'], side=side,
                                       before=v, after=target))
                    b[side][d] = target
                elif v not in pool:
                    pool.append(v)
    for i, b in enumerate(bodies):
        require(all(b['hi'][d] > b['lo'][d] for d in range(3)), 'merged body box collapsed')
        for c in bodies[i+1:]:
            require(not all(min(b['hi'][d], c['hi'][d]) > max(b['lo'][d], c['lo'][d])
                            for d in range(3)), 'overlapping bodies after merge')
    return merges


def insert_assembly_interfaces(board_axes, bodies):
    """C++:288–305. Exact sort/unique; bodies are ALREADY translated and merged."""
    axes = [sorted(set(axis + [b[side][d] for b in bodies for side in ('lo', 'hi')]))
            for d, axis in enumerate(board_axes)]
    require(not any(near_duplicate(a, b) for axis in axes for a, b in zip(axis, axis[1:])),
            'near-duplicate axis coordinates remain')
    lid = next(b for b in bodies if b['role'] == 'lid')
    require(axes[2][-1] == lid['hi'][2] and
            all(axes[d][0] == lid['lo'][d] and axes[d][-1] == lid['hi'][d] for d in (0, 1)),
            'lid does not cover exterior top boundary')
    dims = [len(axis)-1 for axis in axes]
    require(math.prod(dims) <= MAX_CELLS, 'assembled cell budget exceeded')
    require(math.prod(n+2 for n in dims) <= 4_000_000, 'assembled ghost budget exceeded')
    require(all(math.isfinite(axis[-1]-axis[0]) for axis in axes), 'assembled axis span overflow')
    return axes


def append_assembly_materials(materials, bodies):
    """C++:181–186,306–307. No deduplication, input body order, then air."""
    result = list(materials)
    for b in bodies:
        require(len(result) < 2**32-1, 'material overflow')
        b['material'] = len(result)
        result.append([b['k']] * 3)
    air = len(result)
    result.append([.02551] * 3)
    return result, air


def midpoint(a, b):
    """Overflow-safe floating midpoint; C++:318–320 uses std::midpoint."""
    half_max = sys.float_info.max / 2
    tiny = sys.float_info.min * 2
    if abs(a) <= half_max and abs(b) <= half_max:
        return (a+b)/2
    if abs(a) < tiny:
        return a+b/2
    if abs(b) < tiny:
        return a/2+b
    return a/2+b/2


def rebuild_assembly_cells(board_axes, axes, old_material, old_direction, bodies, air):
    """C++:90–94,308–330. Air/zero default, half-open centers, PCB then bodies."""
    def contains(lo, hi, c):
        return all(lo[d] <= c[d] < hi[d] for d in range(3))

    board_lo, board_hi = [a[0] for a in board_axes], [a[-1] for a in board_axes]
    material, direction, origins = [], [], []
    for i in range(len(axes[0])-1):
        for j in range(len(axes[1])-1):
            for k in range(len(axes[2])-1):
                c = [midpoint(axes[d][n], axes[d][n+1]) for d, n in enumerate((i, j, k))]
                mat, flag, origin = air, 0, ('air', None)
                if contains(board_lo, board_hi, c):
                    old_i, old_j, old_k = [bisect_right(a, v)-1 for a, v in zip(board_axes, c)]
                    old = (old_i*(len(board_axes[1])-1)+old_j)*(len(board_axes[2])-1)+old_k
                    mat, flag, origin = old_material[old], old_direction[old], ('board', old)
                for b in bodies:
                    if contains(b['lo'], b['hi'], c):
                        mat, origin = b['material'], ('body', b['input_index'])
                material.append(mat)
                direction.append(flag)
                origins.append(origin)
    return material, direction, origins


def assemble_synthetic(tokens, fields, a, path):
    """Re-emit rows 1–12 with rebuilt provenance; never append §6 physics."""
    old = copy.deepcopy(fields)
    raw = tokens.split()
    value = lambda name: old[name]['value']
    board_axes = [[value(f'{axis}[{i}]') for i in range(value(n)+1)]
                  for axis, n in zip('xyz', ('nx', 'ny', 'nz'))]
    nm = value('Nm')
    materials = [[value(f'materials[{i}].k{d}') for d in 'xyz'] for i in range(nm)]
    nc = math.prod(value(n) for n in ('nx', 'ny', 'nz'))
    bodies = prepare_bodies(a, board_axes)
    merges = merge_near_duplicate_edges(board_axes, bodies)
    axes = insert_assembly_interfaces(board_axes, bodies)
    materials, air = append_assembly_materials(materials, bodies)
    material, direction, origins = rebuild_assembly_cells(board_axes, axes,
        [value(f'material[{i}]') for i in range(nc)],
        [value(f'direction[{i}]') for i in range(nc)], bodies, air)
    output = []
    fields.clear()

    def source(field):
        return {'file': str(path), 'field': field}

    def emit(name, v, row, src=None, old_name=None, **extra):
        if old_name is not None:
            src = old[old_name]['source']
            lexeme = raw[old[old_name]['token_index']-1]
        else:
            lexeme = str(v)
        output.append(lexeme)
        fields[name] = dict(value=v, source=src, contract_row=row,
                            token_index=len(output), **extra)

    for d, n in enumerate(('nx', 'ny', 'nz')):
        emit(n, len(axes[d])-1, d+1, source('$.bodies'), derived='exact interface insertion')
    for d, axis in enumerate('xyz'):
        old_nodes = {v: i for i, v in enumerate(board_axes[d])}
        for i, v in enumerate(axes[d]):
            if v in old_nodes:
                emit(f'{axis}[{i}]', v, d+4, old_name=f'{axis}[{old_nodes[v]}]')
            else:
                refs = [source(f'$.bodies[{b["input_index"]}].{side}_m[{d}]')
                        for b in bodies for side in ('lo', 'hi') if b[side][d] == v]
                emit(f'{axis}[{i}]', v, d+4, refs[0],
                     derived_from=refs+[source(f'$.placement_m[{d}]')],
                     derived='body coordinate + placement_m (once)')
    emit('kind', value('kind'), 7, old_name='kind')
    emit('Nm', len(materials), 8, source('$.bodies'), derived='mapped + bodies + air')
    for i, material_k in enumerate(materials):
        for d, v in zip('xyz', material_k):
            name = f'materials[{i}].k{d}'
            if i < nm:
                emit(name, v, 9, old_name=name)
            elif i < air:
                emit(name, v, 9, source(f'$.bodies[{i-nm}].k_W_mK'))
            else:
                emit(name, v, 9, {'file': 'mapped_product.cpp@f766b469', 'line': 307,
                                 'field': 'air conductivity'})
    for i, (v, (kind, index)) in enumerate(zip(material, origins)):
        if kind == 'board':
            emit(f'material[{i}]', v, 10, old_name=f'material[{index}]')
        else:
            emit(f'material[{i}]', v, 10, source(f'$.bodies[{index}]') if kind == 'body'
                 else {'file': 'mapped_product.cpp@f766b469', 'line': 308, 'field': 'air ID'},
                 derived='cell center membership; zero-based material ID')
    emit('warning', sum(v != 0 for v in direction), 11, derived='count of nonzero rebuilt flags')
    for i, (v, (kind, index)) in enumerate(zip(direction, origins)):
        # Validated bodies are outside PCB, so body/air flags remain zero (C++:309,326).
        emit(f'direction[{i}]', v, 12,
             None if kind == 'board' else {'file': 'mapped_product.cpp@f766b469',
                                         'line': 309, 'field': 'direction zero initialization'},
             old_name=f'direction[{index}]' if kind == 'board' else None)
    return ' '.join(output), {
        'body_material_ids': {b['id']: b['material'] for b in bodies}, 'air_material_id': air,
        'coordinate_stage': 'mapped PCB unchanged; local body + placement_m once before insertion',
        'world_bodies': bodies,
        'near_duplicate_merges': merges,
        'unverified': ['UNVERIFIED: formal provenance / contacts / lower_path gates (C++:110–147,218–287) '
                       'are outside this synthetic merge adapter',
                       'UNVERIFIED: extreme/adjacent floating-point midpoint behavior has no C++ differential test',
                       'UNVERIFIED: native global tensor-kind versus per-material Tensor::diag3 is not readback-tested']}


def conditions_report(path, fields, pending):
    data = read_file(path)
    j = json.loads(data, object_pairs_hook=reject_duplicate_keys,
                   parse_constant=lambda s: (_ for _ in ()).throw(ValueError(f'invalid JSON {s}')))
    require(isinstance(j, dict), 'conditions must be object')
    require(j.get('schema') == 'chipcae.thermal-conditions/1', 'unsupported conditions schema')
    require(j.get('profile') in ('synthetic','rb1_first_run'), 'unsupported conditions profile')
    for name, row in [('bottom_K',13), ('ambient_K',14), ('h',15)]:
        fields[name] = {'value':None, 'source':None, 'contract_row':row,
                        'status':'PENDING-§6', 'emitted':False}
    boundaries = j.get('boundaries')
    if j['profile'] == 'synthetic' and isinstance(boundaries, list) and len(boundaries) == 6:
        # Frozen historical H:44–46: -x,+x,-y,+y,-z,+z. Only +z is transferable.
        top = boundaries[5]
        if isinstance(top, dict) and top.get('kind') == 'convective':
            for name, key in [('ambient_K','ambient_K'), ('h','h_W_m2K')]:
                value = top.get(key)
                require(type(value) in (int,float) and math.isfinite(value) and value > 0,
                        f'invalid top boundary {key}')
                fields[name].update(value=value, source={'file':str(path),
                    'field':f'$.boundaries[5].{key}'}, status='detached-known')
    for key in ('bottom_K','sources','surface_sources','dies','source_ids','die_ids','boundaries'):
        if key in j:
            pending.append({'field':key, 'status':'PENDING-§6',
                'source':{'file':str(path),'field':f'$.{key}'},
                'reason':'encountered; not converted to legacy native physics or identity'})
    if j['profile'] == 'rb1_first_run':
        pending.append({'field':'assembly', 'status':'PENDING-§6',
            'source':{'file':str(path),'field':'$.assembly'},
            'reason':'not opened; assembly grid/material rebuild and profile conditions unresolved'})
    return data, j['profile']


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--version', choices=('1','2'), default='1')
    parser.add_argument('--mapped', type=Path, required=True)
    parser.add_argument('--conditions', type=Path, required=True)
    parser.add_argument('--assembly', type=Path,
                        help='synthetic conditions only: chipcae.synthetic-assembly/1 JSON; '
                             'rb1_first_run keeps this argument deferred and unopened')
    for name in ('assembly-sha256','conditions-sha256','stable-ids-sha256','registration-sha256', 'signoff-sha256'):
        parser.add_argument('--'+name)
    for name in ('stable-ids','registration','signoff-file'):
        parser.add_argument('--'+name,type=Path)
    parser.add_argument('--report-signoff',choices=('pending','signed'),default='pending')
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    try:
        report_path = args.out.parent / 'mapping-report.json'
        require(not args.out.exists() and not report_path.exists(), 'output already exists; use a fresh directory')
        require(args.out != report_path, '--out conflicts with report path')
        tokens, fields, mapped = parse_mapped(args.mapped)
        if args.version == '2':
            from v2_conversion import convert_v2
            j = json.loads(read_file(args.conditions), object_pairs_hook=reject_duplicate_keys)
            require(j.get('schema') == 'chipcae.thermal-conditions/1', 'conditions.schema')
            if j.get('profile') == 'rb1_first_run':
                from real_conversion import convert_rb1, verified
                for name in ('assembly','stable_ids','registration'):
                    require(getattr(args,name) is not None, 'rb1 profile: '+name+' required')
                a = json.loads(verified(args.assembly,args.assembly_sha256))
                require(hashlib.sha256(mapped).hexdigest() == a.get('mapped_sha256'), 'mapped sha256 mismatch')
                tokens, report = convert_rb1(tokens, fields, **{name:getattr(args,name) for name in (
                    'assembly','conditions','stable_ids','registration','assembly_sha256','conditions_sha256',
                    'stable_ids_sha256','registration_sha256','report_signoff','signoff_file','signoff_sha256')})
                args.out.write_text(tokens,encoding='ascii')
                report_path.write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n')
                print(report['status']+': '+str(args.out))
                return 0
            require(not args.assembly, 'v2 assembly: supply explicit synthetic final bodies in conditions')
            tokens = convert_v2(tokens, fields, j)
            args.out.write_text(tokens, encoding='ascii')
            report_path.write_text(json.dumps({'status':'SYNTHETIC', 'consumable_native':True, 'version':2, 'inputs':[{'file':str(p), 'sha256':hashlib.sha256(read_file(p)).hexdigest()} for p in (args.mapped,args.conditions)]}, indent=2)+'\n')
            print(f'SYNTHETIC v2: {args.out}')
            return 0
        pending = [{'field':name, 'status':'PENDING-§6', 'source':None, 'reason':reason}
            for name, reason in [
                ('bottom_K','no frozen equivalent; never copied from ambient'),
                ('volume_sources','Ns and source lo/hi/watts not emitted'),
                ('surface_sources','no frozen legacy slot; never spread into volume'),
                ('dies','Nd, IDs, boxes and report not emitted'),
                ('die_ID','no frozen identity mapping; body IDs never become die IDs'),
                ('source_ID','no frozen legacy slot; never inferred')]]
        conditions, profile = conditions_report(args.conditions, fields, pending)
        assembly_data, assembly_info = None, None
        if args.assembly and profile == 'synthetic':
            a, assembly_data = read_synthetic_assembly(args.assembly)
            detached = {n: fields[n] for n in ('bottom_K', 'ambient_K', 'h')}
            tokens, assembly_info = assemble_synthetic(tokens, fields, a, args.assembly)
            fields.update(detached)
        report = {'status':'PARTIAL', 'consumable_native':False,
            'prefix_contract_rows':'1–12',
            'grid_stage':'synthetic-assembled' if assembly_info else 'mapped-only; assembly NOT applied',
            'cell_order':'(i*ny+j)*nz+k; k fastest; material zero-based',
            'fields':fields, 'pending':pending,
            'assembly_argument':str(args.assembly) if args.assembly else None,
            'assembly_read':assembly_data is not None, 'assembly':assembly_info,
            'inputs':[{'file':str(p),'sha256':hashlib.sha256(d).hexdigest()}
                for p,d in [(args.mapped,mapped),(args.conditions,conditions)]]}
        if assembly_data is not None:
            report['inputs'].append({'file':str(args.assembly),
                                     'sha256':hashlib.sha256(assembly_data).hexdigest()})
        args.out.write_text(tokens, encoding='ascii')
        report_path.write_text(json.dumps(report, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')
        print(f'PARTIAL: {args.out}; {report_path}; NOT consumable input.native')
        return 0
    except (OSError, ValueError, OverflowError) as exc:
        print(f'ERROR: {exc}', file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
