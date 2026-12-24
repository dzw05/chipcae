#include "via_rings.hpp"

#include <algorithm>
#include <clipper2/clipper.h>
#include <cmath>
#include <compare>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace chipcae::geometry::ecad::detail {
namespace {
constexpr double dbu = 1e-7;
using Wide = __int128_t;
Wide twice_area(const Polygon& polygon) {
    Wide sum = 0;
    for (std::size_t i = 0; i < polygon.points.size(); ++i) {
        const auto& a = polygon.points[i];
        const auto& b = polygon.points[(i + 1) % polygon.points.size()];
        // A determinant of two int64 points fits in a signed 128-bit integer.
        const Wide term = static_cast<Wide>(a[0]) * b[1] - static_cast<Wide>(b[0]) * a[1];
        if (__builtin_add_overflow(sum, term, &sum))
            throw std::invalid_argument("via ring area exceeds representable range");
    }
    return sum;
}
struct RingTemplate {
    Polygon polygon;
    ViaRingDeviation deviation;
    bool exceeded = false;
};
struct RingKey {
    double radius_m, length_m, theta;
    int n;
    auto operator<=>(const RingKey&) const = default;
};

using Point = std::array<std::int64_t, 2>;
using Ideal = std::array<double, 2>;

// Both ends contribute to a measured span. Split its allowed expansion evenly
// about the origin, keeping the nearest lattice point when it already fits.
struct SlotBounds {
    double u, v, half_length, half_width;
    double excess(const Point& p) const {
        return std::max({0.,
                         std::abs(u * p[0] + v * p[1]) - half_length,
                         std::abs(u * p[1] - v * p[0]) - half_width});
    }
    void constrain(Point& p, const Ideal& ideal) const {
        while (excess(p) > 0) {
            auto best = p;
            for (std::size_t axis = 0; axis < 2; ++axis)
                for (int step : {-1, 1}) {
                    auto next = p;
                    next[axis] += step;
                    if (std::abs(next[axis] - ideal[axis]) <= 1 && excess(next) < excess(best))
                        best = next;
                }
            if (best == p)
                break;
            p = best;
        }
    }
};

RingTemplate make_template(const RingKey& key, bool capped) {
    const auto [radius, length, theta, n] = key;
    const double r = radius / dbu, s = length / dbu;
    const double angle = 2 * std::numbers::pi / n;
    RingTemplate result;
    std::vector<Ideal> ideal;
    long double target = 2 * std::numbers::pi_v<long double> * r * r;
    std::optional<SlotBounds> bounds;
    if (s > 0) {
        target += 4.L * r * s;
        const double area = static_cast<double>(target / 2);
        const double a = n * std::sin(angle) / 2;
        // Positive root of a*rho^2 + 2*s*rho = area, rationalized for long slots.
        const double rho = area / (std::sqrt(s * s + a * area) + s);
        const double u = std::cos(theta), v = std::sin(theta);
        const double half_width = r + (rho - r) / 2 + 1;
        bounds = SlotBounds{u, v, s / 2 + half_width, half_width};
        for (int end : {1, -1}) {
            const int first = end > 0 ? -n / 4 : n / 4;
            for (int k = first; k <= first + n / 2; ++k) {
                const double phi = theta + angle * k;
                ideal.push_back(
                    {end * s / 2 * u + rho * std::cos(phi), end * s / 2 * v + rho * std::sin(phi)});
            }
        }
        result.deviation = {radius, n, (rho - r) * dbu};
    } else {
        const double corrected = r * std::sqrt(angle / std::sin(angle));
        for (int i = 0; i < n; ++i)
            ideal.push_back({corrected * std::cos(angle * i), corrected * std::sin(angle * i)});
    }
    auto& points = result.polygon.points;
    points.reserve(ideal.size());
    for (const auto& vertex : ideal) {
        // r and s are at most 2^50, so rounding, +/-1 and neighbor differences fit int64.
        Point point{std::llround(vertex[0]), std::llround(vertex[1])};
        if (bounds)
            bounds->constrain(point, vertex);
        points.push_back(point);
    }
    // Greedily improve the integer shoelace area. Strict improvement preserves
    // the first move in vertex, coordinate, then step order for equal errors.
    Wide current = twice_area(result.polygon);
    for (;;) {
        long double best = std::abs(static_cast<long double>(current) - target);
        std::int64_t best_delta = 0;
        std::size_t vertex = 0, axis = 0;
        int step = 0;
        for (std::size_t i = 0; i < ideal.size(); ++i) {
            const auto& prev = points[(i + ideal.size() - 1) % ideal.size()];
            const auto& next = points[(i + 1) % ideal.size()];
            for (std::size_t a = 0; a < 2; ++a)
                for (int d : {-1, 1}) {
                    auto candidate = points[i];
                    candidate[a] += d;
                    if (std::abs(candidate[a] - ideal[i][a]) > 1 ||
                        (bounds && bounds->excess(candidate) > bounds->excess(points[i])))
                        continue;
                    const auto delta = d * (a == 0 ? next[1] - prev[1] : prev[0] - next[0]);
                    const auto error = std::abs(static_cast<long double>(current + delta) - target);
                    if (error < best) {
                        best = error;
                        best_delta = delta;
                        vertex = i;
                        axis = a;
                        step = d;
                    }
                }
        }
        if (step == 0)
            break;
        points[vertex][axis] += step;
        current += best_delta;
    }
    normalize_via_ring(result.polygon, false);
    if (!bounds) {
        double deviation = 0;
        for (const auto& p : points)
            deviation = std::max(
                deviation,
                std::abs(std::hypot(static_cast<double>(p[0]), static_cast<double>(p[1])) * dbu -
                         radius));
        result.deviation = {radius, n, deviation};
    }
    result.exceeded = capped && result.deviation.max_deviation_m > dbu / 2;
    return result;
}
} // namespace
void normalize_via_ring(Polygon& polygon, bool hole) {
    const auto area = twice_area(polygon);
    if (area == 0)
        throw std::invalid_argument("degenerate via ring");
    if ((area < 0) != hole)
        std::reverse(polygon.points.begin(), polygon.points.end());
}
double via_ring_dbu(const EcadModel& model) {
    // Refine by decades until center quantization is bounded by binary64 conversion
    // roundoff. This is a representation check, independent of any contact tolerance.
    double grid = dbu;
    for (int refinement = 0; refinement <= 8; ++refinement, grid /= 10) {
        bool exact = true;
        for (const auto& via : model.vias)
            for (const auto coordinate : via.position) {
                const long double scaled =
                    static_cast<long double>(coordinate) * model.dbu_m / grid;
                if (!std::isfinite(scaled) || std::abs(scaled) >= 0x1p60L)
                    throw std::invalid_argument("via center exceeds representable polyset range");
                const long double roundoff = std::min(1e-6L,
                                                      16 * std::numeric_limits<double>::epsilon() *
                                                          std::max(1.L, std::abs(scaled)));
                exact &= std::abs(scaled - std::round(scaled)) <= roundoff;
            }
        if (exact)
            return grid;
    }
    throw std::invalid_argument("via center precision exceeds supported polyset grid");
}
std::vector<ViaRingLayer> build_via_rings(const EcadModel& model, double output_dbu) {
    const long double factor = std::round(static_cast<long double>(dbu) / output_dbu);
    if (!(output_dbu > 0) || !std::isfinite(output_dbu) || factor < 1 || factor > 1e8L ||
        std::abs(factor * output_dbu / dbu - 1) > 1e-12L)
        throw std::invalid_argument("invalid via output grid");
    std::vector<ViaRingLayer> result(model.layers.size());
    std::map<RingKey, RingTemplate> templates;
    using DeviationKey = std::pair<double, int>;
    std::vector<std::map<DeviationKey, double>> deviations(model.layers.size());
    // Sort by whether the source is a map (file first), then by the full reference bytes.
    using Reference = std::pair<bool, std::string_view>;
    std::vector<std::set<Reference>> references(model.layers.size());
    std::vector<bool> uniform(model.layers.size(), true);
    auto layer_index = [&](const auto& name) {
        return static_cast<std::size_t>(
            std::find_if(model.layers.begin(),
                         model.layers.end(),
                         [&](const auto& l) { return l.name == name; }) -
            model.layers.begin());
    };
    for (std::size_t owner = 0; owner < model.vias.size(); ++owner) {
        const auto& via = model.vias[owner];
        const auto start = layer_index(via.start_layer), end = layer_index(via.end_layer);
        if (start == model.layers.size() || end == model.layers.size())
            continue;
        const bool from_map = via.plating_source == "map";
        for (std::size_t i = std::min(start, end) + 1; i < std::max(start, end); ++i) {
            if (model.layers[i].copper)
                continue;
            auto& layer = result[i];
            const auto& metal = model.layers[start].metal;
            if (layer.count && layer.metal != metal)
                layer.mixed_metal = true;
            layer.metal = metal;
            const double wall = via.plating_thickness_m;
            if (!layer.count)
                layer.thickness_m = wall;
            else if (layer.thickness_m && *layer.thickness_m != wall)
                uniform[i] = false;
            ++layer.count;
            layer.file_source |= via.plating_source == "file";
            layer.map_source |= from_map;
            references[i].emplace(from_map, via.plating_reference);
            for (bool hole : {false, true}) {
                const double radius =
                    (hole ? via.inner_radius_dbu : via.outer_radius_dbu) * model.dbu_m;
                if (hole && radius <= 0)
                    continue;
                if (!(radius > 0) || !std::isfinite(radius) || radius / dbu > 0x1p50)
                    throw std::invalid_argument("via radius exceeds representable polyset range");
                const double length = via.slot_length_dbu * model.dbu_m;
                const double theta = length > 0 ? via.slot_angle_rad : 0;
                if (!std::isfinite(length) || length < 0 || length / dbu > 0x1p50 ||
                    !std::isfinite(theta))
                    throw std::invalid_argument("via slot exceeds representable polyset range");
                const double r = radius / dbu;
                const double requested = 4 * std::ceil(std::numbers::pi * std::sqrt(2 * r / 3) / 4);
                const int n = static_cast<int>(std::clamp(requested, 8., 64.));
                const RingKey key{radius, length, theta, n};
                auto found = templates.find(key);
                if (found == templates.end())
                    found = templates.emplace(key, make_template(key, requested > 64)).first;
                const auto& shape = found->second;
                auto polygon = shape.polygon;
                for (std::size_t axis = 0; axis < 2; ++axis) {
                    const long double center = std::round(
                        static_cast<long double>(via.position[axis]) * model.dbu_m / output_dbu);
                    if (!std::isfinite(center) || std::abs(center) >= 0x1p60L)
                        throw std::invalid_argument(
                            "via center exceeds representable polyset range");
                    // Template offsets stay below 2^51, leaving headroom for translation.
                    for (auto& p : polygon.points) {
                        const long double value = p[axis] * factor + center;
                        if (std::abs(value) >= 0x1p60L)
                            throw std::invalid_argument(
                                "via translated coordinate exceeds polyset range");
                        p[axis] = static_cast<std::int64_t>(value);
                    }
                }
                normalize_via_ring(polygon, hole);
                layer.polygons.push_back(std::move(polygon));
                layer.owners.push_back(owner);
                if (shape.exceeded) {
                    auto& maximum = deviations[i][{radius, n}];
                    maximum = std::max(maximum, shape.deviation.max_deviation_m);
                }
            }
        }
    }
    for (std::size_t i = 0; i < result.size(); ++i) {
        if (!uniform[i])
            result[i].thickness_m.reset();
        result[i].references.reserve(references[i].size());
        for (const auto& [from_map, reference] : references[i])
            result[i].references.emplace_back(reference);
        for (const auto& [key, maximum] : deviations[i])
            result[i].deviations.push_back({key.first, key.second, maximum});
    }
    return result;
}

