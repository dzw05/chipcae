"""Read-only circle geometry audit. Equality here never certifies reader coverage.

LayerFeature Pad locations are reported in their source frame. Component transforms
are retained separately: applying them again would assume an unproved frame binding.
Unknown primitives and ambiguous/missing definitions fail closed.
"""
import argparse
from collections import Counter, defaultdict
from decimal import Decimal
import json
import math
from pathlib import Path
import xml.etree.ElementTree as ET

VERSION = 'padstack-instance-circles-v2'


def tag(node):
    return node.tag.rsplit('}', 1)[-1]


def child(node, name):
    return next((c for c in node if tag(c) == name), None)


def attrs(node):
    return dict(node.attrib) if node is not None else {}


def location(node):
    a = attrs(child(node, 'Location'))
    if set(a) != {'x', 'y'}:
        raise ValueError('missing or unknown Location fields')
    point = tuple(Decimal(a[k]) for k in ('x', 'y'))
    if not all(v.is_finite() for v in point):
        raise ValueError('nonfinite Location')
    return point


def instance_transform(node):
    transforms = [c for c in node if tag(c) == 'Xform']
    if len(transforms) > 1:
        raise ValueError('ambiguous transform')
    transform = attrs(transforms[0]) if transforms else {}
    if set(transform) - {'rotation', 'mirror', 'scaleFactor'}:
        raise ValueError('unknown transform fields')
    rotation = Decimal(transform.get('rotation', '0'))
    scale = Decimal(transform.get('scaleFactor', '1'))
    mirror = transform.get('mirror', 'false')
    # Match the reader's identity-scale contract; never certify an unscaled
    # comparison for a scaled instance. Circle sets tolerate rotation/mirror.
    if (not rotation.is_finite() or not scale.is_finite() or scale != 1
            or mirror not in {'false', 'true'}):
        raise ValueError('unsupported or invalid transform')
    return transform


def circle(ref, definitions):
    kind = {'StandardPrimitiveRef': 'EntryStandard', 'UserPrimitiveRef': 'EntryUser'}
    key = (kind.get(tag(ref)), ref.get('id'))
    entries = definitions.get(key, [])
    if len(entries) != 1:
        raise ValueError('missing or ambiguous primitive: ' + str(key))
    entry = entries[0]
    nodes = list(entry.iter())[1:]
    if any(tag(n) not in {'UserSpecial', 'Circle', 'LineDesc', 'FillDesc'} for n in nodes):
        raise ValueError('unknown primitive')
    circles = [n for n in nodes if tag(n) == 'Circle']
    if len(circles) != 1:
        raise ValueError('unknown or ambiguous circle')
    diameter = Decimal(circles[0].attrib['diameter'])
    fills = [n.get('fillProperty') for n in nodes if tag(n) == 'FillDesc']
    lines = [Decimal(n.attrib['lineWidth']) for n in nodes if tag(n) == 'LineDesc']
    if not diameter.is_finite() or diameter <= 0 or len(fills) > 1 or len(lines) > 1:
        raise ValueError('invalid circle')
    fill = fills[0] if fills else 'FILL'
    if fill not in {'FILL', 'HOLLOW'}:
        raise ValueError('unknown fill')
    if fill == 'FILL':
        return (diameter / 2, Decimal(0))
    if not lines or not lines[0].is_finite() or lines[0] < 0:
        raise ValueError('missing or invalid hollow stroke')
    return ((diameter + lines[0]) / 2, max(Decimal(0), (diameter - lines[0]) / 2))


def primitive(node):
    refs = [c for c in node if tag(c) in {'StandardPrimitiveRef', 'UserPrimitiveRef'}]
    if len(refs) != 1:
        raise ValueError('missing or ambiguous instance primitive')
    return refs[0]


