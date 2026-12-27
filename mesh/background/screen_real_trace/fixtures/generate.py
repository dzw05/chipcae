"""Deterministic raw ECAD inputs for the leaf's CLI tests. Coordinates are in µm."""

import hashlib
import json
import math
import zipfile


def rectangle(x0, y0, x1, y1):
    return [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]


def column(name="V1", first="L2", last="L4", box=(4, 1, 6, 3)):
    return dict(connection_id=name, feature="via", first=first, last=last, metal="cu",
                ownership="supplemental", section={"rings_um": [rectangle(*box)]})


def file_ref(path):
    data = path.read_bytes()
    return dict(logical_name=path.name, path=path.name, length=len(data),
                sha256=hashlib.sha256(data).hexdigest())


def polygon(points):
    x, y = points[0]
    steps = "".join(f'<PolyStepSegment x="{a}" y="{b}"/>' for a, b in points[1:])
    return f'<Polygon><PolyBegin x="{x}" y="{y}"/>{steps}</Polygon>'


def ipc(layers, artwork, width, height, drill):
    declarations, stack, features = [], [], []
    for layer in layers:
        name = layer["layer_id"]
        kind = "SIGNAL" if layer["copper_thickness_um"] else "DIELECTRIC"
        mat = "Copper" if kind == "SIGNAL" else "Resin"
        declarations.append(f'<Layer name="{name}" layerFunction="{kind}"/>')
        stack.append(f'<StackupLayer layerOrGroupRef="{name}" matDes="{mat}" '
                     f'thickness="{layer["thickness_um"]}"/>')
        if artwork.get(name):
            shapes = "".join(map(polygon, artwork[name]))
            features.append(f'<LayerFeature layerRef="{name}"><Set>{shapes}</Set></LayerFeature>')
    if drill:
        declarations.append(
            '<Layer name="holes" layerFunction="DRILL"><Span fromLayer="L2" toLayer="L4"/>'
            '<SpecRef id="wall"/></Layer><Spec name="wall"><General type="MATERIAL">'
            f'<Property name="PLATING_THICKNESS" value="{drill["wall_um"]}" unit="MICRON"/>'
            '</General></Spec>')
        features.append(
            '<LayerFeature layerRef="holes"><Set><Hole name="V1" x="3" y="3" '
            f'diameter="{drill["diameter_um"]}" platingStatus="VIA"/></Set></LayerFeature>')
    return ('<IPC-2581 revision="C"><Ecad><CadHeader units="MICRON"/><CadData>'
            + "".join(declarations) + '<Stackup><StackupGroup name="S">' + "".join(stack)
            + '</StackupGroup></Stackup><Step name="board"><Profile>'
            + polygon(rectangle(0, 0, width, height)) + '</Profile>'
            + "".join(features) + '</Step></CadData></Ecad></IPC-2581>\n')


def odb_archive(path, layers):
    """The same ring in an ODB++ surface, with an explicit hole contour."""
    matrix = "UNITS=MM\nSTEP {\nCOL=1\nNAME=pcb\n}\n"
    files = {"steps/pcb/profile": "UNITS=MM\nF 1\nS P 0\nOB 0 0 I\nOS .006 0\n"
             "OS .006 .006\nOS 0 .006\nOS 0 0\nOE\nSE\n"}
    for row, layer in enumerate(layers, 1):
        name = layer["layer_id"]
        copper = layer["copper_thickness_um"] > 0
        kind = "SIGNAL" if copper else "DIELECTRIC"
        matrix += (f"LAYER {{\nROW={row}\nNAME={name}\nTYPE={kind}\n"
                   "CONTEXT=BOARD\nPOLARITY=POSITIVE\n}\n")
        base = f"steps/pcb/layers/{name.lower()}/"
        mat = "Copper" if copper else "Resin"
        files[base + "attrlist"] = f".layer_dielectric=0.010\n.material={mat}\n"
        if copper:
            files[base + "features"] = (
                "UNITS=MM\nF 1\nS P 0\nOB .001 .001 I\nOS .005 .001\nOS .005 .005\n"
                "OS .001 .005\nOS .001 .001\nOE\nOB .002 .002 H\nOS .002 .004\n"
                "OS .004 .004\nOS .004 .002\nOS .002 .002\nOE\nSE\n")
    files["matrix/matrix"] = matrix
    with zipfile.ZipFile(path, "w") as archive:
        for name, content in sorted(files.items()):
            archive.writestr(zipfile.ZipInfo(name), content)


