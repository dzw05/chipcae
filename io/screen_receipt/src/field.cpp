#include "package.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
namespace chipcae::io::screen_receipt {
namespace {
// Error-free partial sums; final half-even adjustment avoids order-dependent totals.
double sum(const std::vector<double>& values) {
    std::vector<double> partials;
    for (double x : values) {
        std::size_t i = 0;
        for (double y : partials) {
            if (std::abs(x) < std::abs(y))
                std::swap(x, y);
            const double hi = x + y, lo = y - (hi - x);
            if (lo != 0)
                partials[i++] = lo;
            x = hi;
        }
        partials.resize(i);
        partials.push_back(x);
    }
    double hi = 0, lo = 0;
    while (!partials.empty()) {
        const double x = hi, y = partials.back();
        partials.pop_back();
        hi = x + y;
        lo = y - (hi - x);
        if (lo != 0)
            break;
    }
    if (!partials.empty() && ((lo < 0 && partials.back() < 0) || (lo > 0 && partials.back() > 0))) {
        const double y = lo * 2, x = hi + y;
        if (y == x - hi)
            hi = x;
    }
    return hi;
}
Json point(const Json& c) {
    Json xyz = Json(jsoncons::json_array_arg);
    for (const auto& x : c.at("xyz_m").array_range())
        xyz.push_back(x.as<double>() * 1e6);
    const double t = c.at("T_cell_K").as<double>() - 273.15;
    return Json{
        jsoncons::json_object_arg,
        {{"die_id", c.at("die_id")},
         {"material_side", c.get_value_or<Json>("material_side", c.at("die_id"))},
         {"read_method", "cv-cell/1"},
         {"xyz_um", xyz},
         {"cv_id", c.at("cv_id")},
         {"parts", c.get_value_or<Json>("parts", Json(jsoncons::json_array_arg, {c.at("cv_id")}))},
         {"temperature_C", t},
         {"rise_ambient_K", t - c.get_value_or<double>("ambient_C", 35.)}}};
}
bool before(const Json& a, const Json& b) {
    const double ta = a.at("temperature_C").as<double>(), tb = b.at("temperature_C").as<double>();
    if (ta != tb)
        return ta > tb;
    for (const char* key : {"die_id", "xyz_um", "material_side", "cv_id", "parts"}) {
        if (a.at(key) != b.at(key))
            return a.at(key) < b.at(key);
    }
    return false;
}
} // namespace
Json inspect_sources(const Json& input, const Json& cells, const Json& rows) {
    Json powers = Json(jsoncons::json_array_arg);
    std::vector<double> package;
    for (const auto& die : input.at("dies").array_range()) {
        std::vector<Json> spots{nullptr};
        for (const auto& spot : die.at("spots").array_range())
            spots.push_back(spot.at("spot_id"));
        for (const auto& spot : spots) {
            std::vector<double> terms;
            for (const auto& row : rows.array_range())
                if (row.at("die_id") == die.at("die_id") && row.at("spot_id") == spot)
                    terms.push_back(row.at("power_W").as<double>());
            double p = sum(terms);
            powers.push_back(p);
            package.push_back(p);
        }
    }
    Json geometric = Json(jsoncons::json_array_arg), discrete = Json(jsoncons::json_array_arg);
    for (int d = 0; d < 3; ++d) {
        std::vector<double> g, l;
        for (const auto& row : rows.array_range()) {
            g.push_back(row.at("geometry_moment_Wm").at(d).as<double>());
            const auto id = row.at("cv_id").as<std::size_t>();
            l.push_back(row.at("power_W").as<double>() *
                        cells.at(id).at("xyz_m").at(d).as<double>());
        }
        geometric.push_back(sum(g));
        discrete.push_back(sum(l));
    }
    return Json{jsoncons::json_object_arg,
                {{"source_power_W", powers},
                 {"geometry_moment_Wm", geometric},
                 {"load_moment_Wm", discrete},
                 {"package_W", sum(package)}}};
}
Json search_dies(const Json& input, const Json& cells) {
    Json dies = Json(jsoncons::json_array_arg);
    for (const auto& die : input.at("dies").array_range()) {
        Json candidates = Json(jsoncons::json_array_arg);
        std::vector<double> weighted, volumes;
        for (const auto& c : cells.array_range())
            if (c.at("die_id") == die.at("die_id")) {
                if (c.at("volume_m3").as<double>() <= 0)
                    throw CodecError({"INTEGRITY_FAILED",
                                      die.at("die_id").as<std::string>(),
                                      "/dies",
                                      "nonpositive volume"});
                candidates.push_back(point(c));
                double v = c.at("volume_m3").as<double>();
                volumes.push_back(v);
                weighted.push_back(v * c.at("T_cell_K").as<double>());
            }
        if (candidates.empty())
            throw CodecError({"INTEGRITY_FAILED",
                              die.at("die_id").as<std::string>(),
                              "/dies",
                              "die has no support"});
        std::sort(candidates.array_range().begin(), candidates.array_range().end(), before);
        Json outside_peak = nullptr;
        std::vector<double> outside_volumes;
        // Work within each actual support box, cutting at all spot edges. Every
        // uncovered positive-volume box contributes once, including overlap unions.
        for (const auto& cell : cells.array_range())
            if (cell.at("die_id") == die.at("die_id")) {
                const auto boxes = cell.get_value_or<Json>(
                    "boxes", Json(jsoncons::json_array_arg, {cell.at("bounds_m")}));
                for (const auto& support : boxes.array_range()) {
                    const auto bounds = support.as<std::vector<std::vector<double>>>();
                    if (bounds.size() != 3)
                        throw CodecError(
                            {"INPUT_INVALID", "cv", "/bounds_m", "box needs three axes"});
                    for (const auto& axis : bounds)
                        if (axis.size() != 2 || !(axis[1] > axis[0]))
                            throw CodecError(
                                {"INPUT_INVALID", "cv", "/bounds_m", "nonpositive box"});
                    std::vector<double> xs{bounds[0][0], bounds[0][1]},
                        ys{bounds[1][0], bounds[1][1]};
                    for (const auto& spot : die.at("spots").array_range()) {
                        const auto r = spot.at("rect_um").as<std::vector<double>>();
                        for (int j : {0, 2})
                            xs.push_back(std::clamp(r[j] / 1e6, bounds[0][0], bounds[0][1]));
                        for (int j : {1, 3})
                            ys.push_back(std::clamp(r[j] / 1e6, bounds[1][0], bounds[1][1]));
                    }
                    std::sort(xs.begin(), xs.end());
                    xs.erase(std::unique(xs.begin(), xs.end()), xs.end());
                    std::sort(ys.begin(), ys.end());
                    ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
                    for (std::size_t x = 1; x < xs.size(); ++x)
                        for (std::size_t y = 1; y < ys.size(); ++y) {
                            const double px = (xs[x - 1] + xs[x]) / 2, py = (ys[y - 1] + ys[y]) / 2;
                            bool covered = false;
                            for (const auto& spot : die.at("spots").array_range()) {
                                const auto r = spot.at("rect_um").as<std::vector<double>>();
                                covered |= px >= r[0] / 1e6 && px < r[2] / 1e6 &&
                                           py >= r[1] / 1e6 && py < r[3] / 1e6;
                            }
                            if (!covered) {
                                outside_volumes.push_back((xs[x] - xs[x - 1]) *
                                                          (ys[y] - ys[y - 1]) *
                                                          (bounds[2][1] - bounds[2][0]));
                                auto p = point(cell);
                                p["xyz_um"] = Json(
                                    jsoncons::json_array_arg,
                                    {px * 1e6, py * 1e6, (bounds[2][0] + bounds[2][1]) * 0.5e6});
                                if (outside_peak.is_null() || before(p, outside_peak))
                                    outside_peak = std::move(p);
                            }
                        }
                }
            }
        const double outside = sum(outside_volumes), mean = sum(weighted) / sum(volumes) - 273.15;
        dies.push_back(
            Json{jsoncons::json_object_arg,
                 {{"die_id", die.at("die_id")},
                  {"candidates", candidates},
                  {"mean_C", mean},
                  {"outside_spot",
                   Json{jsoncons::json_object_arg,
                        {{"volume_m3", outside},
                         {"peak", outside_peak},
                         {"reason", outside > 0 ? Json(nullptr) : Json("spots cover die")}}}}}});
    }
    std::sort(dies.array_range().begin(),
              dies.array_range().end(),
              [](const auto& a, const auto& b) { return a.at("die_id") < b.at("die_id"); });
    return Json{jsoncons::json_object_arg, {{"dies", dies}}};
}
Json merge_probes(const Json& probes, const Json& cells) {
    std::map<std::string, Json> merged;
    for (const auto& probe : probes.array_range()) {
        keys(probe, {"key", "origins"});
        auto& key = probe.at("key");
        keys(key,
             {"source_result_id", "die_id", "frame", "xyz_um", "material_side", "read_method"});
        for (auto name : {"source_result_id", "die_id", "material_side", "read_method"})
            require(key.at(name).is_string() && !key.at(name).as_string_view().empty(),
                    "empty probe identity");
        require(key.at("frame") == "design" || key.at("frame") == "material", "probe frame");
        require(key.at("xyz_um").is_array() && key.at("xyz_um").size() == 3, "probe coordinates");
        for (auto& x : key.at("xyz_um").array_range())
            require(x.is_number() && std::isfinite(x.as<double>()), "probe coordinate type");
        require(probe.at("origins").is_array() && !probe.at("origins").empty(), "probe provenance");
        auto& item = merged[canonical(key)];
        if (item.empty())
            item = Json{jsoncons::json_object_arg,
                        {{"key", probe.at("key")}, {"origins", Json(jsoncons::json_array_arg)}}};
        for (const auto& origin : probe.at("origins").array_range()) {
            require(origin.is_string() && !origin.as_string_view().empty(), "empty probe origin");
            item["origins"].push_back(origin);
        }
    }
    Json out = Json(jsoncons::json_array_arg);
    for (auto& [key, item] : merged) {
        (void)key;
        auto& origins = item["origins"];
        std::sort(origins.array_range().begin(), origins.array_range().end());
        origins.erase(std::unique(origins.array_range().begin(), origins.array_range().end()),
                      origins.array_range().end());
        item["point"] = nullptr;
        item["missing"] = Json(jsoncons::json_array_arg);
        auto& requested = item.at("key");
        auto xyz = requested.at("xyz_um").as<std::array<double, 3>>();
        std::map<std::size_t, const Json*> hits;
        for (const auto& c : cells.array_range()) {
            if (c.at("die_id") != requested.at("die_id") ||
                c.get_value_or<Json>("material_side", c.at("die_id")) !=
                    requested.at("material_side") ||
                requested.at("read_method") != "cv-cell/1")
                continue;
            auto boxes =
                c.get_value_or<Json>("boxes", Json(jsoncons::json_array_arg, {c.at("bounds_m")}));
            auto parts =
                c.get_value_or<Json>("parts", Json(jsoncons::json_array_arg, {c.at("cv_id")}));
            for (std::size_t p = 0; p < boxes.size(); ++p) {
                auto bounds = boxes.at(p).as<std::array<std::array<double, 2>, 3>>();
                bool inside = true;
                for (int d = 0; d < 3; ++d)
                    inside = inside && bounds[d][0] <= xyz[d] / 1e6 && xyz[d] / 1e6 <= bounds[d][1];
                if (inside)
                    hits.emplace(parts.at(p).as<std::size_t>(), &c);
            }
        }
        if (!hits.empty()) {
            auto value = point(*hits.begin()->second);
            value["xyz_um"] = xyz;
            value["parts"] = Json(jsoncons::json_array_arg);
            for (auto& hit : hits)
                value["parts"].push_back(hit.first);
            item["point"] = std::move(value);
        }
        if (item["point"].is_null())
            item["missing"].push_back(
                Json{jsoncons::json_object_arg,
                     {{"field", "point"},
                      {"code", "POINT_MISSING"},
                      {"reason", "no same-side support at requested point"}}});
        out.push_back(item);
    }
    std::sort(out.array_range().begin(), out.array_range().end(), [](const Json& a, const Json& b) {
        for (auto k :
             {"source_result_id", "die_id", "frame", "xyz_um", "material_side", "read_method"}) {
            auto& l = a.at("key").at(k);
            auto& r = b.at("key").at(k);
            if (l != r)
                return l < r;
        }
        return false;
    });
    return Json{jsoncons::json_object_arg, {{"probes", out}}};
}
} // namespace chipcae::io::screen_receipt