def audit(source, output):
    root = ET.parse(source).getroot()
    ordinal = {n: i for i, n in enumerate(root.iter(), 1)}
    parent = {c: n for n in root.iter() for c in n}
    definitions = defaultdict(list)
    components = defaultdict(list)
    pads = defaultdict(list)
    for n in root.iter():
        if tag(n) in {'EntryStandard', 'EntryUser'}:
            definitions[(tag(n), n.get('id'))].append(n)
        if tag(n) == 'Component':
            components[n.get('refDes')].append(n)
        if tag(n) == 'Pad' and n.get('padstackDefRef'):
            p = parent.get(n)
            while p is not None and tag(p) != 'LayerFeature':
                p = parent.get(p)
            if p is not None:
                pads[(n.get('padstackDefRef'), p.get('layerRef'))].append(n)
    output.mkdir(parents=True, exist_ok=True)
    totals = Counter()
    with (output / 'padstack-definitions.jsonl').open('w') as defs, (output / 'padstack-instances.jsonl').open('w') as instances:
        for definition in (n for n in root.iter() if tag(n) == 'PadstackPadDef'):
            owner = parent[definition].get('name')
            layer = definition.get('layerRef')
            uses = pads[(owner, layer)]
            base = dict(xml_ordinal=ordinal[definition], padstack=owner, layer=layer,
                        definition_attributes=attrs(definition), location=attrs(child(definition, 'Location')),
                        xform=attrs(child(definition, 'Xform')), explicit_instances=len(uses))
            totals['definitions'] += 1
            try:
                radii = circle(primitive(definition), definitions)
                offset = location(definition)
                base['radii_source_units'] = list(map(str, radii))
            except (ValueError, KeyError) as e:
                radii = offset = None
                base['error'] = str(e)
            if not uses:
                totals['definitions_without_explicit_instances'] += 1
            defs.write(json.dumps(base) + '\n')
            for pad in uses:
                row = dict(base, pad_xml_ordinal=ordinal[pad], pad_location=attrs(child(pad, 'Location')),
                           pad_xform=attrs(child(pad, 'Xform')), pin_ref=attrs(child(pad, 'PinRef')),
                           net=parent[pad].get('net'), reader_coverage_verified=False)
                pin = child(pad, 'PinRef')
                bindings = components[pin.get('componentRef')] if pin is not None else []
                row['components'] = [dict(attributes=attrs(c), location=attrs(child(c, 'Location')),
                                          xform=attrs(child(c, 'Xform')), xml_ordinal=ordinal[c]) for c in bindings]
                row['frame_status'] = 'LAYERFEATURE_SOURCE_FRAME_COMPONENT_BINDING_UNVERIFIED'
                try:
                    if radii is None:
                        raise ValueError(base['error'])
                    actual = circle(primitive(pad), definitions)
                    center = location(pad)
                    instance_transform(pad)
                    # A circular primitive is invariant under rotation/mirror at zero offset.
                    # Nonzero offsets need an independently verified frame contract.
                    if offset != (Decimal(0), Decimal(0)) or attrs(child(definition, 'Xform')):
                        raise ValueError('definition offset or transform requires frame binding')
                    row['expected_center_source_units'] = list(map(str, center))
                    row['explicit_radii_source_units'] = list(map(str, actual))
                    row['geometry_relation'] = 'EQUAL_CIRCLE_SET' if actual == radii else 'DIFFERENT_CIRCLE_SET'
                    row['deduplicate_allowed'] = False
                    row['union_action'] = 'REQUIRES_READER_GEOMETRY_AND_NET_PROOF'
                    row['definition_area_source_units2'] = math.pi * float(radii[0] ** 2 - radii[1] ** 2)
                    row['explicit_area_source_units2'] = math.pi * float(actual[0] ** 2 - actual[1] ** 2)
                except (ValueError, KeyError) as e:
                    row['geometry_relation'] = 'BLOCKED'
                    row['error'] = str(e)
                totals[row['geometry_relation']] += 1
                totals['instances'] += 1
                instances.write(json.dumps(row) + '\n')
    result = dict(version=VERSION, counts=dict(totals), coverage_verified=False,
                  note='Diagnostic only; no copper is added or deduplicated; component frame and reader coverage require validation.')
    (output / 'padstack-summary.json').write_text(json.dumps(result, indent=2) + '\n')
    return result


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    p.add_argument('source', type=Path)
    p.add_argument('--out', '-o', required=True, type=Path)
    a = p.parse_args()
    print(json.dumps(audit(a.source, a.out)))
