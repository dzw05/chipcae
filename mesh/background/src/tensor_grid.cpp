#include "chipcae/mesh/background/tensor_grid.hpp"

#include "chipcae/mesh/background/activation.hpp"
#include "chipcae/mesh/background/column_hierarchy.hpp"
#include "chipcae/mesh/background/copper_map.hpp"
#include "chipcae/mesh/background/sfc.hpp"
#include "chipcae/par/column_extrude_partitioner.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
namespace chipcae::mesh {
Expected<Real> detail::column_partition_imbalance(
    const std::vector<std::vector<Local>>& column_ranks, std::size_t nz, int ranks) {
    if (column_ranks.empty() || column_ranks.back().empty() || nz == 0 || ranks <= 0)
        return Error{"partition", "invalid column partition dimensions"};
    std::vector<std::size_t> loads(static_cast<std::size_t>(ranks));
    for (auto rank : column_ranks.back()) {
        if (rank < 0 || rank >= ranks)
            return Error{"partition", "column rank is out of range"};
        loads[static_cast<std::size_t>(rank)] += nz;
    }
    const auto cells = column_ranks.back().size() * nz;
    const Real imbalance = Real(*std::max_element(loads.begin(), loads.end())) * ranks / cells - 1;
    if (imbalance > .25)
        return Error{"partition", "fine-cell partition imbalance exceeds 0.25"};
    return imbalance;
}
namespace {
Expected<std::vector<Local>> expand_column_partition(HexMeshArrays::GridReport& report,
                                                     std::size_t nx0,
                                                     std::size_t ny0,
                                                     std::size_t nz,
                                                     int ranks,
                                                     std::span<const std::int32_t> weights = {}) {
    try {
        const auto L = report.levels - 1;
        auto structured = par::ColumnExtrudePartitioner::partition(nx0, ny0, nz, ranks, weights);
        auto& coarse = report.column_ranks.emplace_back(nx0 * ny0);
        for (std::size_t j = 0; j < ny0; ++j)
            for (std::size_t i = 0; i < nx0; ++i)
                coarse[level0_dense(nx0, ny0, i, j)] = structured(j * nx0 + i);
        for (int l = 1; l <= L; ++l) {
            const auto parent = report.column_ranks.back();
            auto& child = report.column_ranks.emplace_back(parent.size() * 4);
            for (std::size_t d = 0; d < child.size(); ++d)
                child[d] = parent[d >> 2];
        }
        const auto& fine = report.column_ranks.back();
        std::vector<Local> result(fine.size() * nz);
        for (std::size_t d = 0; d < fine.size(); ++d)
            for (std::size_t k = 0; k < nz; ++k) {
                result[d * nz + k] = fine[d];
            }
        auto imbalance = detail::column_partition_imbalance(report.column_ranks, nz, ranks);
        if (!imbalance)
            return imbalance.error();
        report.partition_imbalance = imbalance.value();
        // TODO: Count fine-cell weights here when alpha weights are available.
        for (std::size_t l = 1; l < report.column_ranks.size(); ++l) {
            const auto nx = nx0 << l, ny = ny0 << l;
            for (std::size_t j = 0; j < ny; ++j)
                for (std::size_t i = 0; i < nx; ++i) {
                    const auto child = dense_index(nx0, ny0, l, i, j);
                    const auto parent = dense_index(nx0, ny0, l - 1, i >> 1, j >> 1);
                    if (report.column_ranks[l][child] != report.column_ranks[l - 1][parent])
                        return Error{"HIERARCHY_INVALID", "child and parent ranks differ"};
                }
        }
        for (std::size_t d = 0; d < fine.size(); ++d)
            for (std::size_t k = 1; k < nz; ++k)
                if (result[d * nz + k] != result[d * nz])
                    return Error{"COLUMN_SPLIT_ACROSS_RANKS", "column crosses ranks"};
        return result;
    } catch (const std::exception& e) {
        return Error{"partition", e.what()};
    }
}
using Point = std::array<Real, 2>;
using Polygon = std::vector<Point>;
// Coordinate-scale roundoff tolerance, shared by contact and connector ties.
Real tolerance(const Polygon& a, const Polygon& b) {
    Real scale = 0;
    for (const auto* poly : {&a, &b})
        for (auto p : *poly)
            scale = std::max({scale, std::abs(p[0]), std::abs(p[1])});
    return 64 * std::numeric_limits<Real>::epsilon() * scale;
}
Real cross(Point a, Point b, Point c) {
    return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
}
Real distance(Point p, Point a, Point b) {
    const Real dx = b[0] - a[0], dy = b[1] - a[1], length = dx * dx + dy * dy;
    const Real t =
        length == 0
            ? 0
            : std::clamp(((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / length, Real(0), Real(1));
    return std::hypot(p[0] - a[0] - t * dx, p[1] - a[1] - t * dy);
}
Real phi(Point p, const Polygon& poly) {
    Real d = std::numeric_limits<Real>::infinity();
    bool inside = false;
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const auto a = poly[j], b = poly[i];
        d = std::min(d, distance(p, a, b));
        if ((a[1] > p[1]) != (b[1] > p[1]) &&
            p[0] < (b[0] - a[0]) * (p[1] - a[1]) / (b[1] - a[1]) + a[0])
            inside = !inside;
    }
    // Closed polygon: roundoff-close edges and vertices have zero distance.
    if (d <= tolerance(poly, Polygon{p}))
        return 0;
    return inside ? -d : d;
}
Real gap(const Polygon& a, const Polygon& b, bool containment = true) {
    const Real tol = tolerance(a, b);
    Real d = std::numeric_limits<Real>::infinity();
    for (std::size_t i = 0; i < a.size(); ++i)
        for (std::size_t j = 0; j < b.size(); ++j) {
            auto p = a[i], q = a[(i + 1) % a.size()], r = b[j], s = b[(j + 1) % b.size()];
            const Real candidate = std::min(
                {distance(p, r, s), distance(q, r, s), distance(r, p, q), distance(s, p, q)});
            if (candidate <= tol ||
                (cross(p, q, r) * cross(p, q, s) < 0 && cross(r, s, p) * cross(r, s, q) < 0))
                return 0;
            d = std::min(d, candidate);
        }
    if (containment && (phi(a.front(), b) <= 0 || phi(b.front(), a) <= 0))
        return 0;
    return d;
}
// Shared boundary segments do not form a narrow gap to the outline.
bool coincident_edge(const Polygon& polygon, Point a, Point b) {
    const Real tol = tolerance(polygon, Polygon{a, b});
    const Real length = std::hypot(b[0] - a[0], b[1] - a[1]);
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        const auto p = polygon[i], q = polygon[(i + 1) % polygon.size()];
        if (std::abs(cross(a, b, p)) > tol * length || std::abs(cross(a, b, q)) > tol * length)
            continue;
        const int axis = std::abs(b[0] - a[0]) >= std::abs(b[1] - a[1]) ? 0 : 1;
        if (std::min(std::max(a[axis], b[axis]), std::max(p[axis], q[axis])) -
                std::max(std::min(a[axis], b[axis]), std::min(p[axis], q[axis])) >
            tol)
            return true;
    }
    return false;
}
std::string body(const Inclusion& r) {
    return r.body.empty() ? r.name : r.body;
}
// Cells touched by a shortest connector form the local distance band. Keeping
// all tied connectors covers parallel facing edges on a graded tensor grid.
Real local_h(const HexMeshArrays& mesh, Point p, Point q) {
    Real h = 0;
    for (int axis = 0; axis < 2; ++axis) {
        const auto& x = mesh.axes[axis];
        for (std::size_t i = 1; i < x.size(); ++i)
            if (x[i] >= std::min(p[axis], q[axis]) && x[i - 1] <= std::max(p[axis], q[axis]))
                h = std::max(h, x[i] - x[i - 1]);
    }
    return h;
}
Point projection(Point p, Point a, Point b) {
    const Real dx = b[0] - a[0], dy = b[1] - a[1];
    const Real norm = dx * dx + dy * dy;
    const Real t =
        norm == 0 ? 0
                  : std::clamp(((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / norm, Real(0), Real(1));
    return {a[0] + t * dx, a[1] + t * dy};
}
Real band_h(const HexMeshArrays& mesh, const Polygon& a, const Polygon& b) {
    const Real tol = tolerance(a, b);
    Real best = std::numeric_limits<Real>::infinity(), h = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        for (std::size_t j = 0; j < b.size(); ++j) {
            const auto p = a[i], q = a[(i + 1) % a.size()];
            const auto r = b[j], s = b[(j + 1) % b.size()];
            const std::array<std::pair<Point, Point>, 4> connectors = {{{p, projection(p, r, s)},
                                                                        {q, projection(q, r, s)},
                                                                        {r, projection(r, p, q)},
                                                                        {s, projection(s, p, q)}}};
            Real pair_best = std::numeric_limits<Real>::infinity();
            Point lo{}, hi{};
            for (const auto& [u, v] : connectors) {
                const Real d = std::hypot(u[0] - v[0], u[1] - v[1]);
                if (d < pair_best - tol) {
                    pair_best = d;
                    lo = {std::min(u[0], v[0]), std::min(u[1], v[1])};
                    hi = {std::max(u[0], v[0]), std::max(u[1], v[1])};
                } else if (std::abs(d - pair_best) <= tol) {
                    for (int axis = 0; axis < 2; ++axis) {
                        lo[axis] = std::min({lo[axis], u[axis], v[axis]});
                        hi[axis] = std::max({hi[axis], u[axis], v[axis]});
                    }
                }
            }
            if (pair_best < best - tol) {
                best = pair_best;
                h = local_h(mesh, lo, hi);
            } else if (std::abs(pair_best - best) <= tol) {
                h = std::max(h, local_h(mesh, lo, hi));
            }
        }
    return h;
}
struct AxisSegments {
    std::vector<Real> lines;
    std::vector<std::size_t> counts;
};
bool pad_axis(AxisSegments& axis, std::size_t divisor, Real ratio) {
    auto total = std::accumulate(axis.counts.begin(), axis.counts.end(), std::size_t{0});
    auto width = [&](std::size_t i) {
        return (axis.lines[i + 1] - axis.lines[i]) / axis.counts[i];
    };
    while (total % divisor) {
        std::size_t largest = 0;
        for (std::size_t i = 1; i < axis.counts.size(); ++i)
            if (width(i) > width(largest))
                largest = i;
        bool accepted = false;
        // Try the largest physical cells first, then its neighboring segments.
        for (std::size_t distance = 0; distance <= 1 && !accepted; ++distance)
            for (int direction : {-1, 1}) {
                if (distance == 0 && direction == 1)
                    continue;
                auto candidate = static_cast<std::ptrdiff_t>(largest) +
                                 direction * static_cast<std::ptrdiff_t>(distance);
                if (candidate < 0 || static_cast<std::size_t>(candidate) >= axis.counts.size())
                    continue;
                ++axis.counts[candidate];
                bool valid = true;
                for (std::size_t i = 1; i < axis.counts.size(); ++i)
                    if (std::max(width(i) / width(i - 1), width(i - 1) / width(i)) >
                        ratio * (1 + 16 * std::numeric_limits<Real>::epsilon()))
                        valid = false;
                if (valid) {
                    accepted = true;
                    break;
                }
                --axis.counts[candidate];
            }
        if (!accepted)
            return false;
        ++total;
    }
    for (std::size_t i = 1; i < axis.counts.size(); ++i)
        if (std::max(width(i) / width(i - 1), width(i - 1) / width(i)) >
            ratio * (1 + 16 * std::numeric_limits<Real>::epsilon()))
            return false;
    return true;
}
bool contains(const Footprint& f, Real x, Real y) {
    const Real tol = f.polygon.empty() ? 0 : tolerance(f.polygon, Polygon{{x, y}});
    if (x < f.box[0] - tol || y < f.box[1] - tol || x > f.box[2] + tol || y > f.box[3] + tol)
        return false;
    if (f.polygon.empty())
        return true;
    return phi({x, y}, f.polygon) <= 0;
}
// Clip the polygon to the closed rectangle; only positive area retains a cell.
bool polygon_crosses(const Footprint& f, Real x0, Real y0, Real x1, Real y1) {
    if (f.polygon.empty())
        return false;
    Polygon clipped = f.polygon;
    for (int axis = 0; axis < 2; ++axis)
        for (int side = 0; side < 2; ++side) {
            const Real bound = axis == 0 ? (side ? x1 : x0) : (side ? y1 : y0);
            auto inside = [&](Point p) { return side ? p[axis] <= bound : p[axis] >= bound; };
            Polygon next;
            if (clipped.empty())
                return false;
            Point a = clipped.back();
            for (Point b : clipped) {
                if (inside(a) != inside(b)) {
                    const Real t = (bound - a[axis]) / (b[axis] - a[axis]);
                    Point q{a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1])};
                    q[axis] = bound;
                    next.push_back(q);
                }
                if (inside(b))
                    next.push_back(b);
                a = b;
            }
            clipped = std::move(next);
        }
    Real area = 0;
    for (std::size_t i = 1; i + 1 < clipped.size(); ++i)
        area += cross(clipped[0], clipped[i], clipped[i + 1]);
    return std::abs(area) > 0;
}
Error below_kz_min(std::size_t layer, Local count, Local minimum) {
    return Error{"layers/kz_min",
                 "KZ_BELOW_MIN layer=" + std::to_string(layer) + " kz=" + std::to_string(count) +
                     " min=" + std::to_string(minimum)};
}
Expected<bool> check_kz_min(const StackModel& stack, const GridOptions& options) {
    if (options.kz_min > 1)
        for (std::size_t i = 0; i < stack.layers.size(); ++i)
            if (stack.layers[i].n_elem_min < options.kz_min)
                return below_kz_min(i, stack.layers[i].n_elem_min, options.kz_min);
    return true;
}
// These checked values are diagnostic only; rejection arithmetic stays at each call site.
std::string budget_suffix(const StackModel& stack,
                          const GridOptions& options,
                          std::uint64_t nx,
                          std::uint64_t ny) {
    if (options.kz_min == 1)
        return {};
    std::uint64_t nz = 0, cells = 0;
    bool sum_overflow = false;
    for (const auto& layer : stack.layers) {
        std::uint64_t next = 0;
        if (__builtin_add_overflow(nz, static_cast<std::uint64_t>(layer.n_elem_min), &next))
            sum_overflow = true;
        nz = next;
    }
    const bool product_overflow = sum_overflow || __builtin_mul_overflow(nx, ny, &cells) ||
                                  __builtin_mul_overflow(cells, nz, &cells);
    return " [kz_min=" + std::to_string(options.kz_min) +
           " nz=" + (sum_overflow ? "overflow" : std::to_string(nz)) + " nx=" + std::to_string(nx) +
           " ny=" + std::to_string(ny) +
           " dense_cells=" + (product_overflow ? "overflow" : std::to_string(cells)) +
           " cell_budget=" + std::to_string(options.cell_budget) + "]";
}
std::string interface_suffix(const StackModel& stack,
                             const GridOptions& options,
                             std::size_t lower,
                             std::size_t upper,
                             Real last_dz,
                             Real dz) {
    if (options.kz_min == 1)
        return {};
    std::ostringstream suffix;
    suffix << std::setprecision(17) << " [kz_min=" << options.kz_min
           << " lower=" << stack.layers[lower].name << " upper=" << stack.layers[upper].name
           << " dz_lower=" << last_dz << " dz_upper=" << dz
           << " ratio=" << std::max(dz / last_dz, last_dz / dz)
           << " max_ratio=" << options.max_ratio << ']';
    return suffix.str();
}
Expected<std::array<AxisSegments, 2>>
plan_axes(const StackModel& s, const GridOptions& o, HexMeshArrays& m) {
    if (o.nx < 1 || o.ny < 1 || o.ranks < 1 || o.cell_budget < 1 || o.coarse_eq_cap < 1 ||
        !(o.snap_tol >= 0) || !(o.max_ratio >= 1) || !std::isfinite(o.snap_tol) ||
        !std::isfinite(o.max_ratio) || o.kz_min < 1)
        return Error{"grid", "invalid options"};
    if (!s.symmetry.empty() && s.symmetry != "none")
        return Error{"symmetry", "symmetry other than none is not implemented"};
    const auto& b = s.outline.box;
    if (!(b[2] > b[0] && b[3] > b[1]) ||
        !std::all_of(b.begin(), b.end(), [](Real x) { return std::isfinite(x); }) ||
        s.layers.empty())
        return Error{"outline", "positive box and nonempty layers required"};
    std::set<std::string> names;
    for (const auto& l : s.layers) {
        if (!names.insert(l.name).second)
            return Error{"layers", "duplicate layer or region name"};
        for (const auto& r : l.regions)
            if (!names.insert(r.name).second)
                return Error{"regions", "ambiguous cross-layer region name"};
    }
    auto kz_check = check_kz_min(s, o);
    if (!kz_check)
        return kz_check.error();
    if (o.nx > o.cell_budget || o.ny > o.cell_budget || Index(o.nx) > o.cell_budget / o.ny)
        return Error{"cell_budget",
                     "requested xy resolution exceeds budget; reduce nx/ny explicitly" +
                         budget_suffix(s, o, o.nx, o.ny)};
    Index minimum_z = 0;
    for (const auto& l : s.layers) {
        if (l.n_elem_min < 1 || l.n_elem_min > o.cell_budget - minimum_z)
            return Error{"cell_budget",
                         "minimum layer counts exceed budget; revise n_elem_min explicitly" +
                             budget_suffix(s, o, o.nx, o.ny)};
        minimum_z += l.n_elem_min;
    }
    if (Index(o.nx) * o.ny > o.cell_budget / minimum_z)
        return Error{"cell_budget",
                     "requested xyz resolution exceeds budget; revise nx/ny/n_elem_min explicitly" +
                         budget_suffix(s, o, o.nx, o.ny)};
    if (o.levels < 0 || o.levels > 31)
        return Error{"HIERARCHY_INVALID", "invalid hierarchy options"};
    std::array<AxisSegments, 2> segments;
    auto& axes = m.axes;
    for (int a = 0; a < 2; ++a) {
        auto& v = axes[a];
        v = {b[a], b[a + 2]};
        for (const auto& l : s.layers)
            for (const auto& r : l.regions)
                for (int side : {0, 2})
                    v.push_back(r.footprint.box[a + side]);
        for (auto& x : v)
            if (x != b[a] && x != b[a + 2]) {
                Real target = std::abs(x - b[a]) < o.snap_tol       ? b[a]
                              : std::abs(x - b[a + 2]) < o.snap_tol ? b[a + 2]
                                                                    : x;
                if (x != target) {
                    m.snapped.push_back({a == 0 ? 'x' : 'y', x, target, target - x});
                    x = target;
                }
            }
        std::sort(v.begin(), v.end());
        std::vector<Real> snapped;
        for (auto x : v) {
            if (!std::isfinite(x) || x < b[a] || x > b[a + 2])
                return Error{"footprint", "outside outline or nonfinite"};
            if (!snapped.empty() && x - snapped.back() < o.snap_tol) {
                if (x != snapped.back())
                    m.snapped.push_back(
                        {a == 0 ? 'x' : 'y', x, snapped.back(), snapped.back() - x});
            } else if (snapped.empty() || x != snapped.back())
                snapped.push_back(x);
        }
        segments[a].lines = snapped;
        v.clear();
        Local minimum = a == 0 ? o.nx : o.ny;
        Real spacing = b[a + 2] - b[a];
        for (std::size_t j = 1; j < snapped.size(); ++j)
            spacing = std::min(spacing, (snapped[j] - snapped[j - 1]) / minimum);
        if (o.max_ratio > 1)
            spacing *= std::min(Real(1), o.max_ratio - 1);
        std::size_t total = 0;
        for (std::size_t j = 1; j < snapped.size(); ++j) {
            const Real q = (snapped[j] - snapped[j - 1]) / spacing;
            Real rounded = std::ceil(q);
            if (std::isfinite(q)) {
                const Real nearest = std::round(q);
                const Real tol =
                    64 * std::numeric_limits<Real>::epsilon() * std::max(Real(1), std::abs(q));
                if (std::abs(q - nearest) <= tol)
                    rounded = nearest;
            }
            Real proposed = std::max(Real(minimum), rounded);
            if (proposed > Real(o.cell_budget) ||
                proposed > Real(std::numeric_limits<Local>::max()) || !std::isfinite(proposed) ||
                proposed > Real(static_cast<std::size_t>(o.cell_budget) - total) ||
                proposed >=
                    Real(static_cast<std::size_t>(std::numeric_limits<Local>::max()) - total))
                return Error{"cell_budget",
                             "xy grading refinement exceeds budget; revise feature spacing or "
                             "nx/ny explicitly" +
                                 budget_suffix(s, o, o.nx, o.ny)};
            Local count = std::max(minimum, static_cast<Local>(proposed));
            segments[a].counts.push_back(count);
            total += static_cast<std::size_t>(count);
        }
    }
    const auto& original = segments;
    for (const auto& axis : original)
        for (std::size_t i = 1; i < axis.counts.size(); ++i) {
            const Real left = (axis.lines[i] - axis.lines[i - 1]) / axis.counts[i - 1];
            const Real right = (axis.lines[i + 1] - axis.lines[i]) / axis.counts[i];
            if (std::max(left / right, right / left) >
                o.max_ratio * (1 + 16 * std::numeric_limits<Real>::epsilon()))
                return Error{"grid/grading",
                             "max_ratio=1 requires exactly commensurate feature intervals"};
        }
    return segments;
}
Expected<bool> plan_z(const StackModel& s,
                      const GridOptions& o,
                      HexMeshArrays& m,
                      std::vector<Local>& cell_layer,
                      bool materialize = true) {
    auto& axes = m.axes;
    if (materialize)
        axes[2] = {0};
    Real z = 0, last_dz = 0;
    for (std::size_t li = 0; li < s.layers.size(); ++li) {
        const auto& l = s.layers[li];
        if (!(l.thickness > 0) || !std::isfinite(l.thickness) || l.n_elem_min < 1 ||
            !(l.grading > 0) || !std::isfinite(l.grading))
            return Error{"layers", "invalid thickness, count or grading"};
        if (l.grading_mode == GradingMode::Symmetric) {
            if (l.grading < 1)
                return Error{"layers/grading", "symmetric grading must be >= 1"};
            if (l.grading > o.max_ratio)
                return Error{"layers/grading", "adjacent size ratio exceeds max_ratio"};

            std::vector<Real> weights(static_cast<std::size_t>(l.n_elem_min), 1);
            Real sum = static_cast<Real>(l.n_elem_min);
            if (l.grading != 1) {
                const Local half = l.n_elem_min / 2;
                Real half_sum = 0, weight = 1;
                for (Local k = 0; k < half; ++k) {
                    weights[static_cast<std::size_t>(k)] = weight;
                    weights[static_cast<std::size_t>(l.n_elem_min - 1 - k)] = weight;
                    half_sum += weight;
                    if (k + 1 < half || l.n_elem_min % 2 != 0) {
                        weight *= l.grading;
                        if (!std::isfinite(weight))
                            return Error{"layers/grading", "grading overflow"};
                    }
                }
                sum = 2 * half_sum;
                if (l.n_elem_min % 2 != 0) {
                    weights[static_cast<std::size_t>(half)] = weight;
                    sum += weight;
                }
            }
            if (!(sum > 0) || !std::isfinite(sum))
                return Error{"layers/grading", "grading overflow"};

            const Real end = z + l.thickness;
            if (!std::isfinite(end))
                return Error{"layers/grading", "grading overflow"};
            for (Local k = 0; k < l.n_elem_min; ++k) {
                const Real dz = l.thickness * weights[static_cast<std::size_t>(k)] / sum;
                const Real next = z + dz;
                const Real point = k + 1 == l.n_elem_min ? end : next;
                // Validate the same accumulated and snapped axis even when only planning.
                if (!(dz > 0) || !std::isfinite(dz) || !std::isfinite(next) || !(next > z) ||
                    !(point > z))
                    return Error{"layers/grading", "grading overflow"};
                if (last_dz > 0 && std::max(dz / last_dz, last_dz / dz) > o.max_ratio)
                    return Error{
                        "layers",
                        "interface adjacent size ratio exceeds max_ratio; refine layer counts" +
                            interface_suffix(
                                s, o, li > 0 && k == 0 ? li - 1 : li, li, last_dz, dz)};
                last_dz = dz;
                z = point;
                if (materialize) {
                    axes[2].push_back(point);
                    cell_layer.push_back(static_cast<Local>(li));
                }
            }
            continue;
        }
        if (std::max(l.grading, 1 / l.grading) > o.max_ratio)
            return Error{"layers/grading", "adjacent size ratio exceeds max_ratio"};
        Real sum = 0, weight = 1;
        for (Local k = 0; k < l.n_elem_min; ++k) {
            sum += weight;
            weight *= l.grading;
        }
        if (!std::isfinite(sum))
            return Error{"layers/grading", "grading overflow"};
        Real start = z;
        weight = 1;
        for (Local k = 0; k < l.n_elem_min; ++k) {
            Real dz = l.thickness * weight / sum;
            if (last_dz > 0 && std::max(dz / last_dz, last_dz / dz) > o.max_ratio)
                return Error{
                    "layers",
                    "interface adjacent size ratio exceeds max_ratio; refine layer counts" +
                        interface_suffix(s, o, li > 0 && k == 0 ? li - 1 : li, li, last_dz, dz)};
            last_dz = dz;
            z += dz;
            if (materialize) {
                axes[2].push_back(k + 1 == l.n_elem_min ? start + l.thickness : z);
                cell_layer.push_back(static_cast<Local>(li));
            }
            weight *= l.grading;
        }
        z = start + l.thickness;
    }
    return true;
}
std::size_t count(const AxisSegments& axis) {
    return std::accumulate(axis.counts.begin(), axis.counts.end(), std::size_t{0});
}
enum class PrepareFailure { None, Budget, MaxRatio };
PrepareFailure prepare(const std::array<AxisSegments, 2>& original,
                       const GridOptions& o,
                       int L,
                       std::array<AxisSegments, 2>& candidate) {
    candidate = original;
    const auto divisor = std::size_t{1} << L;
    for (auto& axis : candidate) {
        const auto n = count(axis);
        if (n > std::numeric_limits<std::size_t>::max() - (divisor - 1))
            return PrepareFailure::Budget;
        const auto blocks = (n + divisor - 1) / divisor;
        if (blocks > std::numeric_limits<std::size_t>::max() / divisor)
            return PrepareFailure::Budget;
        const auto padded = blocks * divisor;
        if (padded > static_cast<std::size_t>(o.cell_budget) ||
            padded >= static_cast<std::size_t>(std::numeric_limits<Local>::max()))
            return PrepareFailure::Budget;
        if (!pad_axis(axis, divisor, o.max_ratio))
            return PrepareFailure::MaxRatio;
    }
    return PrepareFailure::None;
}
bool within_budget(const std::array<AxisSegments, 2>& axes, std::size_t nz, const GridOptions& o) {
    return count(axes[0]) <= static_cast<std::size_t>(o.cell_budget) / count(axes[1]) / nz;
}
} // namespace
Expected<std::vector<LevelCandidate>> hierarchy_candidates(const StackModel& s,
                                                           const GridOptions& o) {
    HexMeshArrays planning;
    auto original = plan_axes(s, o, planning);
    if (!original)
        return original.error();
    std::vector<Local> cell_layer;
    auto z = plan_z(s, o, planning, cell_layer, false);
    if (!z)
        return z.error();
    std::size_t nz = 0;
    for (const auto& layer : s.layers)
        nz += static_cast<std::size_t>(layer.n_elem_min);
    std::vector<LevelCandidate> result;
    for (int L = 0; L <= 30; ++L) {
        std::array<AxisSegments, 2> axes;
        auto failure = prepare(original.value(), o, L, axes);
        const auto divisor = std::size_t{1} << L;
        // Base axes have fewer than INT32_MAX cells, and divisor <= 2^30.
        // These rounded counts and the sum of additions fit even 32-bit size_t.
        // Infeasible rows describe the requested padding, not a partial retry.
        const auto nx = (count(original.value()[0]) + divisor - 1) / divisor * divisor;
        const auto ny = (count(original.value()[1]) + divisor - 1) / divisor * divisor;
        result.push_back({L,
                          nx / divisor,
                          ny / divisor,
                          nx - count(original.value()[0]) + ny - count(original.value()[1]),
                          failure == PrepareFailure::None && within_budget(axes, nz, o)});
    }
    return result;
}
Expected<HexMeshArrays>
build_tensor_grid(const StackModel& s, const GridOptions& o, const Polyset* polyset) {
    HexMeshArrays m;
    auto planned = plan_axes(s, o, m);
    if (!planned)
        return planned.error();
    const auto original = planned.value();
    std::array<AxisSegments, 2> segments;
    auto& axes = m.axes;
    std::vector<Local> cell_layer;
    auto z_plan = plan_z(s, o, m, cell_layer);
    if (!z_plan)
        return z_plan.error();
    int L = o.levels ? o.levels - 1 : 0;
    LevelChoice choice;
    if (!o.levels) {
        auto candidates = hierarchy_candidates(s, o);
        if (!candidates)
            return candidates.error();
        choice = select_levels(candidates.value(), cell_layer.size(), o.ranks, o.coarse_eq_cap);
        L = choice.L;
        m.grid_report.warnings = choice.warnings;
        m.grid_report.rule = choice.rule;
        m.grid_report.auto_selected = true;
    }
    const auto failure = prepare(original, o, L, segments);
    if (failure != PrepareFailure::None || !within_budget(segments, cell_layer.size(), o))
        return Error{"HIERARCHY_INVALID",
                     "hierarchy padding violates budget or max_ratio" +
                         budget_suffix(s, o, count(segments[0]), count(segments[1]))};
    const auto divisor = std::size_t{1} << L;
    const auto nx0 = count(segments[0]) / divisor, ny0 = count(segments[1]) / divisor;
    if (o.levels && nx0 * ny0 < static_cast<std::size_t>(o.ranks))
        return Error{"hierarchy/levels", "coarsest columns below ranks"};
    if (o.levels && nx0 * ny0 / 16 < static_cast<std::size_t>(o.ranks))
        m.grid_report.warnings.push_back("coarse columns below 16*np");
    const LevelCandidate selected{0, nx0, ny0, 0, true};
    m.grid_report.N_L =
        o.levels
            ? select_levels(std::span(&selected, 1), cell_layer.size(), o.ranks, o.coarse_eq_cap)
                  .N_L
            : choice.N_L;
    m.grid_report.levels = L + 1;
    for (int a = 0; a < 2; ++a) {
        auto& v = axes[a];
        m.grid_report.padding[a] = count(segments[a]) - count(original[a]);
        if (count(segments[a]) > static_cast<std::size_t>(o.cell_budget) ||
            count(segments[a]) >= static_cast<std::size_t>(std::numeric_limits<Local>::max()))
            return Error{"cell_budget",
                         "hierarchy padding exceeds capacity" +
                             budget_suffix(s, o, count(segments[0]), count(segments[1]))};
        for (std::size_t j = 0; j < segments[a].counts.size(); ++j)
            for (std::size_t k = 0; k < segments[a].counts[j]; ++k)
                v.push_back(segments[a].lines[j] +
                            (segments[a].lines[j + 1] - segments[a].lines[j]) * k /
                                segments[a].counts[j]);
        v.push_back(segments[a].lines.back());
    }
    if (!o.levels)
        std::clog << "levels=auto(L=" << L << ", rule=" << choice.rule << ")\n";
    std::clog << "run_config levels=" << L + 1 << " n0=" << nx0 << 'x' << ny0
              << " part=" << (par::ColumnExtrudePartitioner::uses_metis() ? "metis" : "serpentine")
              << " np=" << o.ranks << " coarse=" << nx0 * ny0 << '\n';
    for (const auto& warning : m.grid_report.warnings)
        std::clog << "warning: " << warning << '\n';
    auto nx = axes[0].size() - 1, ny = axes[1].size() - 1, nz = axes[2].size() - 1;
    // Validate cut geometry before any cell ownership or attribute emission.
    struct LayerPolygon {
        const Inclusion* region;
        std::size_t layer;
    };
    std::vector<LayerPolygon> polygons;
    for (const auto& layer : s.layers)
        for (const auto& r : layer.regions)
            if (!r.footprint.polygon.empty()) {
                if (!layer.material.empty())
                    return Error{"CUT_UNSUPPORTED", r.name + ": polygon in material layer"};
                polygons.push_back({&r, static_cast<std::size_t>(&layer - s.layers.data())});
            }
    std::stable_sort(polygons.begin(), polygons.end(), [](auto a, auto b) {
        return a.region->name < b.region->name;
    });
    for (std::size_t i = 0; i < polygons.size(); ++i) {
        const auto& r = *polygons[i].region;
        for (std::size_t j = i + 1; j < polygons.size(); ++j) {
            const auto& other = *polygons[j].region;
            if (polygons[i].layer == polygons[j].layer && body(r) != body(other) &&
                gap(r.footprint.polygon, other.footprint.polygon) +
                        tolerance(r.footprint.polygon, other.footprint.polygon) <
                    2 * band_h(m, r.footprint.polygon, other.footprint.polygon))
                return Error{"CUT_UNSUPPORTED", r.name + " " + other.name + ": spacing < 2h"};
        }
        auto outline = s.outline.polygon;
        if (outline.empty()) {
            const auto& b = s.outline.box;
            outline = {{b[0], b[1]}, {b[2], b[1]}, {b[2], b[3]}, {b[0], b[3]}};
        }
        for (std::size_t edge = 0; edge < outline.size(); ++edge) {
            const auto a = outline[edge], b = outline[(edge + 1) % outline.size()];
            if (coincident_edge(r.footprint.polygon, a, b))
                continue;
            const Polygon boundary{a, b};
            if (gap(r.footprint.polygon, boundary, false) +
                    tolerance(r.footprint.polygon, boundary) <
                2 * band_h(m, r.footprint.polygon, boundary))
                return Error{"CUT_UNSUPPORTED", r.name + " outline: spacing < 2h"};
        }
    }
    m.copper_layer_of_layer.assign(s.layers.size(), -1);
    std::size_t copper_layers = 0;
    for (std::size_t li = 0; li < s.layers.size(); ++li)
        if (s.layers[li].copper) {
            if (s.layers[li].copper->polygons && !polyset)
                return Error{"copper", "polygon sidecar data is not available to tensor_grid"};
            const auto& role = s.layers[li].copper->role;
            if (role != "metal" && role != "opening")
                return Error{"copper", "unsupported copper role: " + role};
            m.copper_layer_of_layer[li] = static_cast<Local>(copper_layers++);
        }
    m.copper_phi.assign(copper_layers * nx * ny, 0);
    for (std::size_t li = 0; li < s.layers.size(); ++li)
        if (s.layers[li].copper) {
            const auto offset = static_cast<std::size_t>(m.copper_layer_of_layer[li]) * nx * ny;
            HexMeshArrays::GridReport::CopperArea area;
            if (s.layers[li].copper->fraction) {
                std::fill_n(m.copper_phi.begin() + static_cast<std::ptrdiff_t>(offset),
                            nx * ny,
                            *s.layers[li].copper->fraction);
            } else if (s.layers[li].copper->polygons) {
                const auto& name = s.layers[li].copper->polygons->layer;
                auto source = std::find_if(polyset->layers.begin(),
                                           polyset->layers.end(),
                                           [&](const auto& p) { return p.name == name; });
                if (source == polyset->layers.end())
                    return Error{"copper", "polyset does not contain layer " + name};
                if (!(polyset->dbu_m > 0) || source->ring_offsets.size() < 2 ||
                    source->coordinates.size() % 2 != 0)
                    return Error{"copper", "invalid polyset geometry"};
                std::vector<CopperPath> paths;
                Real xmin = std::numeric_limits<Real>::infinity(), xmax = -xmin;
                Real ymin = xmin, ymax = -xmin;
                for (std::size_t r = 0; r + 1 < source->ring_offsets.size(); ++r) {
                    const auto begin = source->ring_offsets[r], end = source->ring_offsets[r + 1];
                    if (begin < 0 || end < begin ||
                        static_cast<std::uint64_t>(end) * 2 > source->coordinates.size())
                        return Error{"copper", "invalid polyset ring offsets"};
                    auto& path = paths.emplace_back();
                    path.reserve(static_cast<std::size_t>(end - begin));
                    for (auto point = begin; point < end; ++point) {
                        path.push_back({source->coordinates[2 * point] * polyset->dbu_m,
                                        source->coordinates[2 * point + 1] * polyset->dbu_m});
                        xmin = std::min(xmin, path.back()[0]);
                        xmax = std::max(xmax, path.back()[0]);
                        ymin = std::min(ymin, path.back()[1]);
                        ymax = std::max(ymax, path.back()[1]);
                    }
                }
                try {
                    auto phi = rasterize_copper(axes[0], axes[1], paths);
                    std::copy(phi.begin(),
                              phi.end(),
                              m.copper_phi.begin() + static_cast<std::ptrdiff_t>(offset));
                    // One bounding-box column measures the full NonZero union, including
                    // holes, overlapping rings and copper outside the background grid.
                    if (xmax > xmin && ymax > ymin) {
                        const auto whole = rasterize_copper({xmin, xmax}, {ymin, ymax}, paths);
                        area.polygons = whole[0] * (xmax - xmin) * (ymax - ymin);
                    }
                } catch (const std::exception& e) {
                    return Error{"copper", e.what()};
                }
            }
            // Fixed (j,i) traversal of all padded columns; phi is dense Morton ordered.
            for (std::size_t j = 0; j < ny; ++j)
                for (std::size_t i = 0; i < nx; ++i)
                    area.raster += m.copper_phi[offset + level0_dense(nx, ny, i, j)] *
                                   (axes[0][i + 1] - axes[0][i]) * (axes[1][j + 1] - axes[1][j]);
            if (s.layers[li].copper->fraction)
                // Fraction layers report their uniform fill over the padded grid in both fields.
                area.polygons = area.raster;
            if (s.layers[li].copper->role == "metal")
                m.grid_report.copper_area_m2[s.layers[li].name] = area;
            else
                m.grid_report.opening_area_m2[s.layers[li].name] = area;
        }
    if (nx > static_cast<std::size_t>(o.cell_budget) / ny / nz)
        return Error{"cell_budget",
                     "exceeded; reduce nx=" + std::to_string(nx) + ", ny=" + std::to_string(ny) +
                         ", nz=" + std::to_string(nz) + " explicitly" +
                         budget_suffix(s, o, nx, ny)};
    if (nx + 1 > static_cast<std::size_t>(std::numeric_limits<Local>::max()) / (ny + 1) / (nz + 1))
        return Error{"grid", "local int32 capacity exceeded"};
    std::vector<std::size_t> columns(nx * ny), node_columns((nx + 1) * (ny + 1));
    std::iota(columns.begin(), columns.end(), 0);
    std::iota(node_columns.begin(), node_columns.end(), 0);
    auto sort_columns = [](auto& c, std::size_t width) {
        std::sort(c.begin(), c.end(), [&](auto a, auto b) {
            return morton(a % width, a / width) < morton(b % width, b / width);
        });
    };
    sort_columns(columns, nx);
    sort_columns(node_columns, nx + 1);
    std::vector<Local> node_index(node_columns.size());
    for (std::size_t i = 0; i < node_columns.size(); ++i)
        node_index[node_columns[i]] = static_cast<Local>(i);
    auto node = [&](std::size_t x, std::size_t y, std::size_t k) {
        return static_cast<Local>(node_index[x + (nx + 1) * y] * (nz + 1) + k);
    };
    for (auto column : node_columns)
        for (std::size_t k = 0; k <= nz; ++k) {
            auto x = column % (nx + 1), y = column / (nx + 1);
            m.vertices.insert(m.vertices.end(), {axes[0][x], axes[1][y], axes[2][k]});
            m.node_gid.push_back(static_cast<Index>(m.node_gid.size()));
            m.node_layer.push_back(k == 0 ? 0 : cell_layer[k - 1]);
            m.node_column.push_back(node_index[column]);
        }
    std::vector<std::vector<Local>> attrs;
    for (const auto& l : s.layers) {
        m.attr_table.layers[l.name] = static_cast<Local>(m.attr_table.layers.size() + 1);
        std::vector<Local> row;
        auto add = [&](std::string region, std::string material, std::string body) {
            auto& t = m.attr_table;
            if (body.empty())
                body = region.empty() ? l.name : region;
            if (!t.materials.contains(material))
                t.materials[material] = static_cast<MaterialId>(t.materials.size() + 1);
            if (!t.bodies.contains(body))
                t.bodies[body] = static_cast<BodyId>(t.bodies.size() + 1);
            t.entries.push_back({l.name, region, t.materials[material], t.bodies[body]});
            auto a = static_cast<Local>(t.entries.size());
            for (auto ref : {"layer:" + l.name, "body:" + body})
                t.references[ref].push_back(a);
            if (!region.empty())
                t.references["region:" + region].push_back(a);
            row.push_back(a);
        };
        add("", l.material, l.body);
        for (const auto& r : l.regions)
            add(r.name, r.material, r.body);
        attrs.push_back(row);
    }
    std::vector<std::size_t> retained;
    for (auto column : columns)
        for (std::size_t k = 0; k < nz; ++k) {
            auto x = column % nx, y = column / nx;
            const auto& layer = s.layers[cell_layer[k]];
            const Real cx = (axes[0][x] + axes[0][x + 1]) / 2;
            const Real cy = (axes[1][y] + axes[1][y + 1]) / 2;
            // Box coverage is resolved independently of polygon order, including
            // cells straddling a box side moved by snapping.
            auto box_covers = [&](const Footprint& f) {
                return f.polygon.empty() && axes[0][x] < f.box[2] && axes[0][x + 1] > f.box[0] &&
                       axes[1][y] < f.box[3] && axes[1][y + 1] > f.box[1];
            };
            // Retention is order-independent; ownership below is last-write with box priority.
            bool covered = false, box_owned = false;
            for (const auto& r : layer.regions) {
                box_owned = box_owned || box_covers(r.footprint);
                covered = covered || box_covers(r.footprint) || contains(r.footprint, cx, cy) ||
                          polygon_crosses(
                              r.footprint, axes[0][x], axes[1][y], axes[0][x + 1], axes[1][y + 1]);
            }
            if (layer.material.empty() && !covered) {
                ++m.grid_report.void_cells;
                continue;
            }
            retained.push_back(dense_index(nx0, ny0, L, x, y) * nz + k);
            std::array<Local, 8> h = {node(x, y, k),
                                      node(x + 1, y, k),
                                      node(x + 1, y + 1, k),
                                      node(x, y + 1, k),
                                      node(x, y, k + 1),
                                      node(x + 1, y, k + 1),
                                      node(x + 1, y + 1, k + 1),
                                      node(x, y + 1, k + 1)};
            m.hex.insert(m.hex.end(), h.begin(), h.end());
            auto li = cell_layer[k];
            Local attr = attrs[li][0];
            bool pending = false;
            for (std::size_t ri = 0; ri < layer.regions.size(); ++ri) {
                const auto& f = layer.regions[ri].footprint;
                const bool center_inside = contains(f, cx, cy);
                if (layer.material.empty()) {
                    const bool polygon_owned =
                        !box_owned && !f.polygon.empty() &&
                        (center_inside ||
                         polygon_crosses(
                             f, axes[0][x], axes[1][y], axes[0][x + 1], axes[1][y + 1]));
                    if (box_covers(f) || polygon_owned)
                        attr = attrs[li][ri + 1];
                    pending = pending || polygon_owned;
                } else {
                    if (center_inside)
                        attr = attrs[li][ri + 1];
                    pending =
                        pending ||
                        polygon_crosses(f, axes[0][x], axes[1][y], axes[0][x + 1], axes[1][y + 1]);
                }
            }
            if (pending)
                m.pending_cut.push_back(static_cast<Local>(m.attribute.size()));
            m.attribute.push_back(attr);
            m.elem_gid.push_back(static_cast<Index>(retained.back()));
            auto face = [&](std::array<int, 4> ids, Local a) {
                for (int i : ids)
                    m.bdr_quad.push_back(h[i]);
                m.bdr_attribute.push_back(a);
            };
            if (x == 0)
                face({0, 4, 7, 3}, 1);
            if (x + 1 == nx)
                face({1, 2, 6, 5}, 2);
            if (y == 0)
                face({0, 1, 5, 4}, 3);
            if (y + 1 == ny)
                face({3, 7, 6, 2}, 4);
            if (k == 0)
                face({0, 3, 2, 1}, 5);
            if (k + 1 == nz)
                face({4, 5, 6, 7}, 6);
        }
    for (Local a = 1; a <= 6; ++a)
        m.face_sets["faceset:" + std::to_string(a)] = {a};
    // Compact away tuple records that have no cells, retaining exact inverse maps.
    AttributeTable compact;
    compact.layers = m.attr_table.layers;
    compact.materials = m.attr_table.materials;
    compact.bodies = m.attr_table.bodies;
    std::vector<Local> remap(m.attr_table.entries.size() + 1);
    for (std::size_t a = 1; a < remap.size(); ++a)
        if (std::find(m.attribute.begin(), m.attribute.end(), static_cast<Local>(a)) !=
            m.attribute.end()) {
            compact.entries.push_back(m.attr_table.entries[a - 1]);
            remap[a] = static_cast<Local>(compact.entries.size());
        }
    for (const auto& [ref, list] : m.attr_table.references) {
        auto& dst = compact.references[ref];
        for (auto a : list)
            if (remap[a])
                dst.push_back(remap[a]);
    }
    for (auto& a : m.attribute)
        a = remap[a];
    m.attr_table = std::move(compact);
    for (int l = 0; l <= L; ++l) {
        auto& level_axes = m.grid_report.level_axes.emplace_back();
        std::array<Real, 3> smallest, largest{};
        smallest.fill(std::numeric_limits<Real>::max());
        for (int a = 0; a < 3; ++a) {
            const auto step = a == 2 ? 1u : std::size_t{1} << (L - l);
            for (std::size_t i = 0; i < axes[a].size(); i += step) {
                if (a < 2)
                    level_axes[a].push_back(axes[a][i]);
                if (i) {
                    const auto width = axes[a][i] - axes[a][i - step];
                    smallest[a] = std::min(smallest[a], width);
                    largest[a] = std::max(largest[a], width);
                }
            }
        }
        Real aspect = 1;
        for (int a = 0; a < 3; ++a)
            for (int b = 0; b < 3; ++b)
                if (a != b)
                    aspect = std::max(aspect, largest[a] / smallest[b]);
        m.grid_report.max_aspect_ratio.push_back(aspect);
    }
    for (auto threshold : {o.ar_warn, o.ar_max})
        if (m.grid_report.max_aspect_ratio.back() > threshold) {
            m.grid_report.warnings.push_back("finest aspect ratio exceeds " +
                                             std::to_string(threshold));
            std::clog << "warning: " << m.grid_report.warnings.back() << '\n';
        }
    // Uncut coarse columns all carry 4^L*nz fine cells. Equal scaling is
    // omitted for the unweighted fallback; the weights span supports future alpha weights.
    std::vector<std::int32_t> weights;
    if (par::ColumnExtrudePartitioner::uses_metis()) {
        const auto weight = divisor * divisor * nz;
        if (weight > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()))
            return Error{"HIERARCHY_INVALID", "coarse column weight exceeds int32"};
        weights.assign(nx0 * ny0, static_cast<std::int32_t>(weight));
    }
    auto part = expand_column_partition(m.grid_report, nx0, ny0, nz, o.ranks, weights);
    if (!part)
        return part.error();
    for (auto e : retained)
        m.partitioning.push_back(part.value()[e]);
    // Prune unused nodes while preserving their original global IDs.
    if (std::any_of(s.layers.begin(), s.layers.end(), [](const auto& layer) {
            return layer.material.empty();
        })) {
        std::vector<bool> used(m.node_gid.size());
        for (auto v : m.hex)
            used[v] = true;
        std::vector<Local> remap(used.size(), -1);
        std::vector<Real> vertices;
        std::vector<Local> layers;
        std::vector<Index> cols, gids;
        for (std::size_t v = 0; v < used.size(); ++v)
            if (used[v]) {
                remap[v] = static_cast<Local>(layers.size());
                vertices.insert(
                    vertices.end(), m.vertices.begin() + 3 * v, m.vertices.begin() + 3 * v + 3);
                layers.push_back(m.node_layer[v]);
                cols.push_back(m.node_column[v]);
                gids.push_back(m.node_gid[v]);
            }
        for (auto& v : m.hex)
            v = remap[v];
        for (auto& v : m.bdr_quad)
            v = remap[v];
        m.vertices = std::move(vertices);
        m.node_layer = std::move(layers);
        m.node_column = std::move(cols);
        m.node_gid = std::move(gids);
    }
    // Every actual body transition receives a dedicated aligned interface attribute.
    constexpr int fi[6][4] = {
        {0, 3, 2, 1}, {0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}, {4, 5, 6, 7}};
    std::map<std::array<Local, 4>, std::pair<std::size_t, int>> shared;
    Local next_boundary = 7;
    for (std::size_t e = 0; e < m.attribute.size(); ++e)
        for (int f = 0; f < 6; ++f) {
            std::array<Local, 4> q;
            for (int j = 0; j < 4; ++j)
                q[j] = m.hex[8 * e + fi[f][j]];
            auto key = q;
            std::sort(key.begin(), key.end());
            auto [it, inserted] = shared.emplace(key, std::pair{e, f});
            if (inserted)
                continue;
            auto a = m.attr_table.entries[m.attribute[it->second.first] - 1].body;
            auto bbody = m.attr_table.entries[m.attribute[e] - 1].body;
            if (a == bbody)
                continue;
            std::string an, bn;
            for (const auto& [name, id] : m.attr_table.bodies) {
                if (id == a)
                    an = name;
                if (id == bbody)
                    bn = name;
            }
            auto name = canonical_interface("body:" + an, "body:" + bn);
            auto& list = m.face_sets[name];
            if (list.empty()) {
                list.push_back(next_boundary++);
                HexMeshArrays::InterfaceReport report;
                report.name = name;
                m.preparation_report.push_back(report);
                fill_interface_sides(m.preparation_report.back(), m);
            }
            // Face on first element points towards second element.
            for (int j = 0; j < 4; ++j)
                m.bdr_quad.push_back(m.hex[8 * it->second.first + fi[it->second.second][j]]);
            m.bdr_attribute.push_back(list[0]);
            Real area = 1;
            std::array<Real, 3> span{};
            for (int d = 0; d < 3; ++d) {
                Real lo = m.vertices[3 * q[0] + d], hi = lo;
                for (auto v : q) {
                    lo = std::min(lo, m.vertices[3 * v + d]);
                    hi = std::max(hi, m.vertices[3 * v + d]);
                }
                span[d] = hi - lo;
            }
            for (auto v : span)
                if (v > 0)
                    area *= v;
            for (auto& r : m.preparation_report)
                if (r.name == name) {
                    ++r.aligned_faces;
                    r.aligned_area += area;
                }
        }
    m.internal_interfaces = !m.preparation_report.empty();
    for (const auto& [name, list] : m.face_sets)
        for (auto a : list)
            m.attr_table.boundary_names[a] = name;
    m.attr_frame.resize(9 * m.attr_table.entries.size());
    for (std::size_t a = 0; a < m.attr_table.entries.size(); ++a)
        for (int d = 0; d < 3; ++d)
            m.attr_frame[9 * a + 4 * d] = 1;

