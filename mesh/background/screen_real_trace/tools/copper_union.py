"""Analytic disk union for endpoint copper; unsupported shapes fail closed.

Areas use layout length units squared. No polygon tessellation or record-key
 deduplication is used: exposed circle boundary arcs are integrated exactly.
"""
import math


def disk(x, y, radius):
    values = tuple(float(v) for v in (x, y, radius))
    if not all(math.isfinite(v) for v in values) or values[2] <= 0:
        raise ValueError('invalid disk')
    return values


def union_area(disks):
    """Union of arbitrary disks, including duplicates, containment and tangency.

    Coincident boundaries belong to the first geometry in input order. This
    tie-break only assigns boundary ownership; distinct overlapping disks are
    clipped by circle intersections, rather than deduplicated by source record.
    """
    shapes = [disk(*d) for d in disks]
    if not shapes:
        return 0.
    origin_x, origin_y, _ = shapes[0]
    shapes = [(x-origin_x, y-origin_y, r) for x, y, r in shapes]
    # A disk can overlap only disks in its own or adjacent spatial buckets.
    width = 2 * max(r for _, _, r in shapes)
    buckets = {}
    for j, (x, y, _) in enumerate(shapes):
        buckets.setdefault((math.floor(x/width), math.floor(y/width)), []).append(j)
    pieces = []
    tau = 2 * math.pi
    for i, (x, y, r) in enumerate(shapes):
        covered = []
        hidden = False
        bx, by = math.floor(x/width), math.floor(y/width)
        neighbors = (j for dx in (-1, 0, 1) for dy in (-1, 0, 1)
                     for j in buckets.get((bx+dx, by+dy), ()))
        for j in neighbors:
            a, b, s = shapes[j]
            if i == j:
                continue
            distance = math.hypot(a - x, b - y)
            if distance == 0 and r == s:
                if j < i:
                    hidden = True
                    break
                continue
            if distance + r <= s:
                hidden = True
                break
            if distance >= r + s or distance + s <= r:
                continue
            center = math.atan2(b - y, a - x) % tau
            angle = math.acos(max(-1., min(1., (distance**2 + r*r - s*s) / (2*distance*r))))
            lo, hi = center - angle, center + angle
            if lo < 0:
                covered.extend(((0., hi), (lo + tau, tau)))
            elif hi > tau:
                covered.extend(((lo, tau), (0., hi - tau)))
            else:
                covered.append((lo, hi))
        if hidden:
            continue
        end = 0.
        exposed = []
        for lo, hi in sorted(covered):
            if lo > end:
                exposed.append((end, lo))
            end = max(end, hi)
        if end < tau:
            exposed.append((end, tau))
        for lo, hi in exposed:
            # Green's theorem: 1/2 integral (x dy - y dx).
            pieces.append(.5 * (r*r*(hi-lo) + r*x*(math.sin(hi)-math.sin(lo))
                                + r*y*(math.cos(lo)-math.cos(hi))))
    return math.fsum(pieces)


def decode_circle(entry, location):
    children = list(entry)
    if len(children) != 1 or children[0].tag != 'Circle':
        raise ValueError('unsupported primitive shape: ' + ','.join(c.tag for c in children))
    child = children[0]
    if set(child.attrib) - {'diameter'} or list(child):
        raise ValueError('unsupported circle content')
    return disk(location['x'], location['y'], float(child.attrib['diameter']) / 2)
