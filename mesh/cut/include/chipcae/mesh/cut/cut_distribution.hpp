#pragma once
#include "chipcae/mesh/background/hex_mesh_arrays.hpp"
#include "chipcae/mesh/cut/cut_layer.hpp"

#include <array>
#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace chipcae::mesh::cut {
inline constexpr Real kTauStar = 0.6180339887498949;
inline constexpr std::array<Real, 11> kThetaBins{
    1e-12, 1e-10, 1e-8, 1e-6, 1e-4, 1e-2, 0.05, 0.1, 0.2, 0.5, kTauStar};
inline constexpr std::array<Real, 5> kTauBins{0.05, 0.1, 0.2, 0.5, kTauStar};
struct SubShape {
    Real theta, tau;
    std::array<Real, 3> centroid_hat;
};
struct DistributionOptions {
    int coarsest_L = 0;
};
struct CutDistribution {
    std::size_t total_cells = 0, cut_cells = 0, sub_cells = 0, void_cells = 0;
    std::array<std::size_t, 11> theta_below{};
    std::array<std::size_t, 5> tau_below{};
    std::size_t bad = 0;
    std::array<std::size_t, 4> target_rank{};
    std::size_t no_target = 0, width_deficit = 0;
    std::size_t group_over_8 = 0, chain_over_2 = 0;
    std::size_t groups = 0, groups_cross_coarsest = 0, groups_phi_mixed = 0;
    std::map<std::string, std::array<std::size_t, 3>> by_layer;
    std::size_t max_bad_per_column = 0, ambiguous_neighbor = 0;
    Real max_open_area_mismatch = 0;
};

// Signature-only RED-phase stubs. No statistics or production decisions are implemented.
inline Expected<std::vector<SubShape>> sub_shapes(const HexMeshArrays&, const CutLayerArrays&) {
    return Error{"NOT_IMPLEMENTED", "sub_shapes: small-cell shape measurement is not implemented"};
}
inline Expected<CutDistribution>
cut_distribution(const HexMeshArrays&, const CutLayerArrays&, const DistributionOptions&) {
    return Error{"NOT_IMPLEMENTED", "cut_distribution: first-pass measurement is not implemented"};
}
} // namespace chipcae::mesh::cut
