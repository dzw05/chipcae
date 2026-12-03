#pragma once

#include "grid.hpp"

#include <span>

namespace chipcae::solvers::fvm {
struct TemperaturePoint {
    std::size_t cv = 0;
    std::array<double, 3> position{};
    // Integral of rho*cp times the quadrature/lumped nodal basis weight.
    // rho*cp is constant within a source CV, including its merged constituents.
    double capacity_weight = 0;
};

// Reconstruct from FV volume and face averages, then conserve each source CV's
// heat content. Points can be prism quadrature points or Q2/lumped nodes. Their
// capacity weights must integrate constants and coordinates over their CV.
// Inconsistent/empty measures, nonpositive capacities, and nonfinite data fail.
//
// The point's input ordinal is its unique key; output keeps that order. Repeated
// positions (including shared nodes) remain separate contributions with their
// supplied weights. No implicit averaging or cross-material node merging occurs.
Expected<std::vector<double>> map_temperature(const FvGrid&,
                                              std::span<const double> cell_temperature,
                                              std::span<const double> face_temperature,
                                              std::span<const double> volumetric_heat_capacity,
                                              std::span<const TemperaturePoint> points);
} // namespace chipcae::solvers::fvm
