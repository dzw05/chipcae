"""IPC drill inventory to #572 imported connections; no inferred plating defaults."""
import argparse
import collections
import hashlib
import json
import math
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def validate_contacts(data, endpoints):
    """Return deterministic per-via physical proofs or reject the whole inventory.

    Key: net, owned padstack, centre (mm rounded to 12 decimal places), layer.
    Duplicate holes/keys and missing or unused endpoints are errors, never merged.
    Coincident copper primitives are integrated as a union by contact().
    """
    from via_contact import contact
    def key(net, stack, xy):
        return (net, stack, *(round(v, 12) for v in xy))
    if len(data['connections']) != len(data['inventory']):
        raise ValueError('inventory length mismatch')
    index = collections.defaultdict(list)
    for e in endpoints:
        if not e['primitives']:
            raise ValueError('empty endpoint primitives')
        index[key(e['net'], e['padstack'], e['primitives'][0]['disk'][:2]) +
              (e['layer'],)].append(e)
    rows, seen, identities, used = [], set(), set(), set()
    original_holes = set()
    for c, i in zip(data['connections'], data['inventory']):
        if c['connection_id'] != i['connection_id'] or c['connection_id'] in identities:
            raise ValueError('ambiguous connection identity')
        identities.add(c['connection_id'])
        k = key(i['net'], i['padstack'], [v / 1000 for v in c['section']['center_um']])
        if k in seen or c['first'] == c['last']:
            raise ValueError('shared hole or invalid span')
        seen.add(k)
        row = dict(hole=c['connection_id'], net=i['net'], padstack=i['padstack'],
                   section=c['section'], endpoints=[])
        endpoint_hole = None
        for layer in (c['first'], c['last']):
            candidates = index[k + (layer,)]
            if len(candidates) != 1:
                raise ValueError('missing/ambiguous endpoint: ' + c['connection_id'] + '/' + layer)
            e = candidates[0]
            if endpoint_hole is None:
                endpoint_hole = e['hole_byte']
            elif endpoint_hole != e['hole_byte']:
                raise ValueError('endpoints belong to different holes: ' + c['connection_id'])
            owner_key = (e['hole_byte'], layer)
            if owner_key in used:
                raise ValueError('endpoint reused')
            used.add(owner_key)
            physical = contact(e, c['section'], layer)
            owner = dict(e, primitives=[p for p in e['primitives'] if p['hole_owner']])
            owned = contact(owner, c['section'], layer)
            if any(r['status'] != 'PASS_ANALYTIC_CONTACT' for r in (physical, owned)):
                raise ValueError('physical contact failed: ' + c['connection_id'] + '/' + layer)
            row['endpoints'].append(dict(e, physical=physical, owner_physical=owned))
        if endpoint_hole in original_holes:
            raise ValueError('original hole reused: ' + c['connection_id'])
        original_holes.add(endpoint_hole)
        rows.append(row)
    if len(used) != len(endpoints):
        raise ValueError('unmatched endpoints')
    return rows


