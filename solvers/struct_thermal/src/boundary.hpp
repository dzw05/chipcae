#pragma once
#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <cmath>
#include <optional>
namespace chipcae::solvers::struct_thermal::detail {
inline std::optional<mesh::Error> validate_boundaries(const Problem& p) {
    auto positive = [](double v) { return v > 0 && std::isfinite(v); };
    if (p.boundaries.size() != 6)
        return mesh::Error{"boundary", "six declarations required"};
    for (auto bc : p.boundaries) {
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
} // namespace chipcae::solvers::struct_thermal::detail
