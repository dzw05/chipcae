#include "internal.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <tuple>

namespace chipcae::geometry::ecad::screen_layers::detail {
namespace {
using Rect = std::array<std::int64_t, 4>;
void valid(const Rect& r, const std::string& src, const std::string& field) {
    constexpr auto limit = std::int64_t{2147483647};
    for (auto v : r)
        if (v < -limit || v > limit)
            reject(src, field, "Checked integer geometry range exceeded");
    if (r[0] >= r[2] || r[1] >= r[3])
        reject(src, field, "Nonpositive rectangle dimensions");
    const auto dx = r[2] - r[0], dy = r[3] - r[1];
    if (dx > std::numeric_limits<std::int64_t>::max() / dy)
        reject(src, field, "Integer area overflow");
}
Rect rectangle(const Polygon& p, const std::string& src, const std::string& field) {
    if (p.points.size() != 4)
        reject(src, field, "Only evidenced rectangles supported", "UNSUPPORTED");
    Rect r{p.points[0][0], p.points[0][1], p.points[0][0], p.points[0][1]};
    for (const auto& a : p.points) {
        r[0] = std::min(r[0], a[0]);
        r[1] = std::min(r[1], a[1]);
        r[2] = std::max(r[2], a[0]);
        r[3] = std::max(r[3], a[1]);
    }
    valid(r, src, field);
    std::set<std::array<std::int64_t, 2>> corners;
    for (std::size_t i = 0; i < 4; ++i) {
        const auto& a = p.points[i];
        const auto& b = p.points[(i + 1) % 4];
        if ((a[0] != r[0] && a[0] != r[2]) || (a[1] != r[1] && a[1] != r[3]) ||
            (a[0] != b[0] && a[1] != b[1]) || !corners.insert(a).second)
            reject(src, field, "Nonrectangular ring", "UNSUPPORTED");
    }
    return r;
}
bool inside(const Rect& a, const Rect& b) {
    return a[0] >= b[0] && a[1] >= b[1] && a[2] <= b[2] && a[3] <= b[3];
}
bool overlap(const Rect& a, const Rect& b) {
    return std::max(a[0], b[0]) < std::min(a[2], b[2]) &&
           std::max(a[1], b[1]) < std::min(a[3], b[3]);
}
std::vector<Rect> difference(const std::vector<Rect>& solids, const std::vector<Rect>& holes) {
    std::set<std::int64_t> xs, ys;
    for (const auto* list : {&solids, &holes})
        for (const auto& r : *list) {
            xs.insert(r[0]);
            xs.insert(r[2]);
            ys.insert(r[1]);
            ys.insert(r[3]);
        }
    // Explicit resource bound, never an approximation of unprocessed input.
    if (xs.size() > 4096 || ys.size() > 4096)
        reject("geometry",
               "polygons",
               "Rectangle arrangement exceeds leaf resource limit",
               "UNSUPPORTED");
    std::vector<std::int64_t> x(xs.begin(), xs.end()), y(ys.begin(), ys.end());
    std::vector<Rect> out;
    for (std::size_t j = 0; j + 1 < y.size(); ++j)
        for (std::size_t i = 0; i + 1 < x.size(); ++i) {
            Rect r{x[i], y[j], x[i + 1], y[j + 1]};
            if (std::any_of(
                    solids.begin(), solids.end(), [&](const auto& s) { return inside(r, s); }) &&
                !std::any_of(
                    holes.begin(), holes.end(), [&](const auto& s) { return inside(r, s); })) {
                // Coalesce each scan row before stitching identical spans vertically.
                if (!out.empty() && out.back()[1] == r[1] && out.back()[3] == r[3] &&
                    out.back()[2] == r[0])
                    out.back()[2] = r[2];
                else
                    out.push_back(r);
            }
        }
    std::vector<Rect> merged;
    for (const auto& r : out) {
        auto prior = std::find_if(merged.begin(), merged.end(), [&](const auto& a) {
            return a[0] == r[0] && a[2] == r[2] && a[3] == r[1];
        });
        if (prior == merged.end())
            merged.push_back(r);
        else
            (*prior)[3] = r[3];
    }
    return merged;
}
} // namespace
void project(const EcadModel& model, const AdaptContextV1& c, ProjectionV1& p) {
    const auto board = rectangle(model.outline, model.id, "outline");
    auto axis = [&](const std::vector<std::int64_t>& values,
                    std::vector<double>& si,
                    const std::string& field) {
        if (values.size() < 2 || values.size() > 4096)
            reject(model.id, field, "Missing or excessive axis plan");
        for (std::size_t i = 0; i < values.size(); ++i) {
            if (values[i] < -2147483647LL || values[i] > 2147483647LL ||
                (i && values[i] <= values[i - 1]))
                reject(model.id, field, "Axes must increase within checked range");
            si.push_back(static_cast<double>(values[i]) * 1e-6);
        }
    };
    axis(c.x_um, p.x_m, "x_um");
    axis(c.y_um, p.y_m, "y_um");
    if (p.x_m.front() != static_cast<double>(board[0]) * model.dbu_m ||
        p.x_m.back() != static_cast<double>(board[2]) * model.dbu_m ||
        p.y_m.front() != static_cast<double>(board[1]) * model.dbu_m ||
        p.y_m.back() != static_cast<double>(board[3]) * model.dbu_m)
        reject(model.id, "dbu_m", "SI axis plan and source footprint disagree");
    for (std::size_t k = 0; k < model.layers.size(); ++k) {
        const auto& l = model.layers[k];
        const auto& src = p.sources[k];
        if (!l.copper) {
            if (src.openings && !src.openings->empty())
                reject(src.location,
                       "openings",
                       "v1 cannot express non-copper window filling",
                       "UNSUPPORTED");
            continue;
        }
        if (l.metal == l.material)
            reject(src.location,
                   "material",
                   "v1 cannot distinguish same-material copper and background provenance",
                   "UNSUPPORTED");
        std::vector<Rect> solids, holes;
        if (l.polygons.empty())
            reject(src.location, "polygons", "Missing source copper geometry");
        for (const auto* list : {&l.polygons, &*src.openings})
            for (const auto& poly : *list) {
                auto r = rectangle(poly, src.location, "polygons");
                if (!inside(r, board))
                    reject(src.location, "polygons", "Source ring outside footprint");
                (list == &l.polygons ? solids : holes).push_back(r);
            }
        CoverageV1 cov;
        cov.layer = l.name;
        cov.copper_rectangles_dbu = difference(solids, holes);
        for (const auto& r : cov.copper_rectangles_dbu) {
            const auto area = (r[2] - r[0]) * (r[3] - r[1]);
            if (area > std::numeric_limits<std::int64_t>::max() - cov.copper_area_dbu2)
                reject(src.location, "polygons", "Union area overflow");
            cov.copper_area_dbu2 += area;
        }
        cov.copper_volume_m3 =
            static_cast<double>(cov.copper_area_dbu2) * model.dbu_m * model.dbu_m * l.thickness_m;
        if (!std::isfinite(cov.copper_volume_m3) ||
            (cov.copper_area_dbu2 > 0 && cov.copper_volume_m3 <= 0))
            reject(model.id, "dbu_m", "Volume overflow/underflow");
        p.coverage.push_back(std::move(cov));
    }
    struct Region {
        Rect r;
        std::string layer, material;
        std::int64_t source;
        std::optional<std::string> die;
    };
    std::vector<Region> regions;
    std::set<std::string> layer_ids, material_ids, die_ids;
    for (const auto& l : p.layers)
        layer_ids.insert(l.source);
    for (const auto& m : c.materials)
        material_ids.insert(m.id);
    auto check_region = [&](const Rect& r,
                            const std::string& layer,
                            const std::string& material,
                            const std::string& src) {
        valid(r, src, "rect_um");
        if (!layer_ids.contains(layer))
            reject(src, "layer", "Unknown physical layer");
        if (!material_ids.contains(material))
            reject(src, "material", "Unknown material");
        if (r[0] < c.x_um.front() || r[2] > c.x_um.back() || r[1] < c.y_um.front() ||
            r[3] > c.y_um.back())
            reject(src, "rect_um", "Region outside footprint");
        for (auto x : {r[0], r[2]})
            if (!std::binary_search(c.x_um.begin(), c.x_um.end(), x))
                reject(src, "rect_um", "Region edge absent from axis plan", "UNSUPPORTED");
        for (auto y : {r[1], r[3]})
            if (!std::binary_search(c.y_um.begin(), c.y_um.end(), y))
                reject(src, "rect_um", "Region edge absent from axis plan", "UNSUPPORTED");
    };
    std::int64_t prior = 0;
    for (std::size_t i = 0; i < c.material_blocks.size(); ++i) {
        const auto& b = c.material_blocks[i];
        const auto* id = std::get_if<std::int64_t>(&b.id);
        if (!id || *id <= prior || *id > 9007199254740991LL)
            reject("material_blocks[0]",
                   "block_id",
                   "Block IDs must be positive safe integers in strictly increasing input order");
        prior = *id;
        const auto src = "material_blocks[" + std::to_string(i) + "]";
        check_region(b.rect_um, b.layer, b.material, src);
        regions.push_back({b.rect_um, b.layer, b.material, *id, std::nullopt});
    }
    if (p.dies.empty())
        reject(model.id, "dies", "At least one die required");
    for (const auto& d : p.dies) {
        if (d.id.empty() || !die_ids.insert(d.id).second)
            reject(d.id, "die_id", "Duplicate or empty die identity");
        check_region(d.rect_um, d.layer, d.material, d.id);
        if (!std::isfinite(d.power_W) || d.power_W < 0)
            reject(d.id, "power_W", "Invalid die power");
        for (const auto& s : d.spots) {
            valid(s, d.id, "spots");
            if (!inside(s, d.rect_um))
                reject(d.id, "spots", "Spot outside die");
        }
        regions.push_back({d.rect_um, d.layer, d.material, -1, d.id});
    }
    for (std::size_t i = 0; i < regions.size(); ++i)
        for (std::size_t j = 0; j < i; ++j)
            if (regions[i].layer == regions[j].layer && overlap(regions[i].r, regions[j].r))
                reject(regions[j].source > 0 ? "material_blocks[" + std::to_string(j) + "]"
                                             : *regions[i].die,
                       "rect_um",
                       "Block/die regions overlap");
    // Copper is an evidenced replacement region, not added on top of background volume.
    for (const auto& cov : p.coverage) {
        const auto li = static_cast<std::size_t>(
            std::find_if(p.layers.begin(),
                         p.layers.end(),
                         [&](const auto& l) { return l.source == cov.layer; }) -
            p.layers.begin());
        for (const auto& r : cov.copper_rectangles_dbu) {
            Rect indices{};
            for (std::size_t n = 0; n < 4; ++n) {
                const auto& a = n % 2 == 0 ? p.x_m : p.y_m;
                const auto v = static_cast<double>(r[n]) * model.dbu_m;
                auto it = std::find(a.begin(), a.end(), v);
                if (it == a.end())
                    reject(p.sources[li].location,
                           "polygons",
                           "Copper boundary absent from axis plan",
                           "UNSUPPORTED");
                indices[n] = static_cast<std::int64_t>(it - a.begin());
            }
            Rect um{c.x_um[static_cast<std::size_t>(indices[0])],
                    c.y_um[static_cast<std::size_t>(indices[1])],
                    c.x_um[static_cast<std::size_t>(indices[2])],
                    c.y_um[static_cast<std::size_t>(indices[3])]};
            for (const auto& region : regions)
                if (region.layer == cov.layer && overlap(region.r, um))
                    reject(cov.layer,
                           "rect_um",
                           "Explicit region overlaps copper replacement",
                           "UNSUPPORTED");
            regions.push_back({um, cov.layer, p.layers[li].metal, 0, std::nullopt});
        }
    }
    for (std::size_t k = 0; k < p.layers.size(); ++k) {
        for (std::size_t j = 0; j + 1 < c.y_um.size(); ++j) {
            std::size_t i = 0;
            auto owner = [&](std::size_t x) -> const Region* {
                Rect cell{c.x_um[x], c.y_um[j], c.x_um[x + 1], c.y_um[j + 1]};
                for (const auto& r : regions)
                    if (r.layer == p.layers[k].source && inside(cell, r.r))
                        return &r;
                return nullptr;
            };
            while (i + 1 < c.x_um.size()) {
                const auto* r = owner(i);
                const auto start = i++;
                // Copper union cells share the layer+metal provenance; input blocks/dies retain
                // identity.
                auto same = [&](const Region* a, const Region* b) {
                    if (!a || !b)
                        return a == b;
                    return a->source == b->source && a->die == b->die && a->material == b->material;
                };
                while (i + 1 < c.x_um.size() && same(r, owner(i)))
                    ++i;
                PartitionV1 row{0,
                                r ? r->source : 0,
                                {static_cast<std::int64_t>(start),
                                 static_cast<std::int64_t>(i),
                                 static_cast<std::int64_t>(j),
                                 static_cast<std::int64_t>(j + 1),
                                 static_cast<std::int64_t>(k),
                                 static_cast<std::int64_t>(k + 1)},
                                p.layers[k].source,
                                r ? r->material : p.layers[k].material,
                                r ? r->die : std::nullopt};
                auto match =
                    std::find_if(p.partitions.begin(), p.partitions.end(), [&](const auto& a) {
                        return a.layer == row.layer && a.source_id == row.source_id &&
                               a.material == row.material && a.die_id == row.die_id &&
                               a.bounds[0] == row.bounds[0] && a.bounds[1] == row.bounds[1] &&
                               a.bounds[3] == row.bounds[2];
                    });
                if (match == p.partitions.end())
                    p.partitions.push_back(row);
                else
                    match->bounds[3] = row.bounds[3];
            }
        }
    }
    std::sort(p.partitions.begin(), p.partitions.end(), [](const auto& a, const auto& b) {
        return std::tie(
                   a.bounds[4], a.bounds[2], a.bounds[0], a.bounds[5], a.bounds[3], a.bounds[1]) <
               std::tie(
                   b.bounds[4], b.bounds[2], b.bounds[0], b.bounds[5], b.bounds[3], b.bounds[1]);
    });
    for (std::size_t i = 0; i < p.partitions.size(); ++i)
        p.partitions[i].block_id = static_cast<std::int64_t>(i);
}
} // namespace chipcae::geometry::ecad::screen_layers::detail
