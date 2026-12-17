#ifdef CHIPCAE_ENABLE_KOKKOS
#include <Kokkos_Core.hpp>
#endif
#include "chipcae/mesh/background/tensor_grid.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>

int main() {
#ifdef CHIPCAE_ENABLE_KOKKOS
    Kokkos::ScopeGuard guard;
#endif
    using namespace chipcae::mesh;
    StackModel stack;
    stack.id = "snapped-endpoint";
    stack.outline.box = {0, 0, 1, 1};
    Layer base;
    base.name = "base";
    base.kind = "Explicit";
    base.material = "organic";
    base.thickness = 0x1.ffffffffffffep-1;
    Layer top = base;
    top.name = "top";
    top.thickness = 0x1.88p-52;
    top.n_elem_min = 3;
    top.grading = 1.25;
    top.grading_mode = GradingMode::Symmetric;
    stack.layers = {base, top};
    GridOptions options;
    options.max_ratio = 1e18;

    // Three top cells cross the spacing boundary at 1. The last nominal width
    // rounds away there, but the layer endpoint is one representable step above 1.
    const auto candidates = hierarchy_candidates(stack, options);
    const auto mesh = build_tensor_grid(stack, options);
    if (!candidates || !mesh) {
        std::cerr << "increasing snapped axis rejected: "
                  << (!candidates ? candidates.error().reason : mesh.error().reason) << '\n';
        return 1;
    }
    if (!std::any_of(candidates.value().begin(), candidates.value().end(), [](const auto& c) {
            return c.feasible;
        })) {
        std::cerr << "planning did not find a feasible hierarchy\n";
        return 1;
    }
    const std::array<double, 5> expected{
        0, 0x1.ffffffffffffep-1, 0x1.fffffffffffffp-1, 1, 0x1.0000000000001p+0};
    const auto& axis = mesh.value().axes[2];
    if (axis.size() != expected.size()) {
        std::cerr << "unexpected z cell count\n";
        return 1;
    }
    for (std::size_t i = 0; i < axis.size(); ++i) {
        // Absolute tolerance 2^-55 is one quarter of the minimum spacing.
        if (!std::isfinite(axis[i]) || std::abs(axis[i] - expected[i]) > 0x1p-55 ||
            (i > 0 && !(axis[i] > axis[i - 1]))) {
            std::cerr << "incorrect or non-increasing snapped z point " << i << '\n';
            return 1;
        }
    }
    return 0;
}
