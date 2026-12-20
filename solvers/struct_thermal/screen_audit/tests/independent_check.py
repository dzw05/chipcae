"""Independent test-side arithmetic; never imports candidate recovery helpers."""
from fractions import Fraction
import struct
import h5py
import numpy as np


def same_bits(actual, expected):
    return struct.pack('<d', actual) == struct.pack('<d', expected)


def check_face(row, g1, g2, x1, x2):
    # Rational oracle catches either side being changed, even if the sum stays zero.
    a, b, u, v = map(Fraction, (g1, g2, x1, x2))
    xf = (a*u+b*v)/(a+b)
    expected = [float(xf), float(a*(u-xf)), float(b*(v-xf))]
    for key, want in zip(('xf', 'out_lo_W', 'out_hi_W'), expected):
        assert abs(row[key] - want) <= 1e-10 + 5.5e-6*abs(want), (key, row, want)


def read_roundtrip(path, values):
    with h5py.File(path, 'r') as f:
        data = f['eq/x_K']
        assert data.dtype == np.dtype('<f8') and data.shape == (len(values),)
        assert data.chunks is not None, 'writer must use bounded chunks'
        for offset in range(0, len(values), 7):
            for actual, expected in zip(data[offset:offset+7], values[offset:offset+7]):
                assert same_bits(actual, expected), (actual, expected)


def read_structured(path):
    """Read the separate typed streaming workload; no candidate helpers imported."""
    with h5py.File(path, 'r') as f:
        assert f['face/lo'].shape == (98,)
        assert f['face/internal'].shape == (46,)
        assert list(np.bincount(f['face/side'][:], minlength=7)) == [46, 12, 12, 8, 8, 6, 6]
        assert list(f['struct/cv_dof'][:]) == list(range(24))
        assert list(f['struct/dof_cv'][:]) == list(range(24))
        assert np.all(f['cv/T_cell_K'][:] == 300.)
        assert np.all(f['cv/volume_m3'][:] == 1.)
        assert np.all(f['face/out_lo_W'][:] == 0.)
        assert np.all(f['face/out_hi_W'][:] == 0.)
        assert np.all(f['balance/side_W'][:] == 0.)
        for name in ('T_face_K', 'out_lo_W', 'out_hi_W'):
            exact, rounded = f['exact/face/'+name], f['face/'+name]
            assert exact.dtype.itemsize == 96 and exact.shape == rounded.shape
            for raw, value in zip(exact[:], rounded[:]):
                assert same_bits(float.fromhex(raw.decode('ascii')), value)
        assert f['struct/order'].asstr()[()]
        assert f['struct/mg'].asstr()[()]