def indexed_artwork(names, ys):
    # Six tiles in each layer. Each tile has a different metal fraction.
    # Keep oblique polygons away from neighbouring artwork after import union.
    artwork = {}
    for k, name in enumerate(names):
        shapes = []
        for i in range(2):
            for j in range(3):
                p = 12 * i + 4 * j + k
                x, y = 80 * i, ys[j]
                h = (p + 1) * (ys[j + 1] - y) // 40
                if p in (4, 6, 10, 13):
                    shapes.append([(x + 8, y), (x + 72, y), (x + 40, y + 5 * h // 2)])
                elif p in (2, 5, 9, 14, 18):
                    shapes.append(rectangle(x + 20, y, x + 60, y + 2 * h))
                else:
                    shapes.append(rectangle(x, y, x + 80, y + h))
        artwork[name] = shapes
    return artwork


def board(root, mode="ring"):
    root.mkdir(parents=True)
    names = ["L1", "L2", "L3", "L4", "L5"]
    zs = [0, 10, 20, 30, 40, 50]
    xs, ys = [0, 6], [0, 6]
    artwork, drill, connections = {}, None, []
    copper = {"L2", "L3", "L4"}
    if mode in ("ring", "odb"):
        xs, ys = [0, 3, 6], [0, 2, 6]
        # IPC normalizes each polygon to positive winding before union.
        strips = [rectangle(1, 1, 5, 2), rectangle(1, 4, 5, 5),
                  rectangle(1, 2, 2, 4), rectangle(4, 2, 5, 4)]
        artwork = {name: strips for name in copper}
        connections = [column()]
    elif mode in ("via", "via-open"):
        # Areas 96 and 24 on the 0.1 µm lattice are also exact octagon
        # areas (axial, diagonal offsets 6,4 and 3,2). No circle bias.
        r = math.sqrt(0.24 / math.pi)
        drill = dict(center_um=[3, 3], diameter_um=4 * r, wall_um=r)
        copper = {"L2", "L4"}
        if mode == "via":
            # Actual endpoint artwork, independent of the barrel geometry.
            artwork = {name: [rectangle(2, 2, 4, 4)] for name in copper}
        connections = [dict(column(), ownership="imported", section=drill)]
        xs, ys = [0, 3, 6], [0, 3, 6]
    elif mode == "order":
        names = ["Top", "M2", "M10", "Bottom"]
        copper = set(names)
        xs, ys, zs = [0, 80, 160], [0, 40, 120, 200], [0, 10, 20, 40, 80]
        artwork = indexed_artwork(names, ys)
    elif mode == "gap":
        artwork = {"L2": [rectangle(0, 1, 2, 4), rectangle(4, 1, 6, 4)],
                   "L3": [rectangle(0, 1, 6, 3)],
                   "L4": [rectangle(0, 1, 3, 3), rectangle(3, 3, 6, 5)]}
    elif mode == "span":
        connections = [column("v", "L4", "L2", (1, 1, 3, 3)), column("V", "L3", "L3")]
    elif mode == "million":
        # 500 x 400 x 5, with nonempty copper and a supplemental column.
        xs, ys = list(range(501)), list(range(401))
        artwork = {"L3": [rectangle(0, 0, 500, 100)]}
        connections = [column()]
    else:
        raise ValueError(mode)

    layers = []
    for name, start, end in zip(names, zs, zs[1:]):
        layers.append(dict(layer_id=name, thickness_um=end - start, material_id="resin_eq",
                           copper_thickness_um=end - start if name in copper else 0))
    if mode == "odb":
        original = root / "board.zip"
        odb_archive(original, layers)
    else:
        original = root / "board.xml"
        original.write_text(ipc(layers, artwork, xs[-1], ys[-1], drill), encoding="utf-8")
    mapping, auth = root / "map.json", root / "authorization.txt"
    mapping.write_text(json.dumps({"Copper": "cu", "Resin": "resin_eq",
                                   "copper_base": "resin_eq"}), encoding="utf-8")
    auth.write_text("Synthetic board fixture. Offline mapping authorized.\n", encoding="utf-8")
    return dict(schema="chipcae.screen-trace-real/1",
                source=dict(id="board", kind="synthetic",
                            format="odb++" if mode == "odb" else "ipc2581"),
                originals=[file_ref(original)], authorization=file_ref(auth),
                import_products=dict(stack="stack.json", polyset="copper.polyset"),
                layers=layers, material_map=file_ref(mapping),
                materials=[dict(material_id="resin_eq", k_W_mK=1, source="fixture/1"),
                           dict(material_id="cu", k_W_mK=100, source="fixture/1")],
                connection_source="fixture/1", connections=connections,
                grid_m={key: [v / 1_000_000 for v in axis]
                        for key, axis in zip("xyz", (xs, ys, zs))}, representation="diag3")