bool rebuild_via_fractions(EcadModel& model, std::string* error, ViaFractionPolicy policy) {
    // A mapped hole can add a new layer or extend the previous bounding cell.
    std::vector<ViaFraction> cells(model.layers.size());
    std::vector<bool> has_slot(model.layers.size());
    for (const auto& via : model.vias) {
        std::array<double, 2> extent{via.outer_radius_dbu, via.outer_radius_dbu};
        if (via.slot_length_dbu > 0) {
            extent[0] += via.slot_length_dbu / 2 * std::abs(std::cos(via.slot_angle_rad));
            extent[1] += via.slot_length_dbu / 2 * std::abs(std::sin(via.slot_angle_rad));
        }
        for (const auto i : via.dielectric_layers) {
            if (i >= cells.size())
                continue;
            auto& cell = cells[i];
            cell.layer = i;
            has_slot[i] = has_slot[i] || via.slot_length_dbu > 0;
            for (std::size_t axis = 0; axis < 2; ++axis) {
                const double lo = via.position[axis] - extent[axis];
                const double hi = via.position[axis] + extent[axis];
                cell.lower[axis] = cell.via_count ? std::min(cell.lower[axis], lo) : lo;
                cell.upper[axis] = cell.via_count ? std::max(cell.upper[axis], hi) : hi;
            }
            ++cell.via_count;
        }
    }
    auto& fractions = model.via_fractions;
    fractions.clear();
    // File export consumes the rings, so round-only layers need no automatic area evaluation.
    if (policy == ViaFractionPolicy::FullModel) {
        for (const auto& cell : cells)
            if (cell.via_count && !has_slot[cell.layer])
                fractions.push_back(cell);
        rasterize_vias(model, fractions);
    }
    if (std::none_of(has_slot.begin(), has_slot.end(), [](bool slot) { return slot; }))
        return true;

    // The automatic cell encloses every via. For slot-bearing layers use the same
    // NonZero copper as the sidecar, including round vias and coincident walls.
    try {
        const double output_dbu = via_ring_dbu(model);
        const auto layers = build_via_rings(model, output_dbu);
        for (auto& cell : cells) {
            if (!cell.via_count || !has_slot[cell.layer])
                continue;
            Clipper2Lib::Paths64 paths;
            for (const auto& polygon : layers[cell.layer].polygons) {
                auto& path = paths.emplace_back();
                for (const auto& p : polygon.points)
                    path.emplace_back(p[0], p[1]);
            }
            Wide area = 0;
            for (const auto& path : Clipper2Lib::Union(paths, Clipper2Lib::FillRule::NonZero)) {
                Polygon polygon;
                for (const auto& p : path)
                    polygon.points.push_back({p.x, p.y});
                if (__builtin_add_overflow(area, twice_area(polygon), &area))
                    throw std::invalid_argument("via layer area exceeds representable range");
            }
            const double box = (cell.upper[0] - cell.lower[0]) * (cell.upper[1] - cell.lower[1]);
            const double scale = output_dbu / model.dbu_m;
            cell.fraction =
                std::clamp(static_cast<double>(area) * .5 * scale * scale / box, 0., 1.);
            fractions.push_back(cell);
        }
    } catch (const std::invalid_argument& e) {
        if (error)
            *error = e.what();
        return false;
    }
    std::sort(fractions.begin(), fractions.end(), [](const auto& a, const auto& b) {
        return a.layer < b.layer;
    });
    return true;
}
} // namespace chipcae::geometry::ecad::detail
