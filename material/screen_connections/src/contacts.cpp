#include <algorithm>
#include <chipcae/material/screen_connections/contacts.hpp>
#include <clipper2/clipper.h>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <set>

namespace chipcae::material::screen_connections {
namespace {
using Real = long double;
struct Point {
    Real x, y;
};
struct Copper {
    Clipper2Lib::Paths64 paths;
    std::vector<Clipper2Lib::Rect64> bounds;
};
Real cross(Point a, Point b) {
    return a.x * b.y - a.y * b.x;
}
Real dot(Point a, Point b) {
    return a.x * b.x + a.y * b.y;
}
Point along(Point a, Point d, Real t) {
    return {a.x + t * d.x, a.y + t * d.y};
}
// Exact line/arc boundary integral: split each segment at its circle crossings.
// Inside portions contribute triangles; outside portions contribute sectors.
Real edge(Point a, Point b, Real r) {
    Point d{b.x - a.x, b.y - a.y};
    const Real aa = dot(d, d), bb = 2 * dot(a, d), cc = dot(a, a) - r * r;
    std::vector<Real> ts{0, 1};
    const Real disc = bb * bb - 4 * aa * cc;
    if (aa > 0 && disc > 0) {
        for (Real t : {(-bb - std::sqrt(disc)) / (2 * aa), (-bb + std::sqrt(disc)) / (2 * aa)})
            if (t > 0 && t < 1)
                ts.push_back(t);
    }
    std::sort(ts.begin(), ts.end());
    Real sum = 0;
    for (std::size_t i = 1; i < ts.size(); ++i) {
        const auto p = along(a, d, ts[i - 1]), q = along(a, d, ts[i]);
        const auto mid = along(a, d, (ts[i - 1] + ts[i]) / 2);
        sum += dot(mid, mid) < r * r ? cross(p, q) / 2
                                     : r * r * std::atan2(cross(p, q), dot(p, q)) / 2;
    }
    return sum;
}
Real disk(const Copper& copper, const geometry::ecad::Via& via, Real radius) {
    if (radius <= 0)
        return 0;
    Real result = 0;
    for (std::size_t index = 0; index < copper.paths.size(); ++index) {
        const auto& box = copper.bounds[index];
        if (box.right <= static_cast<Real>(via.position[0]) - radius ||
            box.left >= static_cast<Real>(via.position[0]) + radius ||
            box.bottom <= static_cast<Real>(via.position[1]) - radius ||
            box.top >= static_cast<Real>(via.position[1]) + radius)
            continue;
        const auto& path = copper.paths[index];
        for (std::size_t i = 0; i < path.size(); ++i) {
            const auto& a = path[i];
            const auto& b = path[(i + 1) % path.size()];
            result += edge({static_cast<Real>(a.x) - via.position[0],
                            static_cast<Real>(a.y) - via.position[1]},
                           {static_cast<Real>(b.x) - via.position[0],
                            static_cast<Real>(b.y) - via.position[1]},
                           radius);
        }
    }
    return result;
}
} // namespace
ContactAssessment assess_contacts(const geometry::ecad::EcadModel& model) {
    ContactAssessment out;
    auto fail = [&](std::string error) {
        out.error = std::move(error);
        return out;
    };
    if (!std::isfinite(model.dbu_m) || model.dbu_m <= 0 || model.layers.empty() ||
        !model.vias_missing_plating.empty())
        return fail("invalid contact model or unresolved plating");
    std::map<std::string, std::size_t> layers;
    std::vector<Copper> copper(model.layers.size());
    for (std::size_t i = 0; i < model.layers.size(); ++i) {
        const auto& layer = model.layers[i];
        if (layer.name.empty() || !layers.emplace(layer.name, i).second ||
            !std::isfinite(layer.thickness_m) || layer.thickness_m <= 0)
            return fail("invalid contact layer");
        if (!layer.copper)
            continue;
        Clipper2Lib::Paths64 paths;
        for (const auto& polygon : layer.polygons) {
            if (polygon.points.size() < 3)
                return fail("invalid copper polygon: " + layer.name);
            Clipper2Lib::Path64 path;
            for (const auto& p : polygon.points) {
                // Clipper's supported coordinate range is +/- 2^61.
                constexpr std::int64_t limit = (std::int64_t{1} << 61) - 1;
                if (p[0] < -limit || p[0] > limit || p[1] < -limit || p[1] > limit)
                    return fail("copper coordinate range: " + layer.name);
                path.emplace_back(p[0], p[1]);
            }
            if (Clipper2Lib::Area(path) == 0)
                return fail("degenerate copper polygon: " + layer.name);
            paths.push_back(std::move(path));
        }
        copper[i].paths = Clipper2Lib::Union(paths, Clipper2Lib::FillRule::NonZero);
        for (const auto& path : copper[i].paths)
            copper[i].bounds.push_back(Clipper2Lib::GetBounds(path));
    }
    std::set<std::string> ids;
    const Real scale = static_cast<Real>(model.dbu_m) * model.dbu_m;
    bool closed = true;
    for (const auto& via : model.vias) {
        const auto first = layers.find(via.start_layer), last = layers.find(via.end_layer);
        if (via.id.empty() || !ids.insert(via.id).second || first == layers.end() ||
            last == layers.end() || first->second >= last->second ||
            !model.layers[first->second].copper || !model.layers[last->second].copper)
            return fail("invalid via identity or interval: " + via.id);
        if (!std::isfinite(via.position[0]) || !std::isfinite(via.position[1]) ||
            via.plating_source.empty() || via.plating_reference.empty() ||
            !std::isfinite(via.outer_radius_dbu) || !std::isfinite(via.inner_radius_dbu) ||
            via.outer_radius_dbu <= 0 || via.inner_radius_dbu < 0 ||
            via.inner_radius_dbu >= via.outer_radius_dbu || via.slot_length_dbu != 0)
            return fail("unsupported via shape or missing source: " + via.id);
        std::vector<std::size_t> expected;
        for (auto k = first->second + 1; k < last->second; ++k)
            if (!model.layers[k].copper)
                expected.push_back(k);
        if (via.dielectric_layers != expected)
            return fail("invalid via dielectric interval: " + via.id);
        ViaContact record;
        record.id = via.id;
        record.source = via.padstack + "/" + std::to_string(via.parse_index) + "/" +
                        via.plating_source + "/" + via.plating_reference;
        record.first = first->second;
        record.last = last->second;
        const Real ro = via.outer_radius_dbu, ri = via.inner_radius_dbu;
        record.conductor_area_m2 =
            static_cast<double>(std::numbers::pi_v<Real> * (ro - ri) * (ro + ri) * scale);
        for (auto k = record.first; k <= record.last; ++k) {
            if (k < record.last)
                record.length_m += model.layers[k].thickness_m;
            if (!model.layers[k].copper)
                continue;
            const Real area = disk(copper[k], via, ro) - disk(copper[k], via, ri);
            // Bound cancellation noise; a tangency must never become a contact.
            const Real noise = 64 * std::numeric_limits<Real>::epsilon() * ro * ro;
            record.contacts.push_back({k, static_cast<double>(area > noise ? area * scale : 0)});
        }
        if (!std::isfinite(record.conductor_area_m2) || record.conductor_area_m2 <= 0 ||
            !std::isfinite(record.length_m) || record.length_m <= 0)
            return fail("unrepresentable via geometry: " + via.id);
        record.closed = record.contacts.front().area_m2 > 0 && record.contacts.back().area_m2 > 0;
        closed = closed && record.closed;
        out.vias.push_back(std::move(record));
    }
    out.accepted = closed;
    if (!closed)
        out.error = "open via endpoint contact";
    return out;
}
} // namespace chipcae::material::screen_connections
