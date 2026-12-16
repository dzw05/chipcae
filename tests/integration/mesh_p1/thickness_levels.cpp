#include "chipcae/mesh/background/thickness_levels.hpp"

#include "support.hpp"
#include "thickness_levels_detail.hpp"

#ifdef CHIPCAE_TEST_JSONCONS
#include "chipcae/mesh/cut/cut_stats.hpp"
#include "chipcae/mesh/cut/outline_cut.hpp"
#include "chipcae/mesh/cut/region_cut.hpp"
#endif
#ifdef CHIPCAE_ENABLE_KOKKOS
#include <Kokkos_Core.hpp>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <limits>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace chipcae::mesh;
using chipcae::Index;
using chipcae::Real;
using k1::expect;

void check(bool condition, const std::string& message) {
    expect(condition, message.c_str());
}
template <class T>
T value(Expected<T> result, const std::string& label) {
    if (!result)
        check(false, label + ": " + result.error().path + ": " + result.error().reason);
    return std::move(result.value());
}
template <class T>
void error(const Expected<T>& result, const std::string& path, const std::string& reason) {
    expect(!result, "expected failure");
    check(result.error().path == path,
          "error path: expected " + path + ", got " + result.error().path);
    check(result.error().reason == reason,
          "error reason: expected " + reason + ", got " + result.error().reason);
}
void near(Real actual, Real expected, Real absolute, Real relative, const char* label) {
    check(std::isfinite(actual) &&
              std::abs(actual - expected) <= absolute + relative * std::abs(expected),
          label);
}
void volume(Real actual, Real expected) {
    near(actual, expected, 0, k1::threshold("cut_volume_relative"), "analytic volume conservation");
}
std::pair<StackModel, HexMeshArrays> report_fixture() {
    StackModel stack;
    Layer layer;
    layer.thickness = 1;
    layer.n_elem_min = 1;
    layer.material = "organic";
    stack.layers.push_back(layer);
    HexMeshArrays mesh;
    mesh.axes = {{{0, 1}, {0, 1}, {0, 1}}};
    mesh.vertices = {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 0, 1, 1, 0, 1, 1, 1, 1, 0, 1, 1};
    mesh.hex = {0, 1, 2, 3, 4, 5, 6, 7};
    mesh.node_layer.assign(8, 0);
    return {std::move(stack), std::move(mesh)};
}
template <class Mutate>
void malformed_report(Mutate mutate, const std::string& reason) {
    auto [stack, mesh] = report_fixture();
    mutate(mesh);
    error(detail::thickness_level_report(stack, mesh, 0, 1), "grid", reason);
}
GridOptions options() {
    GridOptions o;
    o.nx = o.ny = 2;
    o.levels = 1;
    o.ranks = 1;
    o.cell_budget = 50000;
    o.max_ratio = 5;
    o.snap_tol = 1e-14;
    return o;
}
struct Board {
    StackModel stack;
    Local minimum;
    std::array<std::vector<Local>, 3> kz;
};
Board board(bool a) {
    Board b;
    b.minimum = a ? 2 : 4;
    b.kz = a ? std::array<std::vector<Local>, 3>{{{2, 3, 4}, {4, 6, 8}, {8, 12, 16}}}
             : std::array<std::vector<Local>, 3>{{{4, 4, 4}, {8, 8, 8}, {16, 16, 16}}};
    b.stack.id = a ? "synthetic-A" : "synthetic-B";
    b.stack.outline.box =
        a ? std::array<Real, 4>{0, 0, 2e-2, 1.5e-2} : std::array<Real, 4>{0, 0, 5.6e-2, 4.4e-2};
    const std::array<Real, 3> thickness =
        a ? std::array<Real, 3>{4e-4, 3e-4, 1e-4} : std::array<Real, 3>{1e-3, 5e-4, 5e-4};
    constexpr std::array names{"base", "mid", "top"};
    for (std::size_t i = 0; i < 3; ++i) {
        Layer layer;
        layer.name = names[i];
        layer.kind = "Explicit";
        layer.material = "organic";
        layer.thickness = thickness[i];
        layer.n_elem_min = b.kz[1][i];
        if (a && i == 1) {
            layer.material.clear();
            layer.regions.push_back(
                {"insert", "silicon", "insert", {{5e-3, 4e-3, 1.5e-2, 1.1e-2}, {}}});
        }
        b.stack.layers.push_back(layer);
    }
    return b;
}
std::vector<Real> interfaces(const StackModel& s) {
    std::vector<Real> z{0};
    for (const auto& layer : s.layers)
        z.push_back(z.back() + layer.thickness);
    return z;
}
std::vector<Local> divisions(const HexMeshArrays& mesh, const StackModel& s) {
    const auto z = interfaces(s);
    std::vector<Local> counts(s.layers.size());
    for (std::size_t k = 1; k < mesh.axes[2].size(); ++k) {
        const Real center = (mesh.axes[2][k - 1] + mesh.axes[2][k]) / 2;
        const auto it = std::upper_bound(z.begin(), z.end(), center);
        expect(it != z.begin() && it != z.end(), "z interval center belongs to an analytic layer");
        ++counts[static_cast<std::size_t>(it - z.begin() - 1)];
    }
    return counts;
}
std::vector<Real> layer_volumes(const HexMeshArrays& mesh, const StackModel& s) {
    const auto z = interfaces(s);
    std::vector<Real> volumes(s.layers.size());
    expect(mesh.hex.size() % 8 == 0, "complete hex connectivity");
    for (std::size_t e = 0; e < mesh.hex.size() / 8; ++e) {
        std::array<Real, 3> lo, hi;
        lo.fill(std::numeric_limits<Real>::infinity());
        hi.fill(-std::numeric_limits<Real>::infinity());
        for (std::size_t n = 0; n < 8; ++n) {
            const auto node = static_cast<std::size_t>(mesh.hex[8 * e + n]);
            for (std::size_t axis = 0; axis < 3; ++axis) {
                lo[axis] = std::min(lo[axis], mesh.vertices[3 * node + axis]);
                hi[axis] = std::max(hi[axis], mesh.vertices[3 * node + axis]);
            }
        }
        const auto it = std::upper_bound(z.begin(), z.end(), (lo[2] + hi[2]) / 2);
        expect(it != z.begin() && it != z.end(), "element center belongs to analytic layer");
        volumes[static_cast<std::size_t>(it - z.begin() - 1)] +=
            (hi[0] - lo[0]) * (hi[1] - lo[1]) * (hi[2] - lo[2]);
    }
    return volumes;
}
std::vector<Real> analytic_volumes(const StackModel& s) {
    const auto& box = s.outline.box;
    std::vector<Real> result;
    for (const auto& l : s.layers) {
        const auto& r = l.material.empty() ? l.regions.front().footprint.box : box;
        result.push_back((r[2] - r[0]) * (r[3] - r[1]) * l.thickness);
    }
    return result;
}

