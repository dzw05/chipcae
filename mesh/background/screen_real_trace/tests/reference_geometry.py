"""Independent layout integrals and the non-square I25 ordering vector."""

import math


def volume(label, actual_m3, expected_um3):
    reference = expected_um3 * 1e-18
    difference = abs(actual_m3 - reference)
    relative = difference / reference if reference else None
    print(f"{label} actual_m3={actual_m3!r} reference_m3={reference!r} "
          f"abs_m3={difference!r} relative={relative!r}")
    assert math.isfinite(actual_m3) and actual_m3 >= 0, label
    if reference:
        assert relative <= 1e-12, (label, relative)
    else:
        assert not actual_m3, (label, "copper in an empty cell", actual_m3)


def intersection(*boxes):
    left, bottom, right, top = zip(*boxes)
    return max(0, min(right) - max(left)) * max(0, min(top) - max(bottom))


def ring_areas():
    outer, hole, supplement = (1, 1, 5, 5), (2, 2, 4, 4), (4, 1, 6, 3)
    areas = []
    for y0, y1 in [(0, 2), (2, 6)]:
        for x0, x1 in [(0, 3), (3, 6)]:
            cell = (x0, y0, x1, y1)
            areas.append(intersection(cell, outer) - intersection(cell, hole)
                         + intersection(cell, supplement) - intersection(cell, outer, supplement)
                         + intersection(cell, hole, supplement))
    assert areas == [2, 3, 4, 5] and sum(areas) == 14
    return areas


def five_layers(arrays, areas, cells, active):
    for k in range(5):
        total = 0.0
        for xy, (area, cell) in enumerate(zip(areas, cells)):
            expected = area * 10 if k in active else 0
            index = 5 * xy + k
            if not expected:
                assert not arrays["fraction"][index], (index, "nonzero metal fraction")
            actual = arrays["fraction"][index] * cell * 10e-18
            volume(f"cell[{xy % 2},{xy // 2},L{k+1}]", actual, expected)
            total += actual
            assert bool(arrays["through"][index] & 4) == bool(expected), (index, expected)
        reference = sum(areas) * 10 if k in active else 0
        volume(f"sum[L{k+1}]", total, reference)
        volume(f"layer[L{k+1}]", arrays["layer_volume_m3"][k], reference)


def check_ring(arrays):
    five_layers(arrays, ring_areas(), [6, 6, 12, 12], {1, 2, 3})


def check_via(arrays, diameter, wall):
    outer = diameter / 2
    inner = outer - wall
    quadrant = math.pi * (outer ** 2 - inner ** 2) / 4
    # Endpoint squares are 2 x 2 um, each split into four 1 um^2 pieces.
    # Only the intervening dielectric consumes the analytic barrel annulus.
    for k in range(5):
        area = 1 if k in (1, 3) else quadrant if k == 2 else 0
        total = 0.0
        for xy in range(4):
            index = 5 * xy + k
            actual = arrays["fraction"][index] * 90e-18
            volume(f"via[{xy},L{k+1}]", actual, area * 10)
            total += actual
            assert bool(arrays["through"][index] & 4) == bool(area)
        volume(f"via layer[L{k+1}]", arrays["layer_volume_m3"][k], area * 40)
        volume(f"via sum[L{k+1}]", total, area * 40)


def tensor(arrays, cell):
    start = 3 * arrays["material"][cell]
    return arrays["k_W_mK"][start:start + 3]


def check_span(arrays):
    # Reverse endpoints L4..L2 and a separate L3-only feature of equal area.
    for k, area in enumerate([0, 4, 8, 4, 0]):
        volume(f"span[L{k+1}]", arrays["fraction"][k] * 360e-18, area * 10)
        volume(f"vertical[L{k+1}]", arrays["vertical_fraction"][k] * 360e-18, area * 10)
        assert bool(arrays["through"][k] & 4) == bool(area)
        assert (tensor(arrays, k)[2] > 1) == bool(area)
    assert tensor(arrays, 2)[2] > tensor(arrays, 1)[2]


def check_gap(arrays):
    # Same area in every L2..4 layer. Only L3 has a straight x channel.
    for k in (1, 2, 3):
        volume(f"gap[L{k+1}]", arrays["fraction"][k] * 360e-18, 120)
        assert bool(arrays["through"][k] & 1) == (k == 2)
        assert bool(arrays["unconfirmed"][k]) == (k != 2)
    assert tensor(arrays, 2)[0] > max(tensor(arrays, k)[0] for k in (1, 3))


# Literal p values in c order from non-square-index.json. Its physical grid
# has unequal y and z widths, so the vector also tests axis preservation.
P_FOR_C = (0, 1, 2, 3, 12, 13, 14, 15, 4, 5, 6, 7,
           16, 17, 18, 19, 8, 9, 10, 11, 20, 21, 22, 23)
C_FOR_P = (0, 1, 2, 3, 8, 9, 10, 11, 16, 17, 18, 19,
           4, 5, 6, 7, 12, 13, 14, 15, 20, 21, 22, 23)


def check_order(arrays):
    native = []
    for p in range(24):
        i, rem = divmod(p, 12)
        j, k = divmod(rem, 4)
        # Unique kz values imply distinct material IDs in the mapper's
        # first-encounter order (z outermost, then y, then x).
        triangle = p in (4, 6, 10, 13)
        isolated = triangle or p in (2, 5, 9, 14, 18)
        native.append(dict(material=6 * k + 2 * j + i, through=4 if isolated else 5,
                           direction=int(triangle), unconfirmed=int(isolated),
                           fraction=(p + 1) / 40, vertical_fraction=(p + 1) / 40))
    for c, p in enumerate(P_FOR_C):
        assert C_FOR_P[p] == c and arrays["material"][c] == native[p]["material"], (c, p)
    for field in native[0]:
        recovered = [arrays[field][c] for c in C_FOR_P]
        for p, value in enumerate(recovered):
            reference = native[p][field]
            if isinstance(reference, float):
                assert abs(value - reference) / reference <= 1e-12, (field, p, value)
            else:
                assert value == reference, (field, p, value)
