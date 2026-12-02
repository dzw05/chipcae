#pragma once
#include "chipcae/adapt/cutcell/polymesh.hpp"

#include <functional>

namespace chipcae::adapt::cutcell {
// Rotated rectangular die prism. Physical radius is 0.25*(top-bottom).
// Axes are orthonormal in the xy plane; center is the footprint center.
struct TractionRestriction {
    Vec3 center{}, u{1, 0, 0}, v{0, 1, 0};
    double half_u{}, half_v{}, bottom{}, top{};
    int die_material{};
};
// Package interfaces: die surfaces and horizontal layer interfaces outside the die.
// Exact polygon/rectangle and polygon/circle integration; no mesh-dependent sampling.
Result<double> restricted_interface_area(const Mesh&, const Face&, const TractionRestriction&);
// Exact integration for a polynomial integrand of total degree <=2, including
// circular corner exclusions. The area-only implementation remains unchanged.
Result<double> restricted_interface_integral(const Mesh&,
                                             const Face&,
                                             const TractionRestriction&,
                                             const std::function<double(const Vec3&)>&);
} // namespace chipcae::adapt::cutcell
