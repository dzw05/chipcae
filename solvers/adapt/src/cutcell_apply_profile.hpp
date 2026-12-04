#pragma once
#include "chipcae/adapt/cutcell/vem2.hpp"

#include <cstdint>

namespace chipcae::adapt::cutcell::detail {
struct ApplyProfile {
    std::uint64_t applies{}, cells_regular{}, cells_cut{};
    double seconds_total{}, seconds_recompute{}, seconds_gather_scatter{}, seconds_local_gemv{},
        seconds_smoother_setup{};
    std::uint64_t bytes_read{}, bytes_written{};
};
ApplyProfile& apply_profile();
bool regular_hexahedron(const Mesh&, std::size_t);
// The same direction SpMV used in CG, distinct from the compensated true residual.
Result<std::vector<double>> cg_direction_apply(const CsrMatrix&, std::span<const double>);
} // namespace chipcae::adapt::cutcell::detail
namespace chipcae::adapt::cutcell::k2::detail {
// Diagnostic equivalent gather/GEMV/scatter probe; production apply is unchanged.
Result<std::vector<double>>
profile_cell_packed(const System&, std::span<const double>, std::span<const std::uint8_t> regular);
} // namespace chipcae::adapt::cutcell::k2::detail
