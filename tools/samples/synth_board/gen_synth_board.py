#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Generate deterministic synthetic IPC-2581 boards and primitive-derived facts.

This tool intentionally imports neither the independent oracle nor the checker.
Lengths, areas and volumes are millimetres, mm² and mm³ respectively.
"""
import argparse
from decimal import Decimal, InvalidOperation
import json
from pathlib import Path
import sys
import xml.etree.ElementTree as ET


ZERO = Decimal(0)
ONE = Decimal(1)


class ParameterError(ValueError):
    """A stable, user-facing validation diagnostic."""


def require_fields(record, fields, context):
    if not isinstance(record, dict):
        raise ParameterError(f'{context}: expected an object')
    for field in fields:
        if field not in record:
            raise ParameterError(f'{context}: missing {field}')


def number(value, context, *, positive=False):
    try:
        if isinstance(value, bool):
            raise InvalidOperation
        result = Decimal(str(value))
        if not result.is_finite() or (positive and result <= 0):
            raise InvalidOperation
        return result
    except (InvalidOperation, ValueError):
        suffix = 'finite and positive' if positive else 'finite'
        raise ParameterError(f'{context} must be {suffix}') from None


def on_grid(value, grid, context):
    if value % grid:
        raise ParameterError(f'{context}: coordinate is not on grid')


def rectangle(x, y, width, height):
    return [(x, y), (x + width, y), (x + width, y + height), (x, y + height)]


def clockwise_rectangle(x, y, width, height):
    return [(x, y), (x, y + height), (x + width, y + height), (x + width, y)]


def shapes(board, layer):
    """XML geometry: rectangles, plus a notched exterior for perforated sheets."""
    length, width = board['length_mm'], board['width_mm']
    p = layer['pattern']
    kind = p['kind']
    result = []
    if kind == 'full':
        result.append((rectangle(ZERO, ZERO, length, width), []))
    elif kind == 'strips':
        for a, b in sorted(p['ranges_mm']):
            result.append((rectangle(a, ZERO, b-a, width) if p['axis'] == 'x'
                           else rectangle(ZERO, a, length, b-a), []))
    elif kind == 'checkerboard':
        for x in range(int(length)):
            for y in range(int(width)):
                if (x+y) % 2 == p['parity']:
                    result.append((rectangle(Decimal(x), Decimal(y), ONE, ONE), []))
    elif kind == 'perforated':
        size = p['hole_size_mm']
        outer = [(ZERO, ZERO)]
        # Boundary-removal cells are open notches, never touching Cutout rings.
        if ZERO in p['hole_y_mm']:
            for x in sorted(p['hole_x_mm']):
                outer.extend([(x, ZERO), (x, size), (x+size, size), (x+size, ZERO)])
        outer.extend([(length, ZERO), (length, width), (ZERO, width)])
        holes = [clockwise_rectangle(x, y, size, size)
                 for x in sorted(p['hole_x_mm']) for y in sorted(p['hole_y_mm']) if y > 0]
        result.append((outer, holes))
    for pad in sorted(p.get('pads', []), key=lambda v: (v['x_mm'], v['y_mm'])):
        result.append((rectangle(pad['x_mm'], pad['y_mm'], pad['size_mm'], pad['size_mm']), []))
    if layer['kind'] == 'mask':
        result[0][1].extend(clockwise_rectangle(w['x_mm'], w['y_mm'], w['width_mm'], w['height_mm'])
                            for w in sorted(layer['openings'], key=lambda v: (v['x_mm'], v['y_mm'])))
    return result


def primitive_area(board, layer):
    """Truth calculation from dimensions, independent of XML rings/shoelace."""
    length, width = board['length_mm'], board['width_mm']
    p = layer['pattern']
    kind = p['kind']
    if kind == 'full':
        area = length * width
    elif kind == 'strips':
        area = sum((b-a for a, b in p['ranges_mm']), ZERO) * (width if p['axis'] == 'x' else length)
    elif kind == 'checkerboard':
        nx, ny = int(length), int(width)
        even = ((nx+1)//2) * ((ny+1)//2) + (nx//2) * (ny//2)
        area = Decimal(even if p['parity'] == 0 else nx*ny-even)
    else:
        area = length*width - len(p['hole_x_mm'])*len(p['hole_y_mm'])*p['hole_size_mm']**2
    area += sum((v['size_mm']**2 for v in p.get('pads', [])), ZERO)
    return area - sum((v['width_mm']*v['height_mm'] for v in layer.get('openings', [])), ZERO)


def validate_pattern(board, layer, context):
    p = layer['pattern']
    require_fields(p, ('kind',), context + '/pattern')
    kind = p['kind']
    length, width, grid = board['length_mm'], board['width_mm'], board['grid_mm']
    if kind not in ('full', 'strips', 'checkerboard', 'perforated'):
        raise ParameterError(f'{context}: unsupported pattern')
    if kind == 'strips':
        require_fields(p, ('axis', 'ranges_mm'), context)
        if p['axis'] not in ('x', 'y') or not isinstance(p['ranges_mm'], list) or not p['ranges_mm']:
            raise ParameterError(f'{context}: invalid strips')
        limit = length if p['axis'] == 'x' else width
        previous = ZERO
        for span in sorted(p['ranges_mm']):
            if len(span) != 2:
                raise ParameterError(f'{context}: invalid strip range')
            a, b = (number(v, context + ': strip coordinate') for v in span)
            if not ZERO <= a < b <= limit or a < previous:
                raise ParameterError(f'{context}: overlapping or outside strips')
            previous = b
            for v in (a, b):
                on_grid(v, grid, context)
    elif kind == 'checkerboard':
        require_fields(p, ('parity',), context)
        if p['parity'] not in (0, 1) or length % ONE or width % ONE:
            raise ParameterError(f'{context}: checkerboard requires integer dimensions and parity 0 or 1')
    elif kind == 'perforated':
        require_fields(p, ('hole_x_mm', 'hole_y_mm', 'hole_size_mm'), context)
        size = number(p['hole_size_mm'], context + ': hole_size_mm', positive=True)
        on_grid(size, grid, context)
        for field, limit in (('hole_x_mm', length), ('hole_y_mm', width)):
            coordinates = p[field]
            if not isinstance(coordinates, list) or not coordinates or len(set(coordinates)) != len(coordinates):
                raise ParameterError(f'{context}: invalid hole coordinates')
            previous = -size
            for v in sorted(coordinates):
                v = number(v, context + ': hole coordinate')
                on_grid(v, grid, context)
                if v < 0 or v+size >= limit or (field == 'hole_x_mm' and v == 0) or v < previous+size:
                    raise ParameterError(f'{context}: unsupported or overlapping boundary holes')
                previous = v
    pads = p.get('pads', [])
    if pads and kind != 'checkerboard':
        raise ParameterError(f'{context}: pads require checkerboard')
    for pad in pads:
        require_fields(pad, ('x_mm', 'y_mm', 'size_mm'), context + '/pad')
        x = number(pad['x_mm'], context + ': pad x_mm')
        y = number(pad['y_mm'], context + ': pad y_mm')
        size = number(pad['size_mm'], context + ': pad size_mm', positive=True)
        for v in (x, y, size):
            on_grid(v, grid, context)
        if not (0 <= x < x+size <= length and 0 <= y < y+size <= width and
                int(x) == int(x+size) and int(y) == int(y+size) and
                (int(x)+int(y)) % 2 != p['parity']):
            raise ParameterError(f'{context}: pad must lie within a white cell')
    for i, pad in enumerate(pads):
        for other in pads[i+1:]:
            if (min(pad['x_mm']+pad['size_mm'], other['x_mm']+other['size_mm']) > max(pad['x_mm'], other['x_mm']) and
                    min(pad['y_mm']+pad['size_mm'], other['y_mm']+other['size_mm']) > max(pad['y_mm'], other['y_mm'])):
                raise ParameterError(f'{context}: overlapping pads')


def load_boards(path):
    try:
        with path.open(encoding='utf-8') as stream:
            data = json.load(stream, parse_float=Decimal, parse_int=Decimal)
    except FileNotFoundError:
        raise ParameterError('parameters not found') from None
    except (ValueError, OSError):
        raise ParameterError('invalid parameter JSON') from None
    if not isinstance(data, dict) or not isinstance(data.get('boards'), list) or not data['boards']:
        raise ParameterError('boards must be nonempty')
    if data.get('units') != 'mm':
        raise ParameterError('units must be mm')
    ids = set()
    for board in data['boards']:
        require_fields(board, ('id',), 'board')
        bid = board['id']
        if not isinstance(bid, str) or not bid or any(c not in 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-' for c in bid):
            raise ParameterError('invalid board ID')
        if bid in ids:
            raise ParameterError(f'duplicate board ID: {bid}')
        ids.add(bid)
    for board in data['boards']:
        bid = board['id']
        require_fields(board, ('length_mm', 'width_mm', 'grid_mm', 'symmetric', 'layers'), bid)
        for field in ('length_mm', 'width_mm', 'grid_mm'):
            board[field] = number(board[field], f'{bid}: {field}', positive=True)
        for field in ('length_mm', 'width_mm'):
            on_grid(board[field], board['grid_mm'], bid)
        if not isinstance(board['symmetric'], bool):
            raise ParameterError(f'{bid}: symmetric must be boolean')
        layers = board['layers']
        if not isinstance(layers, list):
            raise ParameterError(f'{bid}: layers must be an array')
        if sum(l.get('kind') == 'copper' for l in layers) not in (2, 4, 8):
            raise ParameterError(f'{bid}: copper layer count must be 2, 4, or 8')
        names = set()
        for layer in layers:
            require_fields(layer, ('name',), bid + '/layer')
            name = layer['name']
            if not isinstance(name, str) or not name:
                raise ParameterError(f'{bid}: invalid layer name')
            if name in names:
                raise ParameterError(f'{bid}: duplicate layer name: {name}')
            names.add(name)
        for layer in layers:
            context = f"{bid}/{layer['name']}"
            require_fields(layer, ('kind', 'material', 'thickness_mm', 'pattern'), context)
            kind = layer['kind']
            if kind not in ('copper', 'dielectric', 'mask'):
                raise ParameterError(f'{context}: unsupported layer kind')
            if layer['material'] != {'copper': 'COPPER', 'dielectric': 'FR4', 'mask': 'SOLDERMASK'}[kind]:
                raise ParameterError(f'{context}: invalid material')
            layer['thickness_mm'] = number(layer['thickness_mm'], f'{context}: thickness_mm', positive=True)
            if kind == 'copper':
                require_fields(layer, ('target_coverage',), context)
                try:
                    target = number(layer['target_coverage'], '')
                    if not 0 <= target <= 1:
                        raise ParameterError('range')
                except ParameterError:
                    raise ParameterError(f'{context}: target_coverage must be finite and in [0,1]') from None
                layer['target_coverage'] = target
            validate_pattern(board, layer, context)
            windows = layer.get('openings', [])
            if kind == 'mask':
                require_fields(layer, ('openings',), context)
                if layer['name'] not in ('F.Mask', 'B.Mask') or layer['thickness_mm'] != Decimal('.02') or layer['pattern']['kind'] != 'full':
                    raise ParameterError(f'{context}: invalid mask layer')
            elif windows:
                raise ParameterError(f'{context}: openings require mask layer')
            for w in windows:
                require_fields(w, ('x_mm', 'y_mm', 'width_mm', 'height_mm'), context + '/opening')
                for f in ('x_mm', 'y_mm', 'width_mm', 'height_mm'):
                    w[f] = number(w[f], f'{context}: opening {f}', positive=f in ('width_mm', 'height_mm'))
                    on_grid(w[f], board['grid_mm'], context)
                if not (0 < w['x_mm'] < w['x_mm']+w['width_mm'] < board['length_mm'] and
                        0 < w['y_mm'] < w['y_mm']+w['height_mm'] < board['width_mm']):
                    raise ParameterError(f'{context}: opening outside board')
            for i, w in enumerate(windows):
                for v in windows[i+1:]:
                    if (min(w['x_mm']+w['width_mm'], v['x_mm']+v['width_mm']) > max(w['x_mm'], v['x_mm']) and
                            min(w['y_mm']+w['height_mm'], v['y_mm']+v['height_mm']) > max(w['y_mm'], v['y_mm'])):
                        raise ParameterError(f'{context}: overlapping openings')
            if kind == 'copper':
                actual = primitive_area(board, layer) / (board['length_mm']*board['width_mm'])
                # Permit only the declared relative comparison tolerance, never
                # round to a neighbouring occupied-cell count.
                if abs(actual-target) > Decimal('1e-12') * max(abs(target), Decimal('1e-30')):
                    raise ParameterError(f'{context}: target coverage is not attainable on grid')
        core = [l for l in layers if l['kind'] != 'mask']
        if [l['kind'] for l in core] != ['copper' if i % 2 == 0 else 'dielectric' for i in range(len(core))] or len(core) % 2 != 1:
            raise ParameterError(f'{bid}: copper and dielectric layers must interleave')
        masks = [l['name'] for l in layers if l['kind'] == 'mask']
        if ('F.Mask' in masks and layers[0]['name'] != 'F.Mask') or ('B.Mask' in masks and layers[-1]['name'] != 'B.Mask'):
            raise ParameterError(f'{bid}: masks must be outside copper faces')
        if copper_core_symmetric(board) != board['symmetric']:
            raise ParameterError(f'{bid}: symmetry designation does not match geometry/thickness')
    return data['boards']


def copper_core_symmetric(board):
    core = [l for l in board['layers'] if l['kind'] != 'mask']
    return all(a['kind'] == b['kind'] and a['thickness_mm'] == b['thickness_mm'] and
               shapes(board, a) == shapes(board, b) for a, b in zip(core, reversed(core)))


def facts(board):
    layers = []
    for layer in board['layers']:
        area = primitive_area(board, layer)
        layers.append(dict(name=layer['name'], kind=layer['kind'], thickness_mm=float(layer['thickness_mm']),
                           area_mm2=float(area), coverage=float(area/(board['length_mm']*board['width_mm'])),
                           volume_mm3=float(area*layer['thickness_mm']),
                           opening_areas_mm2=[float(w['width_mm']*w['height_mm']) for w in layer.get('openings', [])]))
    return dict(board_id=board['id'], units='mm', layers=layers, symmetric=copper_core_symmetric(board),
                copper_core_thickness_mm=float(sum((l['thickness_mm'] for l in board['layers'] if l['kind'] != 'mask'), ZERO)),
                total_thickness_mm=float(sum((l['thickness_mm'] for l in board['layers']), ZERO)))


def formatted(value):
    return format(value, 'f').rstrip('0').rstrip('.') if '.' in format(value, 'f') else format(value, 'f')


def emit_ring(parent, tag, ring):
    node = ET.SubElement(parent, tag)
    for i, (x, y) in enumerate(ring):
        ET.SubElement(node, 'PolyBegin' if i == 0 else 'PolyStepSegment', x=formatted(x), y=formatted(y))
    return node


def xml_bytes(board):
    root = ET.Element('IPC-2581', revision='C')
    ecad = ET.SubElement(root, 'Ecad')
    ET.SubElement(ecad, 'CadHeader', units='MILLIMETER')
    cad = ET.SubElement(ecad, 'CadData')
    functions = {'copper': 'SIGNAL', 'dielectric': 'DIELECTRIC', 'mask': 'SOLDERMASK'}
    for layer in board['layers']:
        ET.SubElement(cad, 'Layer', name=layer['name'], layerFunction=functions[layer['kind']])
    group = ET.SubElement(ET.SubElement(cad, 'Stackup'), 'StackupGroup', name='S')
    for i, layer in enumerate(board['layers']):
        ET.SubElement(group, 'StackupLayer', layerOrGroupRef=layer['name'], thickness=formatted(layer['thickness_mm']),
                      sequence=str(i), matDes=layer['material'])
    step = ET.SubElement(cad, 'Step', name=board['id'])
    emit_ring(ET.SubElement(step, 'Profile'), 'Polygon', rectangle(ZERO, ZERO, board['length_mm'], board['width_mm']))
    # Dielectric occupies the profile through its stack entry, as in existing fixtures.
    for layer in board['layers']:
        if layer['kind'] == 'dielectric':
            continue
        feature = ET.SubElement(step, 'LayerFeature', layerRef=layer['name'])
        for outer, holes in shapes(board, layer):
            poly = emit_ring(ET.SubElement(feature, 'Set'), 'Polygon', outer)
            for hole in holes:
                emit_ring(poly, 'Cutout', hole)
    ET.indent(root, space='  ')
    return ET.tostring(root, encoding='utf-8', xml_declaration=True) + b'\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--params', type=Path, required=True)
    choice = parser.add_mutually_exclusive_group(required=True)
    choice.add_argument('--board')
    choice.add_argument('--list', action='store_true')
    parser.add_argument('--out', type=Path)
    args = parser.parse_args()
    if args.board is not None and args.out is None:
        parser.error('--out is required with --board')
    try:
        boards = load_boards(args.params)
        if args.list:
            print('\n'.join(board['id'] for board in boards))
            return 0
        board = next((b for b in boards if b['id'] == args.board), None)
        if board is None:
            raise ParameterError(f'unknown board: {args.board}')
        # All validation and serialization precedes creation of output artifacts.
        xml = xml_bytes(board)
        truth = json.dumps(facts(board), indent=2, sort_keys=True, allow_nan=False) + '\n'
        args.out.mkdir(parents=True, exist_ok=True)
        (args.out / (board['id']+'.xml')).write_bytes(xml)
        (args.out / (board['id']+'.truth.json')).write_text(truth, encoding='utf-8')
    except ParameterError as exc:
        print(f'gen_synth_board: {exc}', file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
