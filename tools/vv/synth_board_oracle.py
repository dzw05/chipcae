#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Parameter-only synthetic board oracle: rational shoelace integration.

No XML, truth files, importer output, generator or checker code is read. Boundary
notches are integrated as negative rectangles; this signed decomposition is
independent of the generator's connected exterior walk.
"""
import argparse
from fractions import Fraction
from itertools import product
import json
from pathlib import Path
import sys


def signed_area(vertices):
    total = Fraction(0)
    previous = vertices[-1]
    for current in vertices:
        total += previous[0]*current[1] - current[0]*previous[1]
        previous = current
    return total / 2


def expand_layer(board, layer):
    """Expand parameter primitives into independently ordered signed rings."""
    length, width = board['length_mm'], board['width_mm']
    rule = layer['pattern']
    mode = rule['kind']
    # Bounds carry orientation signs. The shoelace sum, not rectangle area
    # formulas, supplies all reported material areas.
    bounds = []
    if mode in ('full', 'perforated'):
        bounds.append((0, 0, length, width, 1))
        if mode == 'perforated':
            edge = rule['hole_size_mm']
            for y, x in product(rule['hole_y_mm'], rule['hole_x_mm']):
                bounds.append((x, y, x+edge, y+edge, -1))
    elif mode == 'checkerboard':
        for y, x in product(range(int(width)), range(int(length))):
            if (x+y) % 2 == rule['parity']:
                bounds.append((x, y, x+1, y+1, 1))
    elif mode == 'strips':
        for low, high in rule['ranges_mm']:
            bounds.append((low, 0, high, width, 1) if rule['axis'] == 'x'
                          else (0, low, length, high, 1))
    else:
        raise ValueError('unsupported pattern: ' + str(mode))
    for pad in rule.get('pads', []):
        left, bottom, edge = (pad[k] for k in ('x_mm', 'y_mm', 'size_mm'))
        bounds.append((left, bottom, left+edge, bottom+edge, 1))
    for window in layer.get('openings', []):
        left, bottom, dx, dy = (window[k] for k in ('x_mm', 'y_mm', 'width_mm', 'height_mm'))
        bounds.append((left, bottom, left+dx, bottom+dy, -1))
    rings = []
    for left, bottom, right, top, sign in bounds:
        # Different starting point and enumeration from the XML writer.
        corners = [(right, top), (left, top), (left, bottom), (right, bottom)]
        rings.append(corners if sign > 0 else list(reversed(corners)))
    return rings


def geometry_signature(rings):
    """Compare occupied horizontal intervals, independent of ring decomposition.

    Adjacent equal bands merge. This permits geometrically equivalent pattern
    encodings (e.g. two adjacent strips and one full sheet) to mirror each other.
    """
    levels = sorted({y for ring in rings for x, y in ring})
    bands = []
    for bottom, top in zip(levels, levels[1:]):
        y = (bottom+top)/2
        events = {}
        for ring in rings:
            # All oracle primitives are rectangles; shoelace determines sign.
            xs = [x for x, py in ring]
            ys = [py for x, py in ring]
            if min(ys) < y < max(ys):
                sign = 1 if signed_area(ring) > 0 else -1
                events[min(xs)] = events.get(min(xs), 0) + sign
                events[max(xs)] = events.get(max(xs), 0) - sign
        intervals, depth, start = [], 0, None
        for x in sorted(events):
            before = depth
            depth += events[x]
            if before == 0 and depth > 0:
                start = x
            elif before > 0 and depth == 0:
                intervals.append((start, x))
            if depth not in (0, 1):
                raise ValueError('overlapping primitives or invalid subtraction')
        if depth:
            raise ValueError('unclosed occupancy interval')
        if bands and bands[-1][2] == intervals:
            bands[-1] = (bands[-1][0], top, intervals)
        else:
            bands.append((bottom, top, intervals))
    return bands


def evaluate(board):
    length = board['length_mm']
    width = board['width_mm']
    if length <= 0 or width <= 0:
        raise ValueError('board dimensions must be positive')
    area_of_board = length*width
    facts, core = [], []
    for layer in board['layers']:
        thickness = layer['thickness_mm']
        if thickness <= 0:
            raise ValueError('layer thickness must be positive')
        rings = expand_layer(board, layer)
        area = sum(map(signed_area, rings), Fraction(0))
        coverage = area/area_of_board
        if layer['kind'] == 'copper':
            target = layer['target_coverage']
            if not 0 <= target <= 1:
                raise ValueError('target coverage must be in [0,1]')
            # Targets written by binary-float JSON producers can contain a final
            # representation digit (SB3). Apply the specified relative tolerance;
            # never quantize coverage or change an occupied grid cell.
            if abs(coverage-target) > Fraction(1, 10**12)*abs(target):
                raise ValueError('target coverage is not attainable on grid')
        signature = geometry_signature(rings)
        if layer['kind'] != 'mask':
            core.append((layer['kind'], thickness, signature))
        windows = []
        for w in layer.get('openings', []):
            x, y, dx, dy = (w[k] for k in ('x_mm', 'y_mm', 'width_mm', 'height_mm'))
            windows.append(float(signed_area([(x, y), (x+dx, y), (x+dx, y+dy), (x, y+dy)])))
        facts.append(dict(name=layer['name'], kind=layer['kind'], thickness_mm=float(thickness),
                          area_mm2=float(area), coverage=float(coverage), volume_mm3=float(area*thickness),
                          opening_areas_mm2=windows))
    symmetric = core == list(reversed(core))
    if symmetric != board['symmetric']:
        raise ValueError('symmetry designation does not match geometry/thickness')
    return dict(board_id=board['id'], units='mm', layers=facts, symmetric=symmetric,
                copper_core_thickness_mm=float(sum((l['thickness_mm'] for l in board['layers']
                                                   if l['kind'] != 'mask'), Fraction(0))),
                total_thickness_mm=float(sum((l['thickness_mm'] for l in board['layers']), Fraction(0))))


def reject_constant(value):
    raise ValueError('nonfinite parameter: ' + value)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--params', required=True, type=Path)
    parser.add_argument('--board', required=True)
    parser.add_argument('--json', action='store_true')
    args = parser.parse_args()
    try:
        with args.params.open(encoding='utf-8') as stream:
            document = json.load(stream, parse_float=Fraction, parse_int=Fraction,
                                 parse_constant=reject_constant)
        if document['units'] != 'mm':
            raise ValueError('units must be mm')
        records = document['boards']
        if not records:
            raise ValueError('boards must be nonempty')
        ids = [b['id'] for b in records]
        if len(set(ids)) != len(ids):
            raise ValueError('duplicate board ID')
        board = next((b for b in records if b['id'] == args.board), None)
        if board is None:
            raise ValueError('unknown board: ' + args.board)
        result = evaluate(board)
        if args.json:
            print(json.dumps(result, indent=2, sort_keys=True, allow_nan=False))
        else:
            print(f"{result['board_id']}: symmetric={result['symmetric']}")
            for layer in result['layers']:
                print(f"{layer['name']}: area_mm2={layer['area_mm2']}, coverage={layer['coverage']}, "
                      f"volume_mm3={layer['volume_mm3']}")
            print(f"copper_core_thickness_mm={result['copper_core_thickness_mm']}, "
                  f"total_thickness_mm={result['total_thickness_mm']}")
    except (OSError, ValueError, KeyError, TypeError, ZeroDivisionError) as exc:
        print(f'synth_board_oracle: {exc}', file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
