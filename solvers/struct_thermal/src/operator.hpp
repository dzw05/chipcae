#pragma once
#include "chipcae/solvers/struct_thermal/communication.hpp"
#include "native_boundary.hpp"

namespace chipcae::solvers::struct_thermal::detail {
struct Conductivity {
    double k[3];
};

// The outer matrix-free operator needs only face coordinates and material ids
// (including halo ids). GMG retains its own stencil for line factorisation.
struct Flux {
    DeviceField axis[3], ids;
    Kokkos::View<Conductivity*> materials;
    double h;
    bool explicit6 = false;
    BoundarySet boundary{};

    KOKKOS_INLINE_FUNCTION double width(int d, int i) const { return axis[d](i + 1) - axis[d](i); }
    KOKKOS_INLINE_FUNCTION double resistance(int d, int i, std::size_t p) const {
        return .5 * width(d, i) / materials(static_cast<unsigned>(ids(p))).k[d];
    }
    // Face at coordinate i+plus, viewed from the owner of cell p.
    KOKKOS_INLINE_FUNCTION double
    g(int d, int i, std::size_t p, int stride, double area, bool plus) const {
        int j = i + (plus ? 1 : -1);
        if (j < 0 || j + 1 == axis[d].extent_int(0)) {
            if (explicit6) {
                const auto b = boundary.face[2 * d + int(plus)];
                return b.kind == 0 ? 0 : area / (resistance(d, i, p) + (b.kind == 2 ? 1 / b.h : 0));
            }
            if (d != 2)
                return 0;
            return area / (resistance(d, i, p) + (plus ? 1 / h : 0));
        }
        auto other = plus ? p + stride : p - stride;
        return area / (resistance(d, i, p) + resistance(d, j, other));
    }
};

// ELLPACK with seven entries per row. Columns refer to padded local storage;
// physical ghost values are zero and inhomogeneous data live in the RHS.
struct Row {
    int column[7];
    double value[7];
};
} // namespace chipcae::solvers::struct_thermal::detail
