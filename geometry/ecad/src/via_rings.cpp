#include "via_rings.hpp"

#include <algorithm>
#include <cmath>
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
long double twice_area(const Polygon& polygon) {
    long double sum = 0;
    for (std::size_t i = 0; i < polygon.points.size(); ++i) {
        const auto& a = polygon.points[i];
        const auto& b = polygon.points[(i + 1) % polygon.points.size()];
        sum += static_cast<long double>(a[0]) * b[1] - static_cast<long double>(b[0]) * a[1];
    }
    return sum;
}
struct RingTemplate {
    Polygon polygon;
    ViaRingDeviation deviation;
    bool exceeded = false;
};
RingTemplate make_template(double radius) {
    if (!(radius > 0) || !std::isfinite(radius) || radius / dbu > 0x1p50)
        throw std::invalid_argument("via radius exceeds representable polyset range");
    const double r = radius / dbu;
    const double requested = 4 * std::ceil(std::numbers::pi * std::sqrt(2 * r / 3) / 4);
    const auto n = static_cast<int>(std::clamp(requested, 8., 64.));
    const double angle = 2 * std::numbers::pi / n;
    const double corrected = r * std::sqrt(angle / std::sin(angle));
    RingTemplate result;
    std::vector<std::array<double, 2>> ideal;
    for (int i = 0; i < n; ++i) {
        ideal.push_back({corrected * std::cos(angle * i), corrected * std::sin(angle * i)});
        result.polygon.points.push_back(
            {std::llround(ideal.back()[0]), std::llround(ideal.back()[1])});
    }
    // Greedily improve the integer shoelace area. Each coordinate stays within
    // one DBU of the equal-area ideal vertex, including all subsequent moves.
    const long double target = 2 * std::numbers::pi_v<long double> * r * r;
    long double current = twice_area(result.polygon);
    for (;;) {
        long double best = std::abs(current - target), best_delta = 0;
        std::size_t vertex = 0, axis = 0;
        int step = 0;
        for (std::size_t i = 0; i < ideal.size(); ++i) {
            const auto& prev = result.polygon.points[(i + ideal.size() - 1) % ideal.size()];
            const auto& next = result.polygon.points[(i + 1) % ideal.size()];
            for (std::size_t a = 0; a < 2; ++a)
                for (int d : {-1, 1}) {
                    const auto candidate = result.polygon.points[i][a] + d;
                    if (std::abs(static_cast<double>(candidate) - ideal[i][a]) > 1)
                        continue;
                    const auto delta = static_cast<long double>(d) *
                                       (a == 0 ? next[1] - prev[1] : prev[0] - next[0]);
                    const auto error = std::abs(current + delta - target);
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
        result.polygon.points[vertex][axis] += step;
        current += best_delta;
    }
    normalize_via_ring(result.polygon, false);
    double deviation = 0;
    for (const auto& p : result.polygon.points)
        deviation = std::max(
            deviation,
            std::abs(std::hypot(static_cast<double>(p[0]), static_cast<double>(p[1])) * dbu -
                     radius));
    result.deviation = {radius, n, deviation};
    result.exceeded = requested > 64 && deviation > dbu / 2;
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
std::vector<ViaRingLayer> build_via_rings(const EcadModel& model) {
    std::vector<ViaRingLayer> result(model.layers.size());
    std::map<double, RingTemplate> templates;
    std::vector<std::set<double>> deviations(model.layers.size());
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
    for (const auto& via : model.vias) {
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
                auto found = templates.find(radius);
                if (found == templates.end())
                    found = templates.emplace(radius, make_template(radius)).first;
                const auto& shape = found->second;
                auto polygon = shape.polygon;
                for (std::size_t axis = 0; axis < 2; ++axis) {
                    const long double center = std::round(
                        static_cast<long double>(via.position[axis]) * model.dbu_m / dbu);
                    if (!std::isfinite(center) || std::abs(center) >= 0x1p60L)
                        throw std::invalid_argument(
                            "via center exceeds representable polyset range");
                    for (auto& p : polygon.points)
                        p[axis] += static_cast<std::int64_t>(center);
                }
                normalize_via_ring(polygon, hole);
                layer.polygons.push_back(std::move(polygon));
                if (shape.exceeded)
                    deviations[i].insert(radius);
            }
        }
    }
    for (std::size_t i = 0; i < result.size(); ++i) {
        if (!uniform[i])
            result[i].thickness_m.reset();
        result[i].references.reserve(references[i].size());
        for (const auto& [from_map, reference] : references[i])
            result[i].references.emplace_back(reference);
        for (const auto radius : deviations[i])
            result[i].deviations.push_back(templates.at(radius).deviation);
    }
    return result;
}
} // namespace chipcae::geometry::ecad::detail
