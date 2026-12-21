#pragma once
#include "grid.hpp"

namespace chipcae::solvers::struct_thermal::detail {
struct Interval {
    int begin, end;
    double lo, hi;
    Interval(const Field& axis, double a, double b)
        : begin(int(std::upper_bound(axis.begin(), axis.end(), a) - axis.begin()) - 1),
          end(int(std::lower_bound(axis.begin(), axis.end(), b) - axis.begin())), lo(a), hi(b) {}
    KOKKOS_INLINE_FUNCTION double length(double a, double b) const {
        return (b < hi ? b : hi) - (a > lo ? a : lo);
    }
};
struct Patch {
    Interval x, y, z;
    double density;
    Patch(const Problem& p, const Source& s)
        : x(p.x, s.lo[0], s.hi[0]), y(p.y, s.lo[1], s.hi[1]), z(p.z, s.lo[2], s.hi[2]),
          density(s.watts / ((x.hi - x.lo) * (y.hi - y.lo) * (z.hi - z.lo))) {}
};
} // namespace chipcae::solvers::struct_thermal::detail