    for (const auto& [name, members] : s.activation_groups) {
        auto group = resolve_activation(s, m, nullptr, members);
        if (!group)
            return group.error();
        m.attr_table.references["group:" + name] = group.value().cells.attributes;
    }
    if (o.kz_min > 1) {
        auto divisions = layer_divisions(s, m);
        if (!divisions)
            return divisions.error();
        for (std::size_t i = 0; i < divisions.value().size(); ++i)
            if (divisions.value()[i] < o.kz_min)
                return below_kz_min(i, divisions.value()[i], o.kz_min);
    }
    return m;
}
Expected<HexMeshArrays> build_tensor_grid(const StackModel& s, const GridOptions& o) {
    return build_tensor_grid(s, o, static_cast<const Polyset*>(nullptr));
}
Expected<HexMeshArrays>
build_tensor_grid(const StackModel& s, const GridOptions& o, const Polyset& polyset) {
    return build_tensor_grid(s, o, &polyset);
}
Expected<std::vector<Local>> layer_divisions(const StackModel& stack, const HexMeshArrays& mesh) {
    const Error malformed{"layers/kz_min", "layer divisions do not match stack layers"};
    if (stack.layers.empty() || mesh.axes[2].size() < 2)
        return malformed;
    const auto block = mesh.axes[2].size(); // nz + 1, including the unused bottom node.
    const auto nz = block - 1;
    std::span<const Local> node_layers = mesh.node_layer;
    std::vector<Local> pruned_column;
    if (mesh.grid_report.void_cells > 0) {
        if (mesh.node_gid.size() != mesh.node_layer.size())
            return malformed;
        // Pruning preserves global IDs: gid % (nz + 1) still identifies the z plane.
        // Merge retained columns, checking that their layer labels agree at each plane.
        pruned_column.assign(block, -1);
        for (std::size_t i = 0; i < mesh.node_layer.size(); ++i) {
            const auto id = mesh.node_layer[i];
            if (mesh.node_gid[i] < 0 || id < 0 ||
                static_cast<std::size_t>(id) >= stack.layers.size())
                return malformed;
            const auto k = static_cast<std::uint64_t>(mesh.node_gid[i]) % block;
            auto& known = pruned_column[k];
            if (known >= 0 && known != id)
                return malformed;
            known = id;
        }
        // Entirely empty layers can lose interior (or all) planes. Recover only missing
        // void labels from the generated z axis and layer tops, never from n_elem_min.
        if (std::find(pruned_column.begin() + 1, pruned_column.end(), -1) != pruned_column.end()) {
            Real top = mesh.axes[2].front();
            std::size_t k = 1;
            for (std::size_t li = 0; li < stack.layers.size(); ++li) {
                const auto& layer = stack.layers[li];
                if (!(layer.thickness > 0) || !std::isfinite(layer.thickness))
                    return malformed;
                top += layer.thickness;
                while (k < block && mesh.axes[2][k] <= top) {
                    if (!std::isfinite(mesh.axes[2][k]) || mesh.axes[2][k] <= mesh.axes[2][k - 1])
                        return malformed;
                    if (pruned_column[k] < 0) {
                        if (!layer.material.empty() ||
                            li > static_cast<std::size_t>(std::numeric_limits<Local>::max()))
                            return malformed;
                        pruned_column[k] = static_cast<Local>(li);
                    }
                    ++k;
                }
            }
            if (k != block)
                return malformed;
        }
        if (pruned_column[0] < 0)
            pruned_column[0] = 0; // The bottom node does not contribute a cell.
        node_layers = pruned_column;
    }
    if (node_layers.size() < block || node_layers.size() % block != 0)
        return malformed;
    std::vector<Local> counts(stack.layers.size(), 0);
    for (std::size_t i = 0; i < node_layers.size(); ++i) {
        const auto id = node_layers[i];
        if (id < 0 || static_cast<std::size_t>(id) >= counts.size() || id != node_layers[i % block])
            return malformed;
        if (i > 0 && i < block) {
            if ((i > 1 && id < node_layers[i - 1]) ||
                counts[id] == std::numeric_limits<Local>::max())
                return malformed;
            ++counts[id];
        }
    }
    std::size_t total = 0;
    for (auto count : counts) {
        if (count < 1)
            return malformed;
        total += static_cast<std::size_t>(count);
    }
    if (total != nz)
        return malformed;
    return counts;
}
} // namespace chipcae::mesh