def generate(layout, mapping, endpoints=None):
    root = ET.parse(layout).getroot()
    for node in root.iter():
        node.tag = node.tag.split('}')[-1]
    units = root.find('.//CadHeader').get('units')
    scale = {'MILLIMETER': 1000.0, 'MICRON': 1.0, 'INCH': 25400.0}.get(units)
    if scale is None:
        raise ValueError('unsupported CadHeader units')
    materials = json.loads(Path(mapping).read_text())
    spans = {}
    for layer in root.iter('Layer'):
        if layer.get('layerFunction') == 'DRILL':
            span = layer.find('Span')
            if span is None:
                raise ValueError('DRILL missing Span')
            spans[layer.get('name')] = (span.attrib['fromLayer'], span.attrib['toLayer'])
    pads = {p.attrib['name']: p for p in root.iter('PadStackDef')}
    connections, inventory, errors = [], [], []
    identities = set()
    hole_count = sum(1 for _ in root.iter('Hole'))
    for layer in root.iter('LayerFeature'):
        for group in layer.findall('Set'):
            for hole in group.findall('Hole'):
                ident = hole.get('name')
                try:
                    if not ident or ident in identities:
                        raise ValueError('missing or duplicate hole identity')
                    identities.add(ident)
                    first, last = spans[layer.attrib['layerRef']]
                    padname, net = group.attrib['geometry'], group.attrib['net']
                    if not net:
                        raise ValueError('missing net')
                    pad = pads[padname]
                    definition = pad.find('PadstackHoleDef')
                    if definition is None or hole.get('platingStatus') != 'VIA':
                        raise ValueError('missing plated padstack hole')
                    diameter = float(hole.attrib['diameter']) * scale
                    if not math.isclose(float(definition.attrib['diameter']) * scale, diameter,
                                        rel_tol=1e-12, abs_tol=1e-10):
                        raise ValueError('padstack diameter mismatch')
                    pad_layers = {p.attrib['layerRef'] for p in pad.findall('PadstackPadDef')}
                    if not {first, last} <= pad_layers:
                        raise ValueError('padstack missing endpoint')
                    # Numeric comparison avoids dependence on JSON exponent spelling.
                    matches = []
                    prefix = 'via_plating_thickness_m@' + first + '|' + last + '#'
                    for key, value in materials.items():
                        if key.startswith(prefix) and math.isclose(float(key[len(prefix):]),
                                diameter * 1e-6, rel_tol=1e-12, abs_tol=1e-18):
                            matches.append((key, float(value) * 1e6))
                    if len(matches) != 1:
                        raise ValueError('missing or ambiguous plating mapping')
                    key, wall = matches[0]
                    center = [float(hole.attrib[c]) * scale for c in ('x', 'y')]
                    if not all(math.isfinite(v) for v in [*center, diameter, wall]) or not 0 < wall < diameter / 2:
                        raise ValueError('invalid physical section')
                    metal = materials['copper']
                    connections.append(dict(connection_id=ident, feature='via', first=first,
                        last=last, metal=metal, ownership='imported', section=dict(
                            center_um=center, diameter_um=diameter, wall_um=wall)))
                    inventory.append(dict(connection_id=ident, net=net, padstack=padname,
                                          plating_key=key, first=first, last=last))
                except (KeyError, ValueError, TypeError) as error:
                    errors.append(dict(hole=ident, error=str(error)))
    if len(connections) + len(errors) != hole_count:
        errors.append(dict(error='Hole outside supported LayerFeature/Set structure'))
    if errors:
        raise ValueError(json.dumps(dict(hole_count=hole_count, missing=errors)))
    if not connections:
        raise ValueError('no drilled connections')
    commit = subprocess.check_output(['git', '-C', str(Path(__file__).resolve().parent),
                                      'rev-parse', 'HEAD'], text=True).strip()
    source = dict(tool='ipc2581-connections/1', commit=commit,
                  input_sha256=digest(layout), mapping_sha256=digest(mapping))
    result = dict(connections=connections, connection_source=json.dumps(source, sort_keys=True),
                inventory=inventory, hole_count=hole_count,
                by_span=dict(collections.Counter(c['first']+'->'+c['last'] for c in connections)),
                by_net=dict(collections.Counter(c['net'] for c in inventory)))

    if endpoints is not None:
        result['physical_contacts'] = validate_contacts(result, endpoints)
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('layout')
    parser.add_argument('mapping')
    parser.add_argument('output')
    parser.add_argument('--endpoints', help='JSONL endpoint copper; require physical contact proof')
    args = parser.parse_args()
    endpoints = None
    if args.endpoints:
        with open(args.endpoints) as stream:
            endpoints = [json.loads(line) for line in stream]
    result = generate(args.layout, args.mapping, endpoints)
    with open(args.output, 'x') as stream:
        json.dump(result, stream, indent=2, sort_keys=True)
        stream.write('\n')
