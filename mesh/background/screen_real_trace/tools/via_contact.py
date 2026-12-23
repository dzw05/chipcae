"""Physical annulus/pad-union intersection, distinct from identity proof.

Lengths must be in one frame and unit. A plated barrel is represented by
its imported outer diameter and inward wall thickness, as in connections.py.
No plating thickness is inferred. Unsupported/missing inputs fail closed.
"""
import math
from copper_union import disk, union_area


def intersection(disks, clip):
    """Area of a union of disks intersected with a disk, by inclusion/exclusion."""
    return union_area(disks) + math.pi * clip[2]**2 - union_area([*disks, clip])


def contact(endpoint, section, layer, shared=False):
    errors = list(endpoint.get('errors', []))
    if shared:
        errors.append('endpoint shared by holes')
    if endpoint['layer'] != layer:
        errors.append('wrong endpoint layer')
    if endpoint['identity_status'] != 'PASS_IDENTITY_ONLY':
        errors.append('endpoint identity unverified')
    disks = []
    for primitive in endpoint['primitives']:
        if 'disk' not in primitive:
            raise ValueError('unsupported endpoint primitive')
        disks.append(disk(*primitive['disk']))
    if not disks:
        errors.append('no decoded endpoint copper')
    if section is None:
        errors.append('missing verified plated section')
        return dict(status='BLOCKED', errors=errors, contact_area=None)
    x, y = section['center_um']
    radius, wall = section['diameter_um']/2, section['wall_um']
    if not all(math.isfinite(v) for v in (x,y,radius,wall)) or not 0 < wall < radius:
        raise ValueError('invalid plated section')
    # Endpoint circles are in mm; connection section is in um.
    outer = (x/1000, y/1000, radius/1000)
    inner = (x/1000, y/1000, (radius-wall)/1000)
    active = [d for d in disks if math.hypot(d[0]-outer[0], d[1]-outer[1]) < outer[2]+d[2]
              and math.hypot(d[0]-inner[0], d[1]-inner[1])+d[2] > inner[2]]
    area = intersection(active, outer) - intersection(active, inner) if active else 0.
    if area <= 0:
        errors.append('no positive copper/barrel intersection')
    return dict(status='FAIL' if errors else 'PASS_ANALYTIC_CONTACT', errors=errors,
                contact_area=area, area_units='mm2', outer=outer, inner=inner,
                method='disk-union intersection outer minus inner; no record deduplication')
