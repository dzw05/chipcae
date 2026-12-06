// Frozen scalar reference from 396d7464 (before planar copper support).
// Only namespaces and the local product-header include were changed.
#pragma once
// M3-internal (solvers/fem) accessor for the k=2 VEM element-wise projected
// displacement gradient. Not part of the public product API or the frozen
// Result schema (solver-architect ruling 10:36); used by M3 estimators/tests.
#include "product_thermoelastic.hpp"

#include <array>
#include <vector>

namespace chipcae::solvers::fem::pre_copper::internal {
struct K2ProjectedGradient {
    std::array<double, 3> center{};
    double scale{};
    // grad[c][a][m]: coefficient of the scaled monomial m in [1, X, Y, Z],
    // X = (x - center) / scale, of d u_c / d x_a (the element's Pi^nabla).
    std::array<std::array<std::array<double, 4>, 3>, 3> grad{};
    std::array<double, 3> mean{}; // statically recovered cell-mean displacement
};
// One entry per cell; every cell must be Kind::Prism2. Uses the same element,
// load and temperature data as solve(), so it is exact for that solution.
mesh::Expected<std::vector<K2ProjectedGradient>> k2_projected_gradients(const Problem&,
                                                                        const Result&);
} // namespace chipcae::solvers::fem::pre_copper::internal
