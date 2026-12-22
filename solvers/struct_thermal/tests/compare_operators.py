"""Compare all temperatures and positive internal face flows in native bench dumps."""
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def read(path):
    raw = memoryview(Path(path).read_bytes())
    magic = b"cc_struct_tpfa/1"
    assert raw[:len(magic)] == magic
    nx, ny, nz, materials = struct.unpack_from("=4I", raw, len(magic))
    n = nx * ny * nz
    # Header, axes, boundary, expanded material triples, material ids.
    start = len(magic) + 16 + 8 * (nx + ny + nz + 6 + 3 * materials) + 4 * n
    faces = raw[start:start + 24 * n].cast("d")
    offset = start + 8 * (5 * n + nx * ny)
    rise = raw[offset:offset + 8 * n].cast("d")
    assert len(rise) == n and all(map(math.isfinite, rise))
    return raw[:offset], rise, faces, (ny * nz, nz, 1), (nx, ny, nz)


def compare(paths):
    header, base, faces, strides, shape = read(paths[0])
    for path in paths[1:]:
        other, rise, _, _, _ = read(path)
        assert header == other, "different grid, conductances, RHS or source"
        n = len(base)
        dt = max(abs(x - y) for x, y in zip(base, rise))
        dq = 0.
        for axis, (step, size) in enumerate(zip(strides, shape)):
            for c in range(n - step):
                if (c // step) % size == size - 1:
                    continue
                g = faces[axis * n + c]
                a = g * (base[c] - base[c + step])
                b = g * (rise[c] - rise[c + step])
                if not math.isfinite(a - b):
                    raise ValueError("nonfinite flux")
                dq = max(dq, abs(a - b))
        print(paths[0], path, f"cells={n} max_delta_K={dt:.9g} max_delta_flux_W={dq:.9g}")
        assert dt < 1e-8 and dq < 1e-12


def exercise(bench):
    with tempfile.TemporaryDirectory() as tmp:
        paths = []
        for mode in ("stencil", "sparse", "matrix-free"):
            paths.append(Path(tmp) / (mode + ".bin"))
            result = subprocess.run([bench, "48", "40", "2", paths[-1], mode,
                                     "--max-cells", "10000000"], check=True,
                                    text=True, stdout=subprocess.PIPE)
            print(result.stdout.strip())
            fields = dict(t.split("=", 1) for t in result.stdout.split() if "=" in t)
            assert float(fields["median_apply_s"]) > 0 and int(fields["operator_bytes"]) > 0
            assert int(fields["iterations"]) > 1
        compare(paths)


if __name__ == "__main__":
    if len(sys.argv) == 2:
        exercise(sys.argv[1])
    elif len(sys.argv) >= 3:
        compare(sys.argv[1:])
    else:
        sys.exit("usage: compare_operators.py bench | reference.bin other.bin ...")
