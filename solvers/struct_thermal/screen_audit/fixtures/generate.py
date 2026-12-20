"""Synthetic inputs only. No production outputs are used as expectations."""


def grid():
    return {
        "method": "cc_struct_tpfa/1", "capability_version": "synthetic/1",
        "temperature_kind": "absolute_K", "equation_unit": "W",
        "x_m": [0., 1., 3.], "y_m": [0., 2., 5., 9.],
        "z_m": [0., 1., 2., 4., 8.], "reference_K": 300.,
        "block_id": [0], "block_bounds": [[0, 2, 0, 3, 0, 4]],
        "block_tensor": [0], "block_region": [0], "block_source_id": [0],
        "tensor_kind": [1], "tensor_diag_W_mK": [[2., 3., 4.]],
        "rhs_W": [0.] * 24, "x_K": [0.] * 24, "source_W": [0.] * 24,
        "volume_m3": [2., 2., 4., 8., 4., 4., 8., 16.,
                       3., 3., 6., 12., 6., 6., 12., 24.,
                       4., 4., 8., 16., 8., 8., 16., 32.],
        "order": {"grid": "jik", "directions": ["-x", "+x", "-y", "+y", "-z", "+z"],
                  "precision": "binary64", "rounding": "nearest", "sum": "compensated"},
        "mg": {"pc": "none", "levels": [], "arrays": [], "application_order": []},
        "binding": {"attempt_id": "synthetic", "native_version": "test/1"},
    }


# Hand-written permutation in contract order; inverse is independently prewritten.
FORWARD = [0, 1, 2, 3, 12, 13, 14, 15, 4, 5, 6, 7,
           16, 17, 18, 19, 8, 9, 10, 11, 20, 21, 22, 23]
INVERSE = [0, 1, 2, 3, 8, 9, 10, 11, 16, 17, 18, 19,
           4, 5, 6, 7, 12, 13, 14, 15, 20, 21, 22, 23]
