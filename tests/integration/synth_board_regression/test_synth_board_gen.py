#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Acceptance contract for the synthetic-board tools (standard library only).

The fixture schema uses an ordered ``boards`` array and ordered ``layers``.
Layer patterns are full, strips (axis/ranges_mm), checkerboard (parity), or
perforated (hole_x_mm/hole_y_mm/hole_size_mm); optional pads add small squares.
Mask layers carry explicit rectangular openings. All coordinates are in mm.

The oracle and truth JSON must expose board_id, layers, symmetric,
copper_core_thickness_mm, total_thickness_mm. Each ordered layer fact contains
name, kind, thickness_mm, area_mm2, coverage, volume_mm3, opening_areas_mm2.
Extra explanatory fields are permitted. This is an internal test-tool contract.
Neither generator nor oracle is imported here. The only reused geometry helper
is ecad_diff._read_polyset, as required for binary importer readback.

Breaks caught: shifted/equal-area geometry, lost pads, winding/containment,
overlapping polygons/windows, stack/thickness drift, incorrect truth facts,
nondeterminism, rounded coverage, swallowed validation and importer failures.
"""
import argparse
import copy
import hashlib
import importlib.util
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
import xml.etree.ElementTree as ET


AREAS = ([10, 10], [50, 50], [100.32, 100, 100, 100], [175] * 4,
         [100, 200, 40, 200, 200, 40, 200, 100],
         [120, 400, 700, 800, 400, 700, 800, 120])
CORE_TOTALS = [.870, .888, .706, .706, .878, .878]
TOTALS = [.870, .888, .726, .746, .898, .918]
OPTIONS = None


def close(actual, expected, *, absolute=0, relative=1e-12):
    assert math.isfinite(float(actual)), f'nonfinite value: {actual}'
    assert math.isclose(actual, expected, abs_tol=absolute, rel_tol=relative), (
        f'{actual!r} != {expected!r}, abs={absolute}, rel={relative}')


def area(ring):
    return math.fsum(a[0] * b[1] - a[1] * b[0]
                     for a, b in zip(ring, ring[1:] + ring[:1])) / 2


def perimeter(ring):
    return math.fsum(math.dist(a, b) for a, b in zip(ring, ring[1:] + ring[:1]))


def canonical(ring, positive=True):
    points = list(ring)
    if (area(points) > 0) != positive:
        points.reverse()
    start = min(range(len(points)), key=points.__getitem__)
    return points[start:] + points[:start]


def box(ring):
    return (min(x for x, y in ring), min(y for x, y in ring),
            max(x for x, y in ring), max(y for x, y in ring))


def inside(point, ring):
    """Ray crossing, with boundary excluded (all probes avoid boundaries)."""
    x, y = point
    x0, y0, x1, y1 = box(ring)
    if not (x0 < x < x1 and y0 < y < y1):
        return False
    hit = False
    for a, b in zip(ring, ring[1:] + ring[:1]):
        if (a[1] > y) != (b[1] > y):
            if x < a[0] + (b[0] - a[0]) * (y - a[1]) / (b[1] - a[1]):
                hit = not hit
    return hit


def intervals(ring, y):
    xs = sorted(a[0] + (y - a[1]) * (b[0] - a[0]) / (b[1] - a[1])
                for a, b in zip(ring, ring[1:] + ring[:1])
                if (a[1] > y) != (b[1] > y))
    assert len(xs) % 2 == 0, 'odd scanline intersection count'
    return list(zip(xs[::2], xs[1::2]))


def overlap(a, b):
    """Exact positive-area overlap for orthogonal rings, independent of sampling."""
    ys = sorted({p[1] for p in a + b})
    return any(min(v, z) > max(u, w)
               for lo, hi in zip(ys, ys[1:])
               for u, v in intervals(a, (lo + hi) / 2)
               for w, z in intervals(b, (lo + hi) / 2))


def boundaries_touch(a, b):
    for p, q in zip(a, a[1:] + a[:1]):
        for r, s in zip(b, b[1:] + b[:1]):
            if (max(min(p[0], q[0]), min(r[0], s[0])) <=
                    min(max(p[0], q[0]), max(r[0], s[0])) and
                    max(min(p[1], q[1]), min(r[1], s[1])) <=
                    min(max(p[1], q[1]), max(r[1], s[1]))):
                return True
    return False


def validate_rings(shapes, length, width):
    outers = [outer for outer, holes in shapes]
    for outer, holes in shapes:
        assert area(outer) > 0, 'outer must be counterclockwise'
        for ring in [outer] + holes:
            assert len(ring) >= 4 and len(set(ring)) == len(ring), 'invalid vertices'
            for a, b in zip(ring, ring[1:] + ring[:1]):
                assert all(math.isfinite(v) for v in a), 'nonfinite coordinate'
                assert 0 <= a[0] <= length and 0 <= a[1] <= width, 'outside board'
                assert (a[0] == b[0]) != (a[1] == b[1]), 'nonorthogonal/zero edge'
            # An orthogonal simple ring has disjoint interiors on a generic scanline.
            # Check nonadjacent segment intersections, including self-touching corners.
            edges = list(zip(ring, ring[1:] + ring[:1]))
            for i, (a, b) in enumerate(edges):
                for j in range(i + 2, len(edges)):
                    if i == 0 and j == len(edges) - 1:
                        continue
                    c, d = edges[j]
                    if a[0] == b[0] and c[1] == d[1]:
                        assert not (min(c[0], d[0]) <= a[0] <= max(c[0], d[0]) and
                                    min(a[1], b[1]) <= c[1] <= max(a[1], b[1])), 'self intersection'
                    elif a[1] == b[1] and c[0] == d[0]:
                        assert not (min(a[0], b[0]) <= c[0] <= max(a[0], b[0]) and
                                    min(c[1], d[1]) <= a[1] <= max(c[1], d[1])), 'self intersection'
        for hole in holes:
            assert area(hole) < 0, 'hole must be clockwise'
            assert all(inside(p, outer) for p in hole), 'hole outside/touching exterior'
            assert not boundaries_touch(hole, outer), 'hole boundary touches/crosses exterior'
            assert all(0 < x < length and 0 < y < width for x, y in hole), 'edge hole'
        for i, hole in enumerate(holes):
            for other in holes[i + 1:]:
                assert not overlap(hole, other), 'overlapping holes'
                assert not boundaries_touch(hole, other), 'touching holes'
    for i, outer in enumerate(outers):
        for other in outers[i + 1:]:
            assert not overlap(outer, other), 'overlapping/duplicate outer polygons'


def ring_points(element):
    result = [(float(e.attrib['x']), float(e.attrib['y'])) for e in element
              if e.tag in ('PolyBegin', 'PolyStepSegment')]
    if result and result[-1] == result[0]:
        result.pop()
    assert len(result) >= 3, 'missing polygon coordinates'
    return result


def parse_xml(data):
    root = ET.fromstring(data)
    for e in root.iter():
        e.tag = e.tag.split('}')[-1]
    assert any(e.get('units', '').upper() in ('MM', 'MILLIMETER', 'MILLIMETERS')
               for e in root.iter()), 'XML must declare millimetres'
    defs = list(root.iter('Layer'))
    assert len({e.get('name') for e in defs}) == len(defs), 'duplicate layer definition'
    defs = {e.get('name'): e.get('layerFunction', '').upper() for e in defs}
    kinds = {'SIGNAL': 'copper', 'CONDUCTOR': 'copper', 'PLANE': 'copper',
             'DIELECTRIC': 'dielectric', 'DIELPREG': 'dielectric', 'SOLDERMASK': 'mask'}
    stack = []
    for e in root.iter('StackupLayer'):
        name = e.attrib['layerOrGroupRef']
        stack.append(dict(name=name, kind=kinds[defs[name]],
                          thickness_mm=float(e.attrib['thickness']), material=e.get('matDes')))
    assert len({s['name'] for s in stack}) == len(stack), 'duplicate stack layer'
    profiles = root.findall('.//Profile/Polygon')
    assert len(profiles) == 1, 'one board profile required'
    shapes = {s['name']: [] for s in stack}
    for feature in root.iter('LayerFeature'):
        name = feature.attrib['layerRef']
        assert name in shapes, f'undeclared feature layer {name}'
        parents = {c: p for p in feature.iter() for c in p}
        for poly in feature.iter('Polygon'):
            p = parents.get(poly)
            nested = False
            while p is not None and p is not feature:
                nested |= p.tag in ('Polygon', 'Cutout')
                p = parents.get(p)
            if nested:
                continue
            holes = []
            for hole in poly.iter('Cutout'):
                child = hole.find('Polygon')
                holes.append(ring_points(child if child is not None else hole))
            shapes[name].append((ring_points(poly), holes))
    return root, ring_points(profiles[0]), stack, shapes


def occupied_rule(board, layer, x, y):
    """Cell/point membership from parameters; no ring construction or shoelace."""
    pattern = layer['pattern']
    kind = pattern['kind']
    occupied = kind == 'full'
    if kind == 'strips':
        coordinate = x if pattern['axis'] == 'x' else y
        occupied = any(a < coordinate < b for a, b in pattern['ranges_mm'])
    elif kind == 'checkerboard':
        occupied = (int(x) + int(y)) % 2 == pattern['parity']
    elif kind == 'perforated':
        size = pattern['hole_size_mm']
        occupied = not any(a < x < a + size and b < y < b + size
                           for a in pattern['hole_x_mm'] for b in pattern['hole_y_mm'])
    for pad in pattern.get('pads', []):
        occupied |= (pad['x_mm'] < x < pad['x_mm'] + pad['size_mm'] and
                     pad['y_mm'] < y < pad['y_mm'] + pad['size_mm'])
    return occupied and not any(w['x_mm'] < x < w['x_mm'] + w['width_mm'] and
                                w['y_mm'] < y < w['y_mm'] + w['height_mm']
                                for w in layer.get('openings', []))


def occupancy(board, layer, shapes, scale=1):
    # Bounding boxes cache keeps the SB3 0.1 mm independent cross-check inexpensive.
    prepared = [(box(o), o, hs) for o, hs in shapes]
    actual, expected = set(), set()
    for i in range(round(board['length_mm'] * scale)):
        for j in range(round(board['width_mm'] * scale)):
            point = ((i + .5) / scale, (j + .5) / scale)
            x, y = point
            if any(b[0] < x < b[2] and b[1] < y < b[3] and inside(point, o)
                   and not any(inside(point, h) for h in hs) for b, o, hs in prepared):
                actual.add((i, j))
            if occupied_rule(board, layer, x, y):
                expected.add((i, j))
    assert actual == expected, (f"{board['id']}/{layer['name']}: occupied cells differ; "
                                f'missing={sorted(expected-actual)[:8]}, extra={sorted(actual-expected)[:8]}')
    return len(actual) / scale**2


def parameter_area(board, layer):
    count = sum(occupied_rule(board, layer, i + .5, j + .5)
                for i in range(board['length_mm']) for j in range(board['width_mm']))
    # Pad centres can occupy a previously white integer cell; replace that centre
    # contribution with the exact primitive pad area, without shoelace expansion.
    for pad in layer['pattern'].get('pads', []):
        i, j = int(pad['x_mm']), int(pad['y_mm'])
        without = copy.deepcopy(layer)
        without['pattern'].pop('pads', None)
        count -= int(occupied_rule(board, layer, i + .5, j + .5) and
                     not occupied_rule(board, without, i + .5, j + .5))
        count += pad['size_mm'] ** 2
    return count


def check_facts(board, facts):
    assert facts['board_id'] == board['id']
    assert facts['symmetric'] is board['symmetric']
    assert len(facts['layers']) == len(board['layers'])
    for layer, fact in zip(board['layers'], facts['layers']):
        assert (fact['name'], fact['kind']) == (layer['name'], layer['kind'])
        a = parameter_area(board, layer)
        close(fact['area_mm2'], a, absolute=1e-9, relative=0)
        close(fact['coverage'], a / (board['length_mm'] * board['width_mm']))
        close(fact['thickness_mm'], layer['thickness_mm'])
        close(fact['volume_mm3'], a * layer['thickness_mm'])
        windows = layer.get('openings', [])
        assert len(fact['opening_areas_mm2']) == len(windows)
        for actual, window in zip(fact['opening_areas_mm2'], windows):
            close(actual, window['width_mm'] * window['height_mm'])
    close(facts['copper_core_thickness_mm'], math.fsum(
        l['thickness_mm'] for l in board['layers'] if l['kind'] != 'mask'))
    close(facts['total_thickness_mm'], math.fsum(l['thickness_mm'] for l in board['layers']))


def check_xml(board, data, facts):
    root, profile, stack, shapes = parse_xml(data)
    length, width = board['length_mm'], board['width_mm']
    frame = [(0, 0), (length, 0), (length, width), (0, width)]
    assert len(profile) == 4 and area(profile) > 0, 'invalid board frame'
    for a, b in zip(canonical(profile), frame):
        for x, y in zip(a, b):
            close(x, y, absolute=1e-12, relative=0)
    assert len(stack) == len(board['layers'])
    core = []
    for actual, layer, fact in zip(stack, board['layers'], facts['layers']):
        assert (actual['name'], actual['kind']) == (layer['name'], layer['kind']), 'stack order/kind'
        close(actual['thickness_mm'], layer['thickness_mm'])
        if layer['kind'] != 'mask':
            assert actual['material'] == layer['material'], 'matDes must reuse COPPER/FR4'
            core.append((actual, shapes[layer['name']]))
        if layer['kind'] == 'dielectric':
            continue
        rings = shapes[layer['name']]
        validate_rings(rings, length, width)
        measured = math.fsum(area(o) + math.fsum(area(h) for h in hs) for o, hs in rings)
        close(measured, fact['area_mm2'], absolute=1e-9, relative=0)
        close(measured / (length * width), fact['coverage'])
        if layer['kind'] == 'copper':
            close(measured / (length * width), layer['target_coverage'])
        counted = occupancy(board, layer, rings)
        if layer['pattern'].get('pads'):
            pads = layer['pattern']['pads']
            for pad in pads:
                x, y, size = pad['x_mm'], pad['y_mm'], pad['size_mm']
                expected = [(x, y), (x + size, y), (x + size, y + size), (x, y + size)]
                candidates = [o for o, hs in rings if math.isclose(area(o), size**2, abs_tol=1e-12)]
                assert any(len(o) == 4 and all(math.dist(a, b) <= 1e-12
                           for a, b in zip(canonical(o), expected)) for o in candidates), 'moved/missing pad'
            close(occupancy(board, layer, rings, scale=10), measured, absolute=1e-9, relative=0)
        else:
            assert all(float(v).is_integer() for o, hs in rings for ring in [o] + hs
                       for point in ring for v in point), 'off-grid vertex'
            assert counted == measured, 'integer-grid area must match exactly'
        if layer['pattern']['kind'] == 'perforated':
            p = layer['pattern']
            notches = sum(y == 0 for y in p['hole_y_mm']) * len(p['hole_x_mm'])
            expected_holes = len(p['hole_x_mm']) * len(p['hole_y_mm']) - notches
            assert len(rings) == 1 and len(rings[0][1]) == expected_holes, 'interior hole count'
            # Each bottom notch contributes precisely two vertical sides and a top edge.
            o = rings[0][0]
            notch_sides = sum(a[0] == b[0] and {a[1], b[1]} == {0, p['hole_size_mm']}
                              for a, b in zip(o, o[1:] + o[:1]))
            assert notch_sides == 2 * notches, 'boundary notches must belong to exterior'
        if layer['kind'] == 'mask':
            holes = [h for o, hs in rings for h in hs]
            windows = layer['openings']
            assert len(rings) == 1 and len(holes) == len(windows), 'opening face/count'
            actual_boxes = sorted(box(h) for h in holes)
            expected_boxes = sorted((w['x_mm'], w['y_mm'], w['x_mm'] + w['width_mm'],
                                     w['y_mm'] + w['height_mm']) for w in windows)
            for a, b in zip(actual_boxes, expected_boxes):
                for x, y in zip(a, b):
                    close(x, y, absolute=1e-12, relative=0)
            for h in holes:
                assert len(h) == 4, 'opening must be a square'
                close(-area(h), 1, absolute=1e-12, relative=0)
    def signature(shapes):
        return sorted((canonical(o), sorted(canonical(h, False) for h in hs)) for o, hs in shapes)
    symmetric = all(a['kind'] == b['kind'] and
                    math.isclose(a['thickness_mm'], b['thickness_mm'], rel_tol=1e-12) and
                    signature(sa) == signature(sb)
                    for (a, sa), (b, sb) in zip(core, reversed(core)))
    assert symmetric is board['symmetric'], 'actual XML copper/core symmetry'
    close(math.fsum(a['thickness_mm'] for a, s in core), facts['copper_core_thickness_mm'])
    close(math.fsum(a['thickness_mm'] for a in stack), facts['total_thickness_mm'])
    return root


def run(command, *, diagnostic=False, rss=False):
    """No shell; each child has an independent wait4 rusage record on POSIX."""
    start = time.monotonic()
    print('command: ' + ' '.join(map(str, command)), flush=True)
    with tempfile.TemporaryFile() as out, tempfile.TemporaryFile() as err:
        process = subprocess.Popen(list(map(str, command)), stdout=out, stderr=err)
        usage = None
        try:
            if rss and hasattr(os, 'wait4'):
                deadline = start + 30
                while True:
                    pid, status, usage = os.wait4(process.pid, os.WNOHANG)
                    if pid:
                        process.returncode = os.waitstatus_to_exitcode(status)
                        break
                    if time.monotonic() >= deadline:
                        raise subprocess.TimeoutExpired(command, 30)
                    time.sleep(.01)
            else:
                process.wait(timeout=30)
        except subprocess.TimeoutExpired as exc:
            process.kill()
            process.wait()
            raise AssertionError(f'subprocess timed out: {command}') from exc
        out.seek(0)
        err.seek(0)
        stdout, stderr = out.read().decode(), err.read().decode()
    elapsed = time.monotonic() - start
    peak = None if usage is None else usage.ru_maxrss * (1 if sys.platform == 'darwin' else 1024)
    print(f'exit={process.returncode} wall_s={elapsed:.6f} peak_rss_bytes={peak}', flush=True)
    if stdout:
        print(stdout, end='' if stdout.endswith('\n') else '\n', flush=True)
    if stderr:
        print(stderr, end='' if stderr.endswith('\n') else '\n', flush=True)
    assert process.returncode != 77 and process.returncode >= 0, 'forbidden exit 77 or signal'
    if not diagnostic:
        assert process.returncode == 0, f'command failed ({process.returncode}): {stderr}'
    return process.returncode, stdout, stderr


class Acceptance(unittest.TestCase):
    def setUp(self):
        self.source = Path(OPTIONS.source)
        self.params = Path(OPTIONS.params)
        self.generator = self.source / 'tools/samples/synth_board/gen_synth_board.py'
        self.oracle = self.source / 'tools/vv/synth_board_oracle.py'

    def boards(self):
        self.assertTrue(self.params.is_file(), 'missing prescribed boards.json parameter fixture')
        data = json.loads(self.params.read_text())
        self.assertEqual(data['units'], 'mm')
        return data['boards']

    def generate(self, board, out, params=None):
        self.assertTrue(self.generator.is_file(), 'missing feature: gen_synth_board.py CLI')
        start = time.monotonic()
        run([sys.executable, self.generator, '--params', params or self.params,
             '--board', board['id'], '--out', out])
        xml = Path(out) / (board['id'] + '.xml')
        truth = Path(out) / (board['id'] + '.truth.json')
        self.assertTrue(xml.is_file() and truth.is_file(), 'generator must emit XML and truth JSON')
        print(f"generate {board['id']}: wall_s={time.monotonic()-start:.6f} xml_bytes={xml.stat().st_size}", flush=True)
        return xml.read_bytes(), json.loads(truth.read_text())

    def reference(self, board):
        self.assertTrue(self.oracle.is_file(), 'missing feature: parameter-only synth_board_oracle.py CLI')
        _, stdout, _ = run([sys.executable, self.oracle, '--params', self.params,
                            '--board', board['id'], '--json'])
        result = json.loads(stdout)
        check_facts(board, result)
        return result

    def test_geometry(self):
        # Analytic checker probes run even during the red phase. In particular,
        # centre sampling cannot detect the thin overlap in the second probe.
        square = [(0, 0), (4, 0), (4, 4), (0, 4)]
        hole = [(1, 1), (1, 2), (2, 2), (2, 1)]
        validate_rings([(square, [hole])], 4, 4)
        self.assertTrue(inside((.5, .5), square))
        self.assertFalse(inside((4.5, .5), square))
        self.assertTrue(overlap(square, [(3.99, 1), (5, 1), (5, 2), (3.99, 2)]))
        self.assertFalse(overlap(square, [(4, 0), (5, 0), (5, 1), (4, 1)]))
        for corrupt in ([(square, []), (square, [])], [(square, [hole[::-1]])],
                        [(square, [[(0, 1), (0, 2), (1, 2), (1, 1)]])]):
            with self.assertRaises(AssertionError):
                validate_rings(corrupt, 4, 4)
        hashes = []
        for board in self.boards():
            with self.subTest(board=board['id']), tempfile.TemporaryDirectory() as a, tempfile.TemporaryDirectory() as b:
                data, truth = self.generate(board, a)
                reference = self.reference(board)
                check_facts(board, truth)
                # Both documents must agree on every required geometric fact.
                for key in ('copper_core_thickness_mm', 'total_thickness_mm'):
                    close(truth[key], reference[key])
                for t, r in zip(truth['layers'], reference['layers']):
                    for key in ('area_mm2', 'coverage', 'volume_mm3', 'thickness_mm'):
                        close(t[key], r[key], absolute=1e-9 if key == 'area_mm2' else 0)
                root = check_xml(board, data, reference)
                again, truth_again = self.generate(board, b)
                self.assertEqual(data, again, 'XML bytes must be deterministic')
                self.assertEqual(truth, truth_again, 'truth facts must be deterministic')
                digest = hashlib.sha256(data).hexdigest()
                self.assertNotIn(digest, hashes, 'different boards must have distinct XML hashes')
                hashes.append(digest)
                self.reject_mutations(board, root, reference)
        self.assertEqual(len(hashes), len(self.boards()))
        self.assertTrue(self.generator.is_file(), 'missing feature: generator --list')
        _, output, _ = run([sys.executable, self.generator, '--params', self.params, '--list'])
        self.assertEqual(output.splitlines(), [b['id'] for b in self.boards()])

    def reject_mutations(self, board, root, reference):
        """Prove equal-area corruption cannot escape the geometry checker."""
        mutations = []
        def add(name, edit):
            changed = copy.deepcopy(root)
            edit(changed)
            mutations.append((name, changed))
        def translate(r):
            for e in r.findall('.//LayerFeature//PolyBegin') + r.findall('.//LayerFeature//PolyStepSegment'):
                e.set('x', str(float(e.get('x')) + .125))
        add('translated features', translate)
        def duplicate(r):
            parent = r.find('.//LayerFeature/Set')
            parent.append(copy.deepcopy(parent.find('Polygon')))
        add('duplicate outer', duplicate)
        def thickness(r):
            e = r.find('.//StackupLayer')
            e.set('thickness', str(float(e.get('thickness')) + .001))
        add('changed thickness', thickness)
        if root.find('.//Cutout') is not None:
            def reverse_hole(r):
                h = r.find('.//Cutout')
                p = h.find('Polygon')
                if p is None:
                    p = h
                coordinates = ring_points(p)[::-1]
                for e in list(p):
                    if e.tag in ('PolyBegin', 'PolyStepSegment'):
                        p.remove(e)
                for i, (x, y) in enumerate(coordinates):
                    ET.SubElement(p, 'PolyBegin' if i == 0 else 'PolyStepSegment', x=str(x), y=str(y))
            add('reversed hole', reverse_hole)
        if any(l['kind'] == 'mask' for l in board['layers']):
            def move_window(r):
                h = next(f.find('.//Cutout') for f in r.iter('LayerFeature')
                         if f.get('layerRef') == 'F.Mask')
                for e in h.iter():
                    if 'x' in e.attrib:
                        e.set('x', str(float(e.get('x')) + .1))
            add('moved window', move_window)
        if board['id'] == 'SB3':
            def move_pad(r):
                f = next(f for f in r.iter('LayerFeature') if f.get('layerRef') == 'F.Cu')
                p = next(p for p in f.iter('Polygon') if math.isclose(area(ring_points(p)), .16, abs_tol=1e-12))
                for e in p:
                    if 'x' in e.attrib:
                        e.set('x', str(float(e.get('x')) + .01))
            add('moved pad inside same coarse cell', move_pad)
        for name, changed in mutations:
            with self.subTest(mutation=name):
                with self.assertRaises(AssertionError, msg=f'checker accepted {name}'):
                    check_xml(board, ET.tostring(changed), reference)

    def test_params_table(self):
        boards = self.boards()
        self.assertGreaterEqual(len(boards), 6)
        self.assertEqual(len({b['id'] for b in boards}), len(boards))
        self.assertTrue({2, 4, 8} <= {sum(l['kind'] == 'copper' for l in b['layers']) for b in boards})
        coverages = [l['target_coverage'] for b in boards for l in b['layers'] if l['kind'] == 'copper']
        self.assertTrue(any(c <= .25 for c in coverages))
        self.assertTrue(any(.4 <= c <= .6 for c in coverages))
        self.assertTrue(any(c >= .8 for c in coverages))
        windowed = sum(any(l.get('openings') for l in b['layers']) for b in boards)
        self.assertGreaterEqual(windowed, 3)
        self.assertGreaterEqual(len(boards) - windowed, 2)
        sizes = [b['length_mm'] * b['width_mm'] for b in boards]
        self.assertGreaterEqual(max(sizes) / min(sizes), 16)
        for i, board_id in enumerate(('SB1', 'SB2', 'SB3', 'SB4', 'SB5', 'SB6')):
            with self.subTest(board=board_id):
                b = next(b for b in boards if b['id'] == board_id)
                cu = [l for l in b['layers'] if l['kind'] == 'copper']
                cores = [l for l in b['layers'] if l['kind'] == 'dielectric']
                self.assertEqual(len(cu), (2, 2, 4, 4, 8, 8)[i])
                self.assertEqual(len(cores), len(cu) - 1)
                self.assertEqual((b['length_mm'], b['width_mm']), ((10, 5), (10, 5), (20, 10), (20, 10), (20, 10), (40, 20))[i])
                self.assertIs(b['symmetric'], i in (0, 3, 4))
                for k, (layer, a) in enumerate(zip(cu, AREAS[i])):
                    close(parameter_area(b, layer), a, absolute=1e-9, relative=0)
                    close(layer['target_coverage'], a / sizes[boards.index(b)])
                    thickness = ((.070 if k == 0 else .018) if i == 1 else
                                 .035 if k in (0, len(cu) - 1) else .018)
                    close(layer['thickness_mm'], thickness)
                    self.assertEqual(layer['material'], 'COPPER')
                for layer in cores:
                    close(layer['thickness_mm'], .8 if i < 2 else .2 if i < 4 else .1)
                    self.assertEqual(layer['material'], 'FR4')
                close(math.fsum(l['thickness_mm'] for l in cu + cores), CORE_TOTALS[i])
                close(math.fsum(l['thickness_mm'] for l in b['layers']), TOTALS[i])
                for face, want in zip(('F', 'B'), ((0, 0), (0, 0), (4, 0), (4, 4), (4, 0), (16, 16))[i]):
                    masks = [l for l in b['layers'] if l['name'] == face + '.Mask']
                    self.assertEqual(len(masks), int(want > 0))
                    if masks:
                        self.assertEqual(len(masks[0]['openings']), want)
                        close(masks[0]['thickness_mm'], .02)
                        expected = ([(3 + 9*x, 2 + 5*y) for x in range(4) for y in range(4)]
                                    if i == 5 else [(2 + 4*x, 4) for x in range(4)])
                        self.assertEqual([(w['x_mm'], w['y_mm']) for w in masks[0]['openings']], expected)
                        for w in masks[0]['openings']:
                            close(w['width_mm'], 1)
                            close(w['height_mm'], 1)
                # Masks belong outside the copper/core stack; names and order are fixed.
                sequence = [v for k in range(len(cu)) for v in
                            ([('F.Cu' if k == 0 else 'B.Cu' if k == len(cu)-1 else f'In{k}.Cu')]
                             + ([f'Core{k+1}'] if k < len(cu)-1 else []))]
                if i in (2, 3, 4, 5):
                    sequence.insert(0, 'F.Mask')
                if i in (3, 5):
                    sequence.append('B.Mask')
                self.assertEqual([l['name'] for l in b['layers']], sequence)

    def test_errors(self):
        self.assertTrue(self.generator.is_file(), 'missing feature: generator input-validation CLI')
        base = json.loads(self.params.read_text())
        cases = []
        def add(name, edit, reason, board='SB1'):
            document = copy.deepcopy(base)
            edit(document)
            cases.append((name, document, board, reason))
        add('empty table', lambda d: d.update(boards=[]), 'boards must be nonempty')
        add('missing field', lambda d: d['boards'][0].pop('length_mm'), 'SB1: missing length_mm')
        add('missing layer field', lambda d: d['boards'][0]['layers'][0].pop('pattern'),
            'SB1/F.Cu: missing pattern')
        add('unknown ID', lambda d: None, 'unknown board: ABSENT', board='ABSENT')
        add('case-sensitive ID', lambda d: None, 'unknown board: sb1', board='sb1')
        add('unsupported count', lambda d: d['boards'][0]['layers'].append(copy.deepcopy(d['boards'][0]['layers'][0])),
            'SB1: copper layer count must be 2, 4, or 8')
        # The unsupported-count case uses a unique layer name so it cannot fail
        # merely on duplicate-name validation.
        cases[-1][1]['boards'][0]['layers'][-1]['name'] = 'Extra.Cu'
        for value in (-.1, 1.1):
            add(f'coverage {value}', lambda d, v=value: d['boards'][0]['layers'][0].update(target_coverage=v),
                'SB1/F.Cu: target_coverage must be finite and in [0,1]')
        for field in ('length_mm', 'width_mm'):
            for value in (0, -1, float('nan'), float('inf')):
                add(f'{field} {value}', lambda d, f=field, v=value: d['boards'][0].update({f: v}),
                    f'SB1: {field} must be finite and positive')
        add('nonfinite coverage', lambda d: d['boards'][0]['layers'][0].update(target_coverage=float('nan')),
            'SB1/F.Cu: target_coverage must be finite and in [0,1]')
        add('nonfinite thickness', lambda d: d['boards'][0]['layers'][0].update(thickness_mm=float('inf')),
            'SB1/F.Cu: thickness_mm must be finite and positive')
        add('nonpositive thickness', lambda d: d['boards'][0]['layers'][0].update(thickness_mm=0),
            'SB1/F.Cu: thickness_mm must be finite and positive')
        add('outside opening', lambda d: d['boards'][2]['layers'][0]['openings'][0].update(x_mm=20),
            'SB3/F.Mask: opening outside board', board='SB3')
        add('duplicate ID', lambda d: d['boards'].append(copy.deepcopy(d['boards'][0])), 'duplicate board ID: SB1')
        add('duplicate layer', lambda d: d['boards'][0]['layers'][2].update(name='F.Cu'), 'SB1: duplicate layer name: F.Cu')
        add('unattainable coverage', lambda d: d['boards'][0]['layers'][0].update(target_coverage=.201),
            'SB1/F.Cu: target coverage is not attainable on grid')
        for name, document, board, reason in cases:
            with self.subTest(case=name), tempfile.TemporaryDirectory() as directory:
                p = Path(directory) / 'params.json'
                p.write_text(json.dumps(document))
                self.reject_params(p, board, reason, Path(directory) / 'out')
        for name, contents, reason in [('missing file', None, 'parameters not found'),
                                       ('empty file', '', 'invalid parameter JSON'),
                                       ('malformed JSON', '{', 'invalid parameter JSON')]:
            with self.subTest(case=name), tempfile.TemporaryDirectory() as directory:
                p = Path(directory) / 'params.json'
                if contents is not None:
                    p.write_text(contents)
                self.reject_params(p, 'SB1', reason, Path(directory) / 'out')

    def reject_params(self, params, board, reason, out):
        for attempt in range(2):
            code, stdout, stderr = run([sys.executable, self.generator, '--params', params,
                                       '--board', board, '--out', out], diagnostic=True)
            self.assertEqual(code, 2)
            self.assertEqual(stdout, '')
            self.assertEqual(stderr, f'gen_synth_board: {reason}\n')
            self.assertFalse(out.exists() and any(out.iterdir()), 'validation failure left output artifacts')

    def test_import_readback(self):
        self.assertTrue(OPTIONS.importer and Path(OPTIONS.importer).is_file(), 'missing chipcae-import: must fail')
        self.assertTrue(OPTIONS.material_map and Path(OPTIONS.material_map).is_file(), 'missing existing material map')
        spec = importlib.util.spec_from_file_location('ecad_diff', self.source / 'tools/vv/ecad_diff.py')
        decoder = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(decoder)
        for board in self.boards():
            with self.subTest(board=board['id']), tempfile.TemporaryDirectory() as directory:
                out = Path(directory)
                self.generate(board, out)
                stack, polyset, report = [out / name for name in ('stack.json', 'board.polyset', 'defects.json')]
                code, _, _ = run([OPTIONS.importer, out / (board['id'] + '.xml'), '-o', stack,
                                  '--polyset', polyset, '--report', report,
                                  '--material-map', OPTIONS.material_map], diagnostic=True, rss=True)
                print(f"import {board['id']}: ordinary_exit={code}", flush=True)
                if board['id'] not in ('SB1', 'SB2'):
                    continue  # Diagnostic only; run() already rejects 77, signals, and timeouts.
                self.assertEqual(code, 0, f"{board['id']} unwindowed import must succeed")
                reference = self.reference(board)
                actual = json.loads(stack.read_text())
                self.assertEqual(actual['unit'], 'm')
                self.assertEqual(len(actual['layers']), len(reference['layers']))
                for a, r in zip(actual['layers'], reference['layers']):
                    self.assertEqual(a['name'], r['name'])
                    close(a['thickness'], r['thickness_mm'] * .001)
                decoded = decoder._read_polyset(polyset.read_bytes())
                copper = [l for l in board['layers'] if l['kind'] == 'copper']
                self.assertTrue({l['name'] for l in copper} <= decoded.keys())
                for layer in copper:
                    rings = decoded[layer['name']]
                    self.assertEqual(len(rings), 1, 'SB1/SB2 each have one outer and no holes')
                    # Expected vertices come from parameters, never generated XML/truth.
                    lo, hi = layer['pattern'].get('ranges_mm', [[0, board['width_mm']]])[0]
                    expected = [(0, lo * .001), (board['length_mm'] * .001, lo * .001),
                                (board['length_mm'] * .001, hi * .001), (0, hi * .001)]
                    got = canonical(rings[0])
                    self.assertEqual(len(got), len(expected))
                    for a, b in zip(got, expected):
                        self.assertLessEqual(math.dist(a, b), decoder.DEFAULT_DELTA_M)
                    self.assertLessEqual(abs(area(got) - area(expected)),
                                         decoder.DEFAULT_DELTA_M * max(perimeter(got), perimeter(expected)))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('case', choices=('geometry', 'params_table', 'errors', 'import_readback'))
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--params', type=Path, required=True)
    parser.add_argument('--importer', type=Path)
    parser.add_argument('--material-map', type=Path)
    OPTIONS = parser.parse_args()
    suite = unittest.TestSuite([Acceptance('test_' + OPTIONS.case)])
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    sys.exit(0 if result.wasSuccessful() else 1)
