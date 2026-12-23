"""Independent SI oracle. Persist one mesh and sparse edits per parameter tuple."""
import itertools
import json
from collections import defaultdict
from fractions import Fraction as F
from pathlib import Path

CHECKS = ("coverage", "transition_area", "face_conservation", "linear_field")
FAULTS = dict(duplicate_block=0, out_of_bounds=0, overlap=0, missing_cell=0,
              missing_child=1, duplicate_child=1, wrong_adjacency=1,
              flip_normal=2, delete_face=2, local_errors_cancel_globally=2,
              temperature_corrupt=3, flux_corrupt=3)
INVALID = ("missing_key", "duplicate_key", "nan", "infinity", "overflow",
           "nonpositive_span", "invalid_original", "unordered_block_id", "enum_case")
MISSING = ("missing_lock", "digest_mismatch", "missing_signatures", "missing_stage",
           "missing_real_temperature", "missing_limit")


def parameters():
    return itertools.product(*([(2, 4, 8)] * 3), (2, 4),
                             ("empty", "interior", "boundary", "cross_block"))


def prefix(params):
    return "{}-{}-{}-r{}-{}".format(*params)


def manifest():
    for params in parameters():
        for name, check, status in ([(c, c, "PASS") for c in CHECKS] +
                                    [(n, CHECKS[i], "FAIL") for n, i in FAULTS.items()]):
            yield dict(case_id=prefix(params)+"-"+name, fixture=prefix(params),
                       check_id=check, expected=status)
    for name in INVALID:
        yield dict(case_id="invalid-"+name, check_id="input", expected="INPUT_INVALID")
    for name in MISSING:
        yield dict(case_id="evidence-"+name, check_id="engineering", expected="UNVERIFIED")


def subdivision(r):
    return [dict(face_id=i*r+j, rectangle=[float(F(2*x, r))
                                           for x in (i, j, i+1, j+1)])
            for i in range(r) for j in range(r)]


def mesh(nx, ny, nz, r, selection):
    step = 4*r
    scale = F(2, step)
    end = [n*step for n in (nx, ny, nz)]
    mid = end[0]//2
    blocks = [dict(block_id=bid, box=[x, 0, 0, hi, *end[1:]], layer="L0", material=mat)
              for bid, x, hi, mat in ((11, 0, mid, "M"), (37, mid, end[0], "m"))]
    patches = dict(empty=[], interior=[[r, r, r, 3*r, 3*r, 3*r]],
                   boundary=[[0, 0, 0, step, step, step]],
                   cross_block=[[mid-step, 0, 0, mid+step, step, step]])[selection]
    cells, faces, temps, fluxes, probes = [], [], [], [], []
    planes = defaultdict(lambda: ([], []))
    for j, i, k in itertools.product(range(ny), range(nx), range(nz)):
        low = [v*step for v in (i, j, k)]
        high = [v+step for v in low]
        block = blocks[int(low[0] >= mid)]
        selected = patches and all(low[d] < patches[0][d+3] and high[d] > patches[0][d]
                                   for d in range(3))
        cuts = []
        for d, lo in enumerate(low):
            edges = [lo, lo+step]
            if selected:
                edges += ([r+2*t for t in range(r+1)] if selection == "interior"
                          else [lo+4*t for t in range(1, r)])
            edges = sorted(set(edges))
            cuts.append(list(zip(edges, edges[1:])))
        for spans in itertools.product(*cuts):
            center = [scale*sum(s)/2 for s in spans]
            temp = float(300+sum(x*b for x, b in zip(center, (2, 4, 8))))
            cid = len(cells)
            box = [s[t] for t in (0, 1) for s in spans]
            cells.append(dict(cell_id=cid, box=box, original=(j*nx+i)*nz+k,
                              temperature=temp, **{key: block[key] for key in
                                                  ("block_id", "material", "layer")}))
            temps.append(temp)
            probes.append([*map(float, center), temp, temp, temp])
            for axis, span in enumerate(spans):
                rect = [v for d, v in enumerate(box) if d % 3 != axis]
                for side, pos in enumerate(span):
                    planes[axis, pos][side].append((cid, rect))

    def face(left, right, rect, sign):
        normal = [0]*3
        normal[axis] = sign
        area = (rect[2]-rect[0])*(rect[3]-rect[1])*scale**2
        flux = float((-2, -8, -32)[axis]*sign*area)
        fluxes.append(flux)
        faces.append(dict(face_id=len(faces), left=left, right=right, rectangle=rect,
                          axis=axis, normal=normal, flux=flux, plane=pos))

    for (axis, pos), (minus, plus) in sorted(planes.items()):
        if pos in (0, end[axis]):
            for cid, rect in minus+plus:
                face(cid, None, rect, 1 if pos else -1)
        else:
            for l, a in plus:
                for h, b in minus:
                    if a[0] < b[2] and a[2] > b[0] and a[1] < b[3] and a[3] > b[1]:
                        face(l, h, [max(a[0], b[0]), max(a[1], b[1]),
                                    min(a[2], b[2]), min(a[3], b[3])], 1)
    return dict(schema="patch-check/1", shape=[nx, ny, nz], domain=[0, 0, 0, *end],
                length_scale_si=float(scale), blocks=blocks, patches=patches, cells=cells,
                faces=faces, a=300, b=[2, 4, 8], K=[1, 2, 4],
                coarse_face=dict(rectangle=[0, 0, 2, 2], area=4), fine_faces=subdivision(r),
                reference=dict(temperatures=temps, fluxes=fluxes, cell_balance=0,
                               probes=probes, child_area=float(F(4, r*r))))


def edits(data):
    cells, faces, children = (data[k] for k in ("cells", "faces", "fine_faces"))
    n = next(i for i, f in enumerate(faces) if f["right"] is not None)
    return dict(
        duplicate_block=[["blocks", 2, data["blocks"][-1]]],
        out_of_bounds=[["patches", 0, [-1, 0, 0, 1, 1, 1]]],
        overlap=[["cells", len(cells), dict(cells[0], cell_id=len(cells))]],
        missing_cell=[["cells", len(cells)-1, None]],
        missing_child=[["fine_faces", len(children)-1, None]],
        duplicate_child=[["fine_faces", len(children), children[0]]],
        wrong_adjacency=[["faces", n, dict(faces[n], right=(faces[n]["right"]+1)%len(cells))]],
        flip_normal=[["faces", 0, dict(faces[0], normal=[1, 0, 0])]],
        delete_face=[["faces", len(faces)-1, None]],
        local_errors_cancel_globally=[["faces", i, dict(faces[i], flux=faces[i]["flux"]+s)]
                                      for i, s in enumerate((1, -1))],
        temperature_corrupt=[["cells", 0, dict(cells[0], temperature=cells[0]["temperature"]+1)]],
        flux_corrupt=[["faces", 0, dict(faces[0], flux=faces[0]["flux"]+1)]])


if __name__ == "__main__":
    Path(__file__).with_name("manifest.json").write_text(
        json.dumps(list(manifest()), separators=(",", ":"))+"\n")
