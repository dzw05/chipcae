#include "support.hpp"

#include <array>
#include <cstddef>
#include <exception>
#include <iostream>

namespace {
using namespace chipcae::mesh;
using k1::expect;

StackModel single_layer(Local nz) {
    StackModel stack;
    stack.id = "rectangle";
    stack.outline.box = {0, 0, 1, 1};
    auto& layer = stack.layers.emplace_back();
    layer.name = "base";
    layer.kind = "Explicit";
    layer.material = "organic";
    layer.thickness = 1;
    layer.grading = 1;
    layer.n_elem_min = nz;
    return stack;
}

void expect_candidate(const LevelCandidate& actual, LevelCandidate expected, const char* message) {
    expect(actual.L == expected.L && actual.nx0 == expected.nx0 && actual.ny0 == expected.ny0 &&
               actual.padded_cells == expected.padded_cells && actual.feasible == expected.feasible,
           message);
}

void check_xyz_preflight() {
    // 56 * 44 = 2464 fits, but 2464 * 28 = 68992 exceeds 50000 before any padding.
    const auto stack = single_layer(28);
    const GridOptions options{.max_ratio = 100, .nx = 56, .ny = 44};
    constexpr auto reason =
        "requested xyz resolution exceeds budget; revise nx/ny/n_elem_min explicitly";
    const auto candidates = hierarchy_candidates(stack, options);
    expect(!candidates && candidates.error().path == "cell_budget" &&
               candidates.error().reason == reason,
           "hierarchy_candidates must reject the requested xyz resolution");
    const auto grid = build_tensor_grid(stack, options);
    expect(!grid && grid.error().path == "cell_budget" && grid.error().reason == reason,
           "build_tensor_grid must reject the requested xyz resolution");
}

void check_padding_fallback() {
    const auto stack = single_layer(1);
    const GridOptions options{.max_ratio = 100, .nx = 223, .ny = 224};
    const auto candidates = hierarchy_candidates(stack, options);
    expect(candidates && candidates.value().size() == 31, "expected candidates for L=0 through 30");
    const auto& rows = candidates.value();
    // 223 * 224 = 49952. At L=1, adding one x interval gives 224 * 224 = 50176.
    // Candidate padding counts axis increments, so this is 1 even though 224 cells are added.
    expect_candidate(rows[0], {0, 223, 224, 0, true}, "unpadded L=0 must fit");
    expect_candidate(rows[1], {1, 112, 112, 1, false}, "L=1 padding must exceed the budget");
    for (std::size_t i = 1; i < rows.size(); ++i)
        expect(rows[i].L == static_cast<int>(i) && !rows[i].feasible,
               "every positive L requires at least 224 by 224 cells");

    auto forced = options;
    forced.levels = 2;
    const auto rejected = build_tensor_grid(stack, forced);
    expect(!rejected && rejected.error().path == "HIERARCHY_INVALID" &&
               rejected.error().reason == "hierarchy padding violates budget or max_ratio",
           "forcing L=1 must fail at hierarchy padding");

    const auto grid = build_tensor_grid(stack, options);
    expect(bool(grid), "automatic selection must find an unpadded grid");
    const auto& mesh = grid.value();
    const auto& report = mesh.grid_report;
    expect(report.auto_selected && report.levels == 1 && report.rule == 3,
           "automatic selection must fall back to L=0 by rule 3");
    expect(report.padding == std::array<std::size_t, 2>{0, 0}, "L=0 must add no padding");
    expect(mesh.axes[0].size() == 223 + 1 && mesh.axes[1].size() == 224 + 1 &&
               mesh.axes[2].size() == 1 + 1,
           "fallback must preserve the requested 223 by 224 by 1 grid");
    expect(mesh.elem_gid.size() == 49952 && report.void_cells == 0,
           "fallback must retain all 49952 cells");
}

void check_feature_refinement() {
    const GridOptions options{.max_ratio = 100, .nx = 4, .ny = 4};
    auto stack = single_layer(1);
    stack.layers.front().regions.push_back({"strip", "silicon", "strip", {{0, 0, 1, 1}, {}}});
    // Only x=1 is internal. The unit strip sets spacing 1/4, and y has one interval.
    // Widths 1 and 3124 give 4 + 12496 = 12500 x cells, hence 12500 * 4 = 50000.
    stack.outline.box = {0, 0, 3125, 1};
    const auto at_limit = hierarchy_candidates(stack, options);
    expect(at_limit && !at_limit.value().empty(), "expected candidates at the refinement limit");
    expect_candidate(
        at_limit.value().front(), {0, 12500, 4, 0, true}, "L=0 must accept 50000 cells");

    // Widths 1 and 3125 give 4 + 12500 = 12504 x cells, hence 12504 * 4 = 50016.
    stack.outline.box = {0, 0, 3126, 1};
    const auto over_limit = hierarchy_candidates(stack, options);
    expect(over_limit && !over_limit.value().empty(), "refinement must pass the initial xyz check");
    expect_candidate(
        over_limit.value().front(), {0, 12504, 4, 0, false}, "L=0 must reject 50016 cells");

    // Without an internal edge the unit rectangle needs only 4 * 4 * 1 = 16 cells.
    const auto plain = single_layer(1);
    const auto control = hierarchy_candidates(plain, options);
    expect(control && !control.value().empty(), "expected candidates without an internal edge");
    expect_candidate(
        control.value().front(), {0, 4, 4, 0, true}, "plain L=0 must fit without padding");
    const auto grid = build_tensor_grid(plain, options);
    expect(bool(grid), "plain rectangle must build");
    const auto& mesh = grid.value();
    expect(mesh.axes[0].size() == 4 + 1 && mesh.axes[1].size() == 4 + 1 &&
               mesh.axes[2].size() == 1 + 1,
           "plain rectangle must have a 4 by 4 by 1 grid");
    expect(mesh.elem_gid.size() == 16 && mesh.grid_report.void_cells == 0,
           "plain rectangle must contain all 16 cells");
}
} // namespace

int main() {
#ifdef CHIPCAE_ENABLE_KOKKOS
    Kokkos::ScopeGuard guard;
#endif
    try {
        check_xyz_preflight();
        check_padding_fallback();
        check_feature_refinement();
    } catch (const std::exception& error) {
        std::cerr << "mesh_rb1_k9_budget_preflight: " << error.what() << '\n';
        return 1;
    }
    return 0;
}

// Single-process preview observations (wall time and peak RSS).
// 56 x 44 x 17 selected L=3, then exited 14 because copper rasterization was unavailable
// (3.382 s, 598.164 MiB).
// 56 x 44 x 28 exited 14 at the xyz budget check before level selection (3.358 s, 598.234 MiB).
