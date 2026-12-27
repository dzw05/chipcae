"""Exact rectangle partition of the synthetic artwork, independent of the ECAD export."""

from fractions import Fraction
import xml.etree.ElementTree as ET
import zipfile

from reference_geometry import volume


def rectangle(points):
    points = list(points)
    if points[0] == points[-1]:
        points.pop()
    left, right = sorted({x for x, _ in points})
    bottom, top = sorted({y for _, y in points})
    assert len(set(points)) == len(points) == 4
    for (x, y), (u, v) in zip(points, points[1:] + points[:1]):
        assert x == u or y == v
    return left, bottom, right, top


def artwork(path, name):
    if path.suffix == ".xml":
        xml = ET.parse(path)
        assert xml.find(".//CadHeader").get("units") == "MICRON"
        layer = xml.find(f".//StackupLayer[@layerOrGroupRef='{name}']")
        boxes = [rectangle((Fraction(p.get("x")), Fraction(p.get("y"))) for p in poly)
                 for poly in xml.findall(f".//LayerFeature[@layerRef='{name}']//Polygon")]
        return Fraction(layer.get("thickness")), boxes, []

    base = f"steps/pcb/layers/{name.lower()}/"
    solids, holes = [], []
    with zipfile.ZipFile(path) as archive:
        attrs = archive.read(base + "attrlist").decode().splitlines()
        thickness = Fraction(next(a.split("=")[1] for a in attrs
                                  if a.startswith(".layer_dielectric="))) * 1000
        if base + "features" in archive.namelist():
            rows = archive.read(base + "features").decode().splitlines()
            assert rows[0] == "UNITS=MM"
            for row in rows:
                op, *args = row.split()
                if op == "OB":
                    target = {"I": solids, "H": holes}[args[2]]
                    points = []
                if op in ("OB", "OS"):
                    points.append((1000 * Fraction(args[0]), 1000 * Fraction(args[1])))
                elif op == "OE":
                    target.append(rectangle(points))
    return thickness, solids, holes


def area(cell, solids, holes, columns):
    # All edges lie on partition lines. Each tile is either entirely covered or empty.
    def intervals(d):
        lo, hi = cell[d], cell[d + 2]
        cuts = {v for box in solids + holes + columns for v in box[d::2] if lo < v < hi}
        edges = [lo, *sorted(cuts), hi]
        return list(zip(edges, edges[1:]))

    result = 0
    for x, u in intervals(0):
        for y, v in intervals(1):
            def covered(boxes):
                return any(a <= x and b <= y and u <= c and v <= d for a, b, c, d in boxes)

            if covered(columns) or (covered(solids) and not covered(holes)):
                result += (u - x) * (v - y)
    return result


def check_layout(root, manifest, arrays):
    path = root / manifest["originals"][0]["path"]
    layers = [item["layer_id"] for item in manifest["layers"]]
    axes = [[Fraction(str(v)) * 1_000_000 for v in manifest["grid_m"][d]] for d in "xyz"]
    xs, ys, zs = axes
    assert len(zs) == len(layers) + 1
    for k, name in enumerate(layers):
        thickness, solids, holes = artwork(path, name)
        assert thickness == zs[k + 1] - zs[k]
        columns = []
        for entry in manifest["connections"]:
            first, last = sorted(layers.index(entry[key]) for key in ("first", "last"))
            if first <= k <= last:
                assert entry["ownership"] == "supplemental"
                ring, = entry["section"]["rings_um"]
                columns.append(rectangle(ring))
        total = 0
        for j, (y, v) in enumerate(zip(ys, ys[1:])):
            for i, (x, u) in enumerate(zip(xs, xs[1:])):
                index = (j * (len(xs) - 1) + i) * len(layers) + k
                expected = area((x, y, u, v), solids, holes, columns) * thickness
                total += expected
                fraction = arrays["fraction"][index]
                if not expected:
                    assert not fraction, (i, j, name)
                measured = fraction * float((u - x) * (v - y) * thickness) * 1e-18
                volume(f"raw[{i},{j},{name}]", measured, float(expected))
        volume(f"raw[{name}]", arrays["layer_volume_m3"][k], float(total))
