#include "thickness_levels_detail.hpp"

#include <algorithm>
#include <limits>
#include <string>
#include <utility>

namespace chipcae::mesh {
namespace {
// Reuse the existing capacity errors; no new mesh error category is introduced.
Error count_capacity() {
    return Error{"cell_budget", "hierarchy padding exceeds capacity"};
}
bool add_count(Index a, Index b, Index& result) {
    if (a < 0 || b < 0 || a > std::numeric_limits<Index>::max() - b)
        return false;
    result = a + b;
    return true;
}
bool multiply_count(Index a, Index b, Index& result) {
    if (a < 0 || b < 0 || (b && a > std::numeric_limits<Index>::max() / b))
        return false;
    result = a * b;
    return true;
}
std::array<Real, 2> width_range(const std::vector<Real>& axis, std::size_t begin, std::size_t end) {
    std::array<Real, 2> range{std::numeric_limits<Real>::infinity(), 0};
    for (auto k = begin; k < end; ++k) {
        const auto width = axis[k + 1] - axis[k];
        range[0] = std::min(range[0], width);
        range[1] = std::max(range[1], width);
    }
    return range;
}
} // namespace
namespace detail {
Expected<ThicknessLevelReport> thickness_level_report(const StackModel& stack,
                                                      const HexMeshArrays& mesh,
                                                      int level,
                                                      Index budget) {
    if (mesh.hex.size() % 8 != 0)
        return Error{"grid", "invalid hex connectivity length"};
    for (std::size_t axis = 0; axis < mesh.axes.size(); ++axis) {
        if (mesh.axes[axis].size() < 2)
            return Error{"grid",
                         "mesh.axes[" + std::to_string(axis) + "] needs at least 2 grid lines"};
    }
    ThicknessLevelReport report;
    report.level = level;
    constexpr std::array<Real, 3> scales{0.5, 1, 2};
    report.scale = scales[level];
    report.cell_budget = budget;
    report.grid_levels = mesh.grid_report.levels;
    auto divisions = layer_divisions(stack, mesh);
    if (!divisions)
        return divisions.error();
    report.kz = std::move(divisions.value());
    if (!std::in_range<Index>(mesh.hex.size() / 8))
        return count_capacity();
    report.cells = static_cast<Index>(mesh.hex.size() / 8);
    report.void_cells = mesh.grid_report.void_cells;
    report.dense_cells = 1;
    for (const auto& axis : mesh.axes) {
        if (!std::in_range<Index>(axis.size() - 1) ||
            !multiply_count(
                report.dense_cells, static_cast<Index>(axis.size() - 1), report.dense_cells))
            return count_capacity();
    }
    Index accounted = 0;
    if (!add_count(report.cells, report.void_cells, accounted))
        return count_capacity();
    if (accounted > report.dense_cells)
        return Error{"grid", "cells plus void cells exceed dense cells"};
    for (std::size_t axis = 0; axis < 2; ++axis) {
        const auto range = width_range(mesh.axes[axis], 0, mesh.axes[axis].size() - 1);
        report.h_xy_min[axis] = range[0];
        report.h_xy_max[axis] = range[1];
    }
    std::size_t begin = 0;
    for (const auto count : report.kz) {
        // layer_divisions has checked that these ranges partition the z axis.
        const auto end = begin + static_cast<std::size_t>(count);
        const auto range = width_range(mesh.axes[2], begin, end);
        report.h_z_min.push_back(range[0]);
        report.h_z_max.push_back(range[1]);
        begin = end;
    }
    const auto nodes = mesh.vertices.size() / 3;
    for (std::size_t e = 0; e < mesh.hex.size(); e += 8) {
        std::array<Real, 3> lo, hi;
        lo.fill(std::numeric_limits<Real>::infinity());
        hi.fill(-std::numeric_limits<Real>::infinity());
        for (std::size_t n = 0; n < 8; ++n) {
            const auto index = mesh.hex[e + n];
            if (index < 0 || static_cast<std::size_t>(index) >= nodes)
                return Error{"grid", "vertex index out of range"};
            const auto node = static_cast<std::size_t>(index);
            for (std::size_t axis = 0; axis < 3; ++axis) {
                const auto coordinate = mesh.vertices[3 * node + axis];
                lo[axis] = std::min(lo[axis], coordinate);
                hi[axis] = std::max(hi[axis], coordinate);
            }
        }
        report.background_volume += (hi[0] - lo[0]) * (hi[1] - lo[1]) * (hi[2] - lo[2]);
    }
    return report;
}
} // namespace detail
namespace {
template <class Build>
Expected<ThicknessSequenceReport> sequence(const StackModel& production,
                                           const GridOptions& options,
                                           Local minimum,
                                           const ThicknessLevelVisitor& visitor,
                                           Build build) {
    auto planned = plan_thickness_levels(production, options, minimum);
    if (!planned)
        return planned.error();
    ThicknessSequenceReport result;
    result.plan = std::move(planned.value());
    for (const int level : {0, 2, 1}) {
        auto stack = production;
        for (std::size_t li = 0; li < stack.layers.size(); ++li)
            stack.layers[li].n_elem_min = result.plan.kz[level][li];
        auto current_options = options;
        current_options.levels = result.plan.levels;
        current_options.cell_budget = result.plan.cell_budget[level];
        // The mesh (including visitor mutations) is destroyed at the end of this iteration.
        auto mesh = build(stack, current_options);
        if (!mesh)
            return mesh.error();
        auto report =
            detail::thickness_level_report(stack, mesh.value(), level, current_options.cell_budget);
        if (!report)
            return report.error();
        result.levels[level] = std::move(report.value());
        auto visited = visitor(result.levels[level], mesh.value());
        if (!visited)
            return visited.error();
        if (!add_count(result.total_cells, result.levels[level].cells, result.total_cells))
            return count_capacity();
    }
    // All-void sequences retain no cells at any level and keep the default zero ratio.
    if (result.levels[1].cells > 0)
        result.cost_ratio = static_cast<Real>(result.total_cells) / result.levels[1].cells;
    return result;
}
} // namespace

Expected<ThicknessLevelPlan>
plan_thickness_levels(const StackModel& production, const GridOptions& options, Local kz_min) {
    if (kz_min <= 0 || options.cell_budget <= 0)
        return Error{"grid", "invalid options"};
    ThicknessLevelPlan plan;
    for (std::size_t li = 0; li < production.layers.size(); ++li) {
        const auto& layer = production.layers[li];
        const auto p = layer.n_elem_min;
        if (p % 2 != 0 || p / 2 < kz_min)
            return Error{"THICKNESS_CONVERGENCE_INVALID_LEVELS",
                         "layer=" + std::to_string(li) + " P=" + std::to_string(p) +
                             " min=" + std::to_string(kz_min)};
        if (p > std::numeric_limits<Local>::max() / 2 || !std::in_range<Local>(li))
            return Error{"grid", "local int32 capacity exceeded"};
        plan.kz[0].push_back(p / 2);
        plan.kz[1].push_back(p);
        plan.kz[2].push_back(2 * p);
        if (layer.grading != 1 && plan.grading_unity) {
            plan.grading_unity = false;
            plan.first_nonunit_grading_layer = static_cast<Local>(li);
        }
    }
    if (!multiply_count(options.cell_budget, 2, plan.cell_budget[2]))
        return count_capacity();
    plan.cell_budget[0] = options.cell_budget / 2 + options.cell_budget % 2;
    plan.cell_budget[1] = options.cell_budget;
    plan.levels = options.levels;
    if (options.levels != 0) {
        // Validate through upstream planning at the first executable level. Validating
        // production here would reject its budget before the required coarse visit.
        auto coarse = production;
        for (std::size_t li = 0; li < coarse.layers.size(); ++li)
            coarse.layers[li].n_elem_min = plan.kz[0][li];
        auto coarse_options = options;
        // Only input validation is needed, not candidates for unused depths. Start
        // with a small validation budget to bound padding work, growing it only on
        // budget errors up to the caller's exact coarse budget. Actual build and
        // report budgets remain unchanged.
        coarse_options.cell_budget = 1;
        for (;;) {
            auto validated = hierarchy_candidates(coarse, coarse_options);
            if (validated)
                break;
            if (validated.error().path != "cell_budget" ||
                coarse_options.cell_budget == plan.cell_budget[0])
                return validated.error();
            coarse_options.cell_budget += std::min(
                coarse_options.cell_budget, plan.cell_budget[0] - coarse_options.cell_budget);
        }
    } else {
        auto candidates = hierarchy_candidates(production, options);
        if (!candidates)
            return candidates.error();
        std::size_t nz = 0;
        for (const auto p : plan.kz[1]) {
            if (static_cast<std::size_t>(p) > std::numeric_limits<std::size_t>::max() - nz)
                return count_capacity();
            nz += static_cast<std::size_t>(p);
        }
        plan.levels =
            select_levels(candidates.value(), nz, options.ranks, options.coarse_eq_cap).L + 1;
    }
    return plan;
}
Expected<ThicknessSequenceReport> for_each_thickness_level(const StackModel& production,
                                                           const GridOptions& options,
                                                           Local kz_min,
                                                           const ThicknessLevelVisitor& visitor) {
    return sequence(production, options, kz_min, visitor, [](const auto& stack, const auto& o) {
        return build_tensor_grid(stack, o);
    });
}
Expected<ThicknessSequenceReport> for_each_thickness_level(const StackModel& production,
                                                           const GridOptions& options,
                                                           Local kz_min,
                                                           const Polyset& polyset,
                                                           const ThicknessLevelVisitor& visitor) {
    return sequence(production, options, kz_min, visitor, [&](const auto& stack, const auto& o) {
        return build_tensor_grid(stack, o, polyset);
    });
}
} // namespace chipcae::mesh
