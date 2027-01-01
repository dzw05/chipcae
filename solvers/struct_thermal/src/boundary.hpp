#pragma once
#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <cmath>
#include <optional>
namespace chipcae::solvers::struct_thermal::detail {
inline std::vector<Boundary> legacy_faces(const Problem& p) {
    std::vector<Boundary> faces(6, {BoundaryKind::adiabatic, 0, 0});
    faces[4] = {BoundaryKind::fixed, p.bottom_K, 0};
    faces[5] = {BoundaryKind::convective, p.ambient_K, p.h};
    return faces;
}
inline std::optional<mesh::Error> validate_faces(const std::vector<Boundary>& faces) {
    auto positive = [](double v) { return v > 0 && std::isfinite(v); };
    if (faces.size() != 6)
        return mesh::Error{"boundary", "six declarations required"};
    for (auto bc : faces) {
        if (bc.kind != BoundaryKind::adiabatic && bc.kind != BoundaryKind::fixed &&
            bc.kind != BoundaryKind::convective)
            return mesh::Error{"boundary", "undeclared exterior face"};
        if (bc.kind != BoundaryKind::adiabatic &&
            (!positive(bc.temperature_K) ||
             (bc.kind == BoundaryKind::convective && !positive(bc.h))))
            return mesh::Error{"boundary", "invalid temperature or h"};
    }
    return {};
}
inline std::optional<mesh::Error> validate_boundaries(const Problem& p) {
    return validate_faces(p.boundaries);
}
} // namespace chipcae::solvers::struct_thermal::detail