// Derive expected columns from input feature intervals and the requested minimum.
// Segment counts use the actual input doubles and plan_axes' nearest-integer rule:
// q = width / spacing; a quotient within 64*eps*max(1, q) of an integer rounds to it,
// otherwise ceil(q). A's eastern interval q = 2.0000000000000004 is such roundoff.
// No built mesh or report supplies any expected count or width.
struct AnalyticXY {
    Index columns = 1, region_columns = 1;
    std::array<Real, 2> minimum{}, maximum{};
};
AnalyticXY analytic_xy(const StackModel& s, const GridOptions& o) {
    AnalyticXY result;
    for (std::size_t axis = 0; axis < 2; ++axis) {
        const auto& box = s.outline.box;
        std::vector<Real> lines{box[axis], box[axis + 2]};
        const bool region = !s.layers[1].regions.empty();
        if (region) {
            const auto& r = s.layers[1].regions.front().footprint.box;
            lines.insert(lines.end(), {r[axis], r[axis + 2]});
        }
        std::sort(lines.begin(), lines.end());
        const auto minimum = axis == 0 ? o.nx : o.ny;
        Real spacing = box[axis + 2] - box[axis];
        for (std::size_t i = 1; i < lines.size(); ++i)
            spacing = std::min(spacing, (lines[i] - lines[i - 1]) / minimum);
        Index count = 0, retained = 0;
        result.minimum[axis] = std::numeric_limits<Real>::infinity();
        for (std::size_t i = 1; i < lines.size(); ++i) {
            const Real width = lines[i] - lines[i - 1];
            const Real q = width / spacing;
            const Real nearest = std::round(q);
            const Real rounded =
                std::abs(q - nearest) <=
                        64 * std::numeric_limits<Real>::epsilon() * std::max(Real(1), std::abs(q))
                    ? nearest
                    : std::ceil(q);
            const auto n = std::max(Index(minimum), static_cast<Index>(rounded));
            count += n;
            if (!region || i == 2)
                retained += n;
            result.minimum[axis] = std::min(result.minimum[axis], width / static_cast<Real>(n));
            result.maximum[axis] = std::max(result.maximum[axis], width / static_cast<Real>(n));
        }
        result.columns *= count;
        result.region_columns *= retained;
    }
    return result;
}
void same_mesh(const HexMeshArrays& a, const HexMeshArrays& b) {
    // Exact equality is required by the brief for these compatibility fields.
    expect(a.vertices == b.vertices, "production vertices exactly equal");
    expect(a.hex == b.hex, "production connectivity exactly equal");
    expect(a.attribute == b.attribute, "production attributes exactly equal");
    expect(a.partitioning == b.partitioning, "production partitioning exactly equal");
    expect(a.elem_gid == b.elem_gid, "production element GIDs exactly equal");
    expect(a.axes == b.axes, "production axes exactly equal");
    expect(a.grid_report.levels == b.grid_report.levels, "production grid levels equal");
}

