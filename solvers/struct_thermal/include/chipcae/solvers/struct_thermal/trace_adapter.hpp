#pragma once

#include "chipcae/mesh/background/trace_mapping.hpp"
#include "chipcae/solvers/struct_thermal/thermal.hpp"

namespace chipcae::solvers::struct_thermal {
// Optional adapter. The thermal library itself does not require ECAD headers.
inline mesh::Expected<Problem> mapped_problem(const mesh::trace::Mapping& m,
                                              std::size_t max_cells = default_max_cells) {
    using Kind = mesh::trace::Kind;
    const auto& p = m.projection;
    const auto& g = p.grid;
    auto kind = m.kind == Kind::scalar  ? Tensor::scalar
                : m.kind == Kind::diag3 ? Tensor::diag3
                                        : Tensor::inplane2_kz;
    return mapped_problem(
        kind, g.x, g.y, g.z, m.materials, p.material, p.direction, m.direction_count, max_cells);
}
} // namespace chipcae::solvers::struct_thermal