void plan_exact(const Board& b) {
    const auto o = options();
    const auto p = value(plan_thickness_levels(b.stack, o, b.minimum), "plan_exact: valid plan");
    expect(p.kz == b.kz, "plan_exact: all three analytic kz arrays");
    expect(p.cell_budget == std::array<Index, 3>{25000, 50000, 100000}, "plan_exact: budgets");
    expect(p.levels == 1, "plan_exact: explicit levels pinned");
    expect(p.grading_unity, "plan_exact: unity grading");
    expect(p.first_nonunit_grading_layer == -1, "plan_exact: no nonunit layer");
    auto automatic = o;
    automatic.levels = 0;
    const auto direct = value(build_tensor_grid(b.stack, automatic), "automatic production");
    const auto plan = value(plan_thickness_levels(b.stack, automatic, b.minimum), "automatic plan");
    expect(plan.levels == direct.grid_report.levels, "automatic levels equal direct production");
}
void visit_order_and_report(const Board& b) {
    std::vector<int> visited;
    const auto report =
        value(for_each_thickness_level(
                  b.stack,
                  options(),
                  b.minimum,
                  [&](const ThicknessLevelReport& r, HexMeshArrays& mesh) -> Expected<bool> {
                      visited.push_back(r.level);
                      expect(r.level >= 0 && r.level < 3, "visitor fixed level range");
                      const auto i = static_cast<std::size_t>(r.level);
                      expect(r.kz == b.kz[i] && divisions(mesh, b.stack) == b.kz[i],
                             "visitor actual planned kz");
                      expect(r.cells == static_cast<Index>(mesh.hex.size() / 8),
                             "report cells from connectivity");
                      expect(r.void_cells == mesh.grid_report.void_cells, "report void count");
                      expect(r.grid_levels == mesh.grid_report.levels, "report actual grid levels");
                      expect(r.h_z_min.size() == 3 && r.h_z_max.size() == 3,
                             "per-layer width report lengths");
                      for (std::size_t l = 0; l < 3; ++l) {
                          const auto expected = b.stack.layers[l].thickness / b.kz[i][l];
                          near(r.h_z_min[l], expected, 1e-16, 1e-12, "uniform minimum dz");
                          near(r.h_z_max[l], expected, 1e-16, 1e-12, "uniform maximum dz");
                      }
                      return true;
                  }),
              "visit_order_and_report: sequence succeeds");
    expect(visited == std::vector<int>{0, 2, 1}, "visitor order exactly 0,2,1");
    constexpr std::array<Real, 3> scales{0.5, 1, 2};
    for (std::size_t i = 0; i < 3; ++i) {
        const auto& r = report.levels[i];
        expect(r.level == static_cast<int>(i), "reports stored in fixed level order");
        expect(r.scale == scales[i], "exact binary scale");
        expect(r.kz == b.kz[i], "returned report kz");
        expect(r.cell_budget == report.plan.cell_budget[i], "report budget matches plan");
        expect(r.grid_levels == report.plan.levels, "report levels pinned to plan");
    }
}
void interfaces_nested(const Board& b) {
    std::array<std::vector<Real>, 3> axes;
    value(for_each_thickness_level(
              b.stack,
              options(),
              b.minimum,
              [&](const ThicknessLevelReport& r, HexMeshArrays& mesh) -> Expected<bool> {
                  axes[static_cast<std::size_t>(r.level)] = mesh.axes[2];
                  return true;
              }),
          "interfaces_nested: sequence succeeds");
    const auto expected = interfaces(b.stack);
    std::array<std::vector<Real>, 3> boundaries;
    for (std::size_t i = 0; i < 3; ++i) {
        const auto nz = std::accumulate(b.kz[i].begin(), b.kz[i].end(), std::size_t{0});
        expect(axes[i].size() == nz + 1, "exact z node count");
        std::size_t k = 0;
        boundaries[i].push_back(axes[i][0]);
        for (const auto count : b.kz[i]) {
            k += static_cast<std::size_t>(count);
            boundaries[i].push_back(axes[i][k]);
        }
        for (std::size_t l = 0; l < expected.size(); ++l)
            near(boundaries[i][l],
                 expected[l],
                 1e-14 * expected.back(),
                 0,
                 "analytic layer interface");
    }
    expect(boundaries[0] == boundaries[1] && boundaries[1] == boundaries[2],
           "interfaces exactly equal");
    for (std::size_t i = 0; i < 2; ++i)
        for (std::size_t k = 0; k < axes[i].size(); ++k)
            near(axes[i][k], axes[i + 1][2 * k], 1e-13 * expected.back(), 0, "nested z nodes");
}
void inplane_and_production(const Board& b) {
    // Only this compatibility case retains meshes, to compare the required arrays.
    for (const bool automatic : {false, true}) {
        auto o = options();
        o.levels = automatic ? 0 : 1;
        const auto direct = value(build_tensor_grid(b.stack, o), "direct production");
        std::array<HexMeshArrays, 3> snapshots;
        const auto result =
            value(for_each_thickness_level(
                      b.stack,
                      o,
                      b.minimum,
                      [&](const ThicknessLevelReport& r, HexMeshArrays& mesh) -> Expected<bool> {
                          snapshots[static_cast<std::size_t>(r.level)] = mesh;
                          return true;
                      }),
                  "inplane_unchanged_and_level1_is_production: sequence succeeds");
        same_mesh(snapshots[1], direct);
        expect(result.plan.levels == direct.grid_report.levels, "plan production hierarchy");
        for (std::size_t i = 0; i < 3; ++i) {
            expect(snapshots[i].axes[0] == snapshots[1].axes[0], "exact X axes");
            expect(snapshots[i].axes[1] == snapshots[1].axes[1], "exact Y axes");
            expect(snapshots[i].grid_report.level_axes == snapshots[1].grid_report.level_axes,
                   "exact level axes");
            expect(snapshots[i].grid_report.padding == snapshots[1].grid_report.padding,
                   "exact padding");
            expect(snapshots[i].grid_report.levels == result.plan.levels, "all grid levels pinned");
            expect(result.levels[i].h_xy_min == result.levels[1].h_xy_min &&
                       result.levels[i].h_xy_max == result.levels[1].h_xy_max,
                   "exact XY report extrema");
        }
        if (automatic) {
            o.levels = result.plan.levels;
            value(for_each_thickness_level(
                      b.stack,
                      o,
                      b.minimum,
                      [&](const ThicknessLevelReport& r, HexMeshArrays& mesh) -> Expected<bool> {
                          same_mesh(mesh, snapshots[static_cast<std::size_t>(r.level)]);
                          return true;
                      }),
                  "explicitly pinned sequence");
        }
    }
}
void accounted_invariant(const Board& b) {
    const auto o = options();
    const auto xy = analytic_xy(b.stack, o);
    std::array<int, 3> visits{};
    value(for_each_thickness_level(
              b.stack,
              o,
              b.minimum,
              [&](const ThicknessLevelReport& r, HexMeshArrays&) -> Expected<bool> {
                  expect(r.level >= 0 && r.level < 3, "accounted invariant level range");
                  const auto i = static_cast<std::size_t>(r.level);
                  ++visits[i];
                  const auto& kz = b.kz[i];
                  const Index dense = xy.columns * (kz[0] + kz[1] + kz[2]);
                  const Index retained = xy.columns * (kz[0] + kz[2]) + xy.region_columns * kz[1];
                  expect(r.cells + r.void_cells <= r.dense_cells,
                         "cells plus void cells do not exceed dense cells");
                  expect(r.dense_cells == dense, "accounted invariant analytic dense count");
                  expect(r.cells == retained, "accounted invariant analytic retained count");
                  if (b.stack.layers[1].material.empty())
                      expect(r.void_cells == (xy.columns - xy.region_columns) * kz[1],
                             "board A void count equals outside-region columns times mid kz");
                  else
                      expect(r.void_cells == 0, "board B has no void cells");
                  return true;
              }),
          "accounted_invariant: sequence succeeds");
    expect(visits == std::array<int, 3>{1, 1, 1}, "accounted invariant visits all three levels");
}
void counts_and_cost(const Board& b) {
    const auto xy = analytic_xy(b.stack, options());
    const auto report = value(
        for_each_thickness_level(
            b.stack,
            options(),
            b.minimum,
            [&](const ThicknessLevelReport& r, HexMeshArrays& mesh) -> Expected<bool> {
                const auto i = static_cast<std::size_t>(r.level);
                const Index nz = std::accumulate(b.kz[i].begin(), b.kz[i].end(), Index{0});
                const Index dense = xy.columns * nz;
                const Index retained =
                    xy.columns * (b.kz[i][0] + b.kz[i][2]) + xy.region_columns * b.kz[i][1];
                expect(r.dense_cells == dense, "analytic dense count from input feature intervals");
                expect(r.cells == retained, "analytic retained columns times layer divisions");
                expect(r.void_cells == dense - retained, "analytic mid-layer void columns");
                expect(r.cells + r.void_cells == r.dense_cells, "retained plus void equals dense");
                expect(r.dense_cells == static_cast<Index>((mesh.axes[0].size() - 1) *
                                                           (mesh.axes[1].size() - 1) *
                                                           (mesh.axes[2].size() - 1)),
                       "axis interval product");
                for (std::size_t axis = 0; axis < 2; ++axis) {
                    near(r.h_xy_min[axis],
                         xy.minimum[axis],
                         1e-16,
                         1e-12,
                         "analytic XY minimum width");
                    near(r.h_xy_max[axis],
                         xy.maximum[axis],
                         1e-16,
                         1e-12,
                         "analytic XY maximum width");
                }
                return true;
            }),
        "counts_and_cost: sequence succeeds");
    const auto& r = report.levels;
    expect(2 * r[0].cells == r[1].cells && r[2].cells == 2 * r[1].cells,
           "exact retained count ratios");
    expect(2 * r[0].void_cells == r[1].void_cells && r[2].void_cells == 2 * r[1].void_cells,
           "exact void count ratios");
    expect(report.total_cells == r[0].cells + r[1].cells + r[2].cells, "sum of level cells");
    expect(report.total_cells == 7 * r[0].cells, "total equals seven coarse counts");
    expect(report.cost_ratio == 3.5, "exact cost ratio 3.5");
}
void volume_conserved(const Board& b) {
    const auto expected = analytic_volumes(b.stack);
    const auto total = std::accumulate(expected.begin(), expected.end(), Real{0});
    std::array<std::vector<Real>, 3> measured;
    const auto report =
        value(for_each_thickness_level(
                  b.stack,
                  options(),
                  b.minimum,
                  [&](const ThicknessLevelReport& r, HexMeshArrays& mesh) -> Expected<bool> {
                      auto& volumes = measured[static_cast<std::size_t>(r.level)];
                      volumes = layer_volumes(mesh, b.stack);
                      for (std::size_t l = 0; l < expected.size(); ++l)
                          volume(volumes[l], expected[l]);
                      volume(std::accumulate(volumes.begin(), volumes.end(), Real{0}), total);
                      volume(r.background_volume, total);
                      return true;
                  }),
              "volume_conserved: sequence succeeds");
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = i + 1; j < 3; ++j) {
            volume(report.levels[i].background_volume, report.levels[j].background_volume);
            for (std::size_t l = 0; l < expected.size(); ++l)
                volume(measured[i][l], measured[j][l]);
        }
}
void invalid_levels(std::vector<Local> counts, Local minimum, const std::string& reason) {
    auto b = board(true);
    b.stack.layers.resize(counts.size());
    for (std::size_t l = 0; l < counts.size(); ++l)
        b.stack.layers[l].n_elem_min = counts[l];
    error(plan_thickness_levels(b.stack, options(), minimum),
          "THICKNESS_CONVERGENCE_INVALID_LEVELS",
          reason);
    int calls = 0;
    const auto result = for_each_thickness_level(
        b.stack,
        options(),
        minimum,
        [&](const ThicknessLevelReport&, HexMeshArrays&) -> Expected<bool> {
            ++calls;
            return true;
        });
    error(result, "THICKNESS_CONVERGENCE_INVALID_LEVELS", reason);
    expect(calls == 0, "invalid plan never invokes visitor");
}
void no_silent_downgrade() {
    const auto b = board(false);
    auto o = options();
    const auto direct = value(build_tensor_grid(b.stack, o), "budget calibration only");
    const auto dense = static_cast<Index>(
        (direct.axes[0].size() - 1) * (direct.axes[1].size() - 1) * (direct.axes[2].size() - 1));
    expect(dense % 2 == 0, "production calibration dense count even");
    o.cell_budget = dense - 1;
    std::vector<int> visits;
    const auto result = for_each_thickness_level(
        b.stack,
        o,
        b.minimum,
        [&](const ThicknessLevelReport& r, HexMeshArrays& mesh) -> Expected<bool> {
            visits.push_back(r.level);
            expect(r.kz == b.kz[static_cast<std::size_t>(r.level)], "no planned downgrade");
            expect(divisions(mesh, b.stack) == r.kz, "no actual downgrade");
            expect(r.cell_budget == dense / 2, "odd-budget ceil exactly fits coarse grid");
            return true;
        });
    error(result,
          "cell_budget",
          "requested xyz resolution exceeds budget; revise nx/ny/n_elem_min explicitly");
    expect(visits == std::vector<int>{0}, "only coarse visitor before fine budget failure");
}
void visitor_error() {
    const auto b = board(false);
    std::vector<int> visits;
    const auto result = for_each_thickness_level(
        b.stack,
        options(),
        b.minimum,
        [&](const ThicknessLevelReport& r, HexMeshArrays&) -> Expected<bool> {
            visits.push_back(r.level);
            return Error{"sentinel/path", "sentinel visitor reason"};
        });
    error(result, "sentinel/path", "sentinel visitor reason");
    expect(visits == std::vector<int>{0}, "visitor error stops after one coarse callback");
}
void visitor_false() {
    const auto b = board(false);
    std::vector<int> visits;
    value(for_each_thickness_level(
              b.stack,
              options(),
              b.minimum,
              [&](const ThicknessLevelReport& r, HexMeshArrays&) -> Expected<bool> {
                  visits.push_back(r.level);
                  return false;
              }),
          "visitor_false: false value continues");
    expect(visits == std::vector<int>{0, 2, 1}, "false visitor visits all levels");
}
void grading_flag() {
    auto b = board(false);
    b.stack.layers[1].grading = 1.1;
    const auto plan =
        value(plan_thickness_levels(b.stack, options(), b.minimum), "grading_flag: valid plan");
    expect(!plan.grading_unity && plan.first_nonunit_grading_layer == 1,
           "first nonuniform layer flagged");
    expect(plan.kz == b.kz, "grading does not change plan counts");
    std::vector<int> visits;
    value(for_each_thickness_level(
              b.stack,
              options(),
              b.minimum,
              [&](const ThicknessLevelReport& r, HexMeshArrays& mesh) -> Expected<bool> {
                  visits.push_back(r.level);
                  expect(divisions(mesh, b.stack) == b.kz[static_cast<std::size_t>(r.level)],
                         "graded divisions preserved");
                  return true;
              }),
          "grading_flag: graded sequence succeeds");
    expect(visits == std::vector<int>{0, 2, 1}, "all graded levels built");
}
void cap_forwarded() {
    const auto b = board(false);
    auto o = options();
    o.nx = o.ny = 32;
    o.cell_budget = 1000000;
    o.levels = 0;
    std::array<Local, 2> selected{};
    constexpr std::array caps{std::numeric_limits<std::size_t>::max(), std::size_t{1}};
    for (std::size_t i = 0; i < caps.size(); ++i) {
        o.coarse_eq_cap = caps[i];
        const auto direct = value(build_tensor_grid(b.stack, o), "cap-sensitive production");
        selected[i] = direct.grid_report.levels;
    }
    expect(selected[0] != selected[1], "fixture distinguishes capped and uncapped hierarchies");
    for (std::size_t i = 0; i < caps.size(); ++i) {
        o.coarse_eq_cap = caps[i];
        const auto plan = value(plan_thickness_levels(b.stack, o, b.minimum), "cap-sensitive plan");
        expect(plan.levels == selected[i], "coarse_eq_cap forwarded to production selection");
    }
    o.levels = 3;
    for (const auto cap : caps) {
        o.coarse_eq_cap = cap;
        const auto plan =
            value(plan_thickness_levels(b.stack, o, b.minimum), "explicit hierarchy plan");
        expect(plan.levels == 3, "explicit hierarchy bypasses automatic cap selection");
    }
}
void boundary_existing(StackModel s,
                       GridOptions o,
                       const std::string& path,
                       const std::string& reason) {
    error(build_tensor_grid(s, o), path, reason); // Confirm the upstream contract independently.
    error(plan_thickness_levels(s, o, 2), path, reason);
    int calls = 0;
    const auto result = for_each_thickness_level(
        s, o, 2, [&](const ThicknessLevelReport&, HexMeshArrays&) -> Expected<bool> {
            ++calls;
            return true;
        });
    error(result, path, reason);
    expect(calls == 0, "invalid inputs fail before visitor");
}
void polyset_forwarded() {
    auto b = board(false);
    CopperSpec copper;
    copper.metal = "copper";
    copper.polygons = CopperPolygons{"unused.polyset", "required-layer"};
    b.stack.layers[0].copper = copper;
    Polyset polyset;
    polyset.dbu_m = 1e-6;
    polyset.layers.push_back({"different-layer", {0, 4}, {0, 0, 1, 0, 1, 1, 0, 1}});
    const auto o = options();
    error(build_tensor_grid(b.stack, o, polyset),
          "copper",
          "polyset does not contain layer required-layer");
    int calls = 0;
    const auto result = for_each_thickness_level(
        b.stack,
        o,
        b.minimum,
        polyset,
        [&](const ThicknessLevelReport&, HexMeshArrays&) -> Expected<bool> {
            ++calls;
            return true;
        });
    error(result, "copper", "polyset does not contain layer required-layer");
    expect(calls == 0, "polyset build error stops sequence");
}
void polyset_sequence() {
    const auto b = board(false);
    const auto o = options();
    Polyset polyset;
    polyset.dbu_m = 1e-6;
    polyset.layers.push_back({"unused-layer", {0, 4}, {0, 0, 1, 0, 1, 1, 0, 1}});
    const auto direct =
        value(build_tensor_grid(b.stack, o, polyset), "direct production with polyset");
    std::vector<int> visits;
    const auto result =
        value(for_each_thickness_level(
                  b.stack,
                  o,
                  b.minimum,
                  polyset,
                  [&](const ThicknessLevelReport& r, HexMeshArrays& mesh) -> Expected<bool> {
                      visits.push_back(r.level);
                      expect(divisions(mesh, b.stack) == b.kz[static_cast<std::size_t>(r.level)],
                             "polyset overload actual planned divisions");
                      if (r.level == 1)
                          same_mesh(mesh, direct);
                      return false;
                  }),
              "polyset overload succeeds and false continues");
    expect(visits == std::vector<int>{0, 2, 1}, "polyset overload visitor order");
    expect(result.plan.kz == b.kz, "polyset overload planned divisions");
}
void all_void_sequence(bool with_polyset, Local levels) {
    auto b = board(false);
    for (auto& layer : b.stack.layers) {
        layer.material.clear();
        layer.regions.clear();
    }
    auto o = options();
    o.levels = levels;
    std::vector<int> visits;
    const ThicknessLevelVisitor visitor = [&](const ThicknessLevelReport& r,
                                              HexMeshArrays& mesh) -> Expected<bool> {
        visits.push_back(r.level);
        expect(mesh.hex.empty(), "all-void mesh retains no cells");
        expect(r.cells == 0 && r.dense_cells > 0 && r.void_cells == r.dense_cells,
               "all dense cells are void");
        expect(r.kz == b.kz[static_cast<std::size_t>(r.level)], "all-void planned divisions");
        volume(r.background_volume, 0);
        return true;
    };
    const auto report =
        value(with_polyset ? for_each_thickness_level(b.stack, o, b.minimum, Polyset{}, visitor)
                           : for_each_thickness_level(b.stack, o, b.minimum, visitor),
              "all-void sequence succeeds");
    expect(visits == std::vector<int>{0, 2, 1}, "all-void sequence visits every level in order");
    expect(report.total_cells == 0, "all-void sequence total cells");
    near(report.cost_ratio, 0, 1e-10, 0, "all-void cost ratio is finite and zero");
}

#ifdef CHIPCAE_TEST_JSONCONS
void cut_cell_lid() {
    using namespace chipcae::mesh::cut;
    const std::filesystem::path root{K1_ROOT};
    auto stack = value(load_stack(root / "tests/fixtures/mesh/step_ring_chamfer_lid.stack.json",
                                  root / "schema/stack-0.2.schema.json"),
                       "load ring-lid fixture");
    for (auto& layer : stack.layers)
        layer.n_elem_min = 4;
    auto bounding = stack;
    bounding.outline.polygon.clear();
    auto o = options();
    o.max_ratio = 10;
    CutOptions co;
    co.quad_degree = 6;
    co.export_polyhedra = false;
    co.keep_void = false;
    co.snap_phi = k1::threshold("snap_phi");
    co.small_sub_vf = k1::threshold("small_sub_vf");
    constexpr std::array<const char*, 3> names{"substrate", "stiffener", "lid"};
    // Rectangle, square annulus, and rectangle minus four right chamfer triangles.
    constexpr std::array<Real, 3> expected{.056 * .044 * .001,
                                           (.04 * .04 - .03 * .03) * .0005,
                                           (.056 * .044 - 2 * .002 * .002) * .0005};
    std::array<std::size_t, 3> cuts{};
    std::array<Real, 3> lids{};
    std::vector<int> visits;
    const auto report = value(
        for_each_thickness_level(
            bounding,
            o,
            2,
            [&](const ThicknessLevelReport& r, HexMeshArrays& mesh) -> Expected<bool> {
                visits.push_back(r.level);
                const auto i = static_cast<std::size_t>(r.level);
                const std::vector<Local> expected_kz(stack.layers.size(),
                                                     static_cast<Local>(2U << i));
                expect(divisions(mesh, bounding) == expected_kz, "cut actual planned divisions");
                const auto before = static_cast<Index>(mesh.hex.size() / 8);
                // Validate all four corners before region planes or any volume assertion.
                for (const std::size_t axis : {std::size_t{0}, std::size_t{1}}) {
                    const auto& a = mesh.axes[axis];
                    expect(a.size() >= 2, "corner axis length");
                    for (const auto width : {a[1] - a.front(), a.back() - a[a.size() - 2]})
                        expect(std::isfinite(width) && width > 0, "positive finite corner width");
                }
                const auto planes = value(region_cut_planes(stack, mesh), "region cut planes");
                auto result = value(apply_outline_cut(mesh, stack.outline, co, planes),
                                    "mutable outline cut");
                expect(result.has_value(), "lid retains cut geometry");
                const auto& cut = *result;
                cuts[i] = cut.cut_elem.size();
                expect(cuts[i] > 0, "nonzero lid cut count");
                const auto stats = value(cut_stats(mesh, cut), "cut statistics");
                for (std::size_t body = 0; body < 3; ++body) {
                    const auto id = mesh.attr_table.bodies.at(names[body]);
                    const auto measured = stats.body_volume.at(id);
                    volume(measured, expected[body]);
                    if (body == 2)
                        lids[i] = measured;
                }
                volume(stats.solid_volume, 4.042e-6);
                expect(r.cells == before, "report computed before mutable visitor cut");
                return true;
            }),
        "cut_cell_lid: sequence succeeds");
    expect(visits == std::vector<int>{0, 2, 1}, "cut visitor order");
    expect(2 * cuts[0] == cuts[1] && cuts[2] == 2 * cuts[1], "exact cut count ratios");
    for (std::size_t i = 0; i < 3; ++i) {
        expect(report.levels[i].kz ==
                   std::vector<Local>(stack.layers.size(), static_cast<Local>(2U << i)),
               "cut planned kz");
        for (std::size_t j = i + 1; j < 3; ++j)
            volume(lids[i], lids[j]);
    }
}
#endif
} // namespace

int main(int argc, char** argv) {
#ifdef CHIPCAE_ENABLE_KOKKOS
    Kokkos::ScopeGuard kokkos(argc, argv);
#endif
    int failures = 0;
    const auto run = [&](const std::string& name, auto test) {
        try {
            test();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& e) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << e.what() << '\n';
        }
    };
    if (argc == 2 && std::string(argv[1]) == "cut") {
#ifdef CHIPCAE_TEST_JSONCONS
        run("cut_cell_lid", cut_cell_lid);
#else
        std::cerr << "cut requires a JSONCONS-enabled test build\n";
        return 1;
#endif
    } else {
        expect(argc == 1, "expected no arguments or cut");
        run("report_arrays/valid", [] {
            const auto [stack, mesh] = report_fixture();
            const auto report =
                value(detail::thickness_level_report(stack, mesh, 0, 1), "unit cube report");
            expect(report.cells == 1 && report.dense_cells == 1 && report.void_cells == 0,
                   "unit cube cell counts");
            expect(report.kz == std::vector<Local>{1}, "unit cube layer division");
            volume(report.background_volume, 1);
        });
        run("report_arrays/incomplete_hex", [] {
            malformed_report([](auto& mesh) { mesh.hex.pop_back(); },
                             "invalid hex connectivity length");
        });
        run("report_arrays/negative_node", [] {
            malformed_report([](auto& mesh) { mesh.hex.back() = -1; }, "vertex index out of range");
        });
        run("report_arrays/node_at_end", [] {
            malformed_report([](auto& mesh) { mesh.hex.back() = 8; }, "vertex index out of range");
        });
        run("report_arrays/incomplete_vertex", [] {
            malformed_report([](auto& mesh) { mesh.vertices.pop_back(); },
                             "vertex index out of range");
        });
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const auto name = "malformed_axes/axis" + std::to_string(axis);
            const auto reason =
                "mesh.axes[" + std::to_string(axis) + "] needs at least 2 grid lines";
            run(name + "/empty", [axis, &reason] {
                malformed_report([axis](auto& mesh) { mesh.axes[axis].clear(); }, reason);
            });
            run(name + "/one_line", [axis, &reason] {
                malformed_report([axis](auto& mesh) { mesh.axes[axis].resize(1); }, reason);
            });
        }
        run("malformed_axes/first_invalid_axis", [] {
            malformed_report(
                [](auto& mesh) {
                    mesh.axes[0].clear();
                    mesh.axes[2].clear();
                },
                "mesh.axes[0] needs at least 2 grid lines");
        });
        run("malformed_axes/first_invalid_axis1", [] {
            malformed_report(
                [](auto& mesh) {
                    mesh.axes[1].clear();
                    mesh.axes[2].clear();
                },
                "mesh.axes[1] needs at least 2 grid lines");
        });
        run("malformed_axes/one_line_before_empty", [] {
            malformed_report(
                [](auto& mesh) {
                    mesh.axes[0].resize(1);
                    mesh.axes[2].clear();
                },
                "mesh.axes[0] needs at least 2 grid lines");
        });
        run("malformed_axes/connectivity_first", [] {
            malformed_report(
                [](auto& mesh) {
                    mesh.hex.pop_back();
                    mesh.axes[2].clear();
                },
                "invalid hex connectivity length");
        });
        run("accounted_invariant/exceeds_dense", [] {
            malformed_report(
                [](auto& mesh) {
                    // Z-fast GIDs match the unit cube's existing vertex order.
                    mesh.node_gid = {0, 2, 6, 4, 1, 3, 7, 5};
                    mesh.grid_report.void_cells = 1;
                },
                "cells plus void cells exceed dense cells");
        });
        run("accounted_invariant/overflow", [] {
            auto [stack, mesh] = report_fixture();
            mesh.node_gid = {0, 2, 6, 4, 1, 3, 7, 5};
            mesh.grid_report.void_cells = std::numeric_limits<Index>::max();
            error(detail::thickness_level_report(stack, mesh, 0, 1),
                  "cell_budget",
                  "hierarchy padding exceeds capacity");
        });
        for (const bool a : {true, false}) {
            const auto b = board(a);
            const auto suffix = a ? "/A" : "/B";
            run(std::string("plan_exact") + suffix, [&] { plan_exact(b); });
            run(std::string("visit_order_and_report") + suffix, [&] { visit_order_and_report(b); });
            run(std::string("interfaces_nested") + suffix, [&] { interfaces_nested(b); });
            run(std::string("inplane_unchanged_and_level1_is_production") + suffix,
                [&] { inplane_and_production(b); });
            run(std::string("counts_and_cost") + suffix, [&] { counts_and_cost(b); });
            run(std::string("accounted_invariant") + suffix, [&] { accounted_invariant(b); });
            run(std::string("volume_conserved") + suffix, [&] { volume_conserved(b); });
        }
        run("invalid_levels/odd_mid", [] { invalid_levels({4, 5, 8}, 2, "layer=1 P=5 min=2"); });
        run("invalid_levels/odd_top", [] { invalid_levels({4, 6, 3}, 2, "layer=2 P=3 min=2"); });
        run("invalid_levels/first_odd", [] { invalid_levels({3, 5}, 2, "layer=0 P=3 min=2"); });
        run("invalid_levels/below_minimum",
            [] { invalid_levels({4, 6, 8}, 3, "layer=0 P=4 min=3"); });
        run("no_silent_downgrade", no_silent_downgrade);
        run("visitor_error", visitor_error);
        run("visitor_false_continues", visitor_false);
        run("grading_flag", grading_flag);
        run("coarse_eq_cap_forwarded", cap_forwarded);
        run("polyset_forwarded", polyset_forwarded);
        run("polyset_sequence", polyset_sequence);
        for (const bool with_polyset : {false, true})
            for (const Local levels : {0, 1})
                run("all_void/" + std::string(with_polyset ? "polyset/" : "plain/") +
                        (levels == 0 ? "automatic" : "explicit"),
                    [&] { all_void_sequence(with_polyset, levels); });
        run("grading_exact_comparison", [] {
            auto b = board(false);
            b.stack.layers[0].grading = std::nextafter(Real{1}, Real{2});
            b.stack.layers[1].grading = 1.1;
            const auto p =
                value(plan_thickness_levels(b.stack, options(), b.minimum), "exact grading flag");
            expect(!p.grading_unity && p.first_nonunit_grading_layer == 0,
                   "grading flag uses exact comparison and the first affected layer");
        });
        run("grid_minimum_passthrough", [] {
            const auto b = board(false);
            auto o = options();
            o.kz_min = 5;
            int calls = 0;
            const auto result = for_each_thickness_level(
                b.stack, o, 2, [&](const ThicknessLevelReport&, HexMeshArrays&) -> Expected<bool> {
                    ++calls;
                    return true;
                });
            error(result, "layers/kz_min", "KZ_BELOW_MIN layer=0 kz=4 min=5");
            expect(calls == 0, "caller grid floor is preserved even with a smaller method floor");
            o.kz_min = 2;
            value(for_each_thickness_level(
                      b.stack,
                      o,
                      4,
                      [&](const ThicknessLevelReport& r, HexMeshArrays& mesh) -> Expected<bool> {
                          ++calls;
                          expect(r.kz == b.kz[static_cast<std::size_t>(r.level)],
                                 "method floor does not replace planned counts");
                          mesh = {}; // A mutable visitor must not invalidate the stored report.
                          return true;
                      }),
                  "distinct method and grid floors succeed");
            expect(calls == 3, "all levels survive destructive visitor mutation");
        });
        run("division_overflow", [] {
            auto b = board(false);
            b.stack.layers[0].n_elem_min = std::numeric_limits<Local>::max() / 2 + 1;
            const auto result = plan_thickness_levels(b.stack, options(), 2);
            error(result, "grid", "local int32 capacity exceeded");
        });
        for (const Local minimum : {0, -1})
            run("minimum=" + std::to_string(minimum), [&] {
                error(plan_thickness_levels(board(true).stack, options(), minimum),
                      "grid",
                      "invalid options");
            });
        run("odd_budget_rounding", [] {
            auto o = options();
            o.cell_budget = 50001;
            const auto p = value(plan_thickness_levels(board(true).stack, o, 2), "odd budget plan");
            expect(p.cell_budget == std::array<Index, 3>{25001, 50001, 100002},
                   "ceil odd production budget");
        });
        run("budget_overflow", [] {
            auto o = options();
            o.cell_budget = std::numeric_limits<Index>::max() / 2 + 1;
            const auto result = plan_thickness_levels(board(true).stack, o, 2);
            expect(!result, "doubling overflow rejected");
            expect(result.error().path == "cell_budget",
                   "overflow uses cell_budget path; reason unspecified by contract");
        });
        run("largest_safe_budget", [] {
            auto o = options();
            o.cell_budget = std::numeric_limits<Index>::max() / 2;
            const auto start = std::chrono::steady_clock::now();
            const auto p =
                value(plan_thickness_levels(board(true).stack, o, 2), "largest safe budget plan");
            expect(p.cell_budget == std::array<Index, 3>{o.cell_budget / 2 + o.cell_budget % 2,
                                                         o.cell_budget,
                                                         2 * o.cell_budget},
                   "largest safely doubled budget and overflow-free ceil");
            // A tiny explicit-level plan must not pad every unused hierarchy depth.
            expect(std::chrono::steady_clock::now() - start < std::chrono::seconds(5),
                   "explicit planning time must not grow with unused cell budget");
        });
        run("empty_stack", [] {
            auto s = board(true).stack;
            s.layers.clear();
            boundary_existing(s, options(), "outline", "positive box and nonempty layers required");
        });
        run("nonpositive_thickness", [] {
            auto s = board(true).stack;
            s.layers[1].thickness = 0;
            boundary_existing(s, options(), "layers", "invalid thickness, count or grading");
        });
        run("invalid_max_ratio", [] {
            auto o = options();
            o.max_ratio = 0;
            boundary_existing(board(true).stack, o, "grid", "invalid options");
        });
        for (const Index budget : {Index{0}, Index{-1}})
            run("invalid_budget=" + std::to_string(budget), [&] {
                auto o = options();
                o.cell_budget = budget;
                boundary_existing(board(true).stack, o, "grid", "invalid options");
            });
    }
    std::cout << failures << " failing acceptance cases\n";
    return failures == 0 ? 0 : 1;
}
