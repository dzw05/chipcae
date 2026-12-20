#include <algorithm>
#include <chipcae/io/screen_receipt/codec.hpp>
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
    Json xyz = Json::array();
    for (double x : c.at("xyz_m"))
        xyz.push_back(x * 1e6);
    const double t = c.at("T_cell_K").get<double>() - 273.15;
    return Json{{"die_id", c.at("die_id")},
                {"material_side", c.value("material_side", c.at("die_id"))},
                {"read_method", "cv-cell/1"},
                {"xyz_um", xyz},
                {"cv_id", c.at("cv_id")},
                {"parts", c.value("parts", Json::array({c.at("cv_id")}))},
                {"temperature_C", t},
                {"rise_ambient_K", t - c.value("ambient_C", 35.)}};
}
bool before(const Json& a, const Json& b) {
    const double ta = a.at("temperature_C"), tb = b.at("temperature_C");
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
    Json powers = Json::array();
    std::vector<double> package;
    for (const auto& die : input.at("dies")) {
        std::vector<Json> spots{nullptr};
        for (const auto& spot : die.at("spots"))
            spots.push_back(spot.at("spot_id"));
        for (const auto& spot : spots) {
            std::vector<double> terms;
            for (const auto& row : rows)
                if (row.at("die_id") == die.at("die_id") && row.at("spot_id") == spot)
                    terms.push_back(row.at("power_W"));
            double p = sum(terms);
            powers.push_back(p);
            package.push_back(p);
        }
    }
    Json geometric = Json::array(), discrete = Json::array();
    for (int d = 0; d < 3; ++d) {
        std::vector<double> g, l;
        for (const auto& row : rows) {
            g.push_back(row.at("geometry_moment_Wm").at(d));
            const auto id = row.at("cv_id").get<std::size_t>();
            l.push_back(row.at("power_W").get<double>() *
                        cells.at(id).at("xyz_m").at(d).get<double>());
        }
        geometric.push_back(sum(g));
        discrete.push_back(sum(l));
    }
    return Json{{"source_power_W", powers},
                {"geometry_moment_Wm", geometric},
                {"load_moment_Wm", discrete},
                {"package_W", sum(package)}};
}
Json search_dies(const Json& input, const Json& cells) {
    Json dies = Json::array();
    for (const auto& die : input.at("dies")) {
        Json candidates = Json::array();
        std::vector<double> weighted, volumes;
        for (const auto& c : cells)
            if (c.at("die_id") == die.at("die_id")) {
                if (c.at("volume_m3").get<double>() <= 0)
                    throw CodecError(
                        {"INTEGRITY_FAILED", die.at("die_id"), "/dies", "nonpositive volume"});
                candidates.push_back(point(c));
                double v = c.at("volume_m3");
                volumes.push_back(v);
                weighted.push_back(v * c.at("T_cell_K").get<double>());
            }
        if (candidates.empty())
            throw CodecError({"INTEGRITY_FAILED", die.at("die_id"), "/dies", "die has no support"});
        std::sort(candidates.begin(), candidates.end(), before);
        Json outside_candidates = Json::array();
        std::vector<double> outside_volumes;
        // Work within each actual support box, cutting at all spot edges. Every
        // uncovered positive-volume box contributes once, including overlap unions.
        for (const auto& cell : cells)
            if (cell.at("die_id") == die.at("die_id")) {
                for (const auto& support :
                     cell.value("boxes", Json::array({cell.at("bounds_m")}))) {
                    const auto bounds = support.get<std::vector<std::vector<double>>>();
                    if (bounds.size() != 3)
                        throw CodecError(
                            {"INPUT_INVALID", "cv", "/bounds_m", "box needs three axes"});
                    for (const auto& axis : bounds)
                        if (axis.size() != 2 || !(axis[1] > axis[0]))
                            throw CodecError(
                                {"INPUT_INVALID", "cv", "/bounds_m", "nonpositive box"});
                    std::vector<double> xs{bounds[0][0], bounds[0][1]},
                        ys{bounds[1][0], bounds[1][1]};
                    for (const auto& spot : die.at("spots")) {
                        const auto r = spot.at("rect_um").get<std::vector<double>>();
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
                            for (const auto& spot : die.at("spots")) {
                                const auto r = spot.at("rect_um").get<std::vector<double>>();
                                covered |= px >= r[0] / 1e6 && px < r[2] / 1e6 &&
                                           py >= r[1] / 1e6 && py < r[3] / 1e6;
                            }
                            if (!covered) {
                                outside_volumes.push_back((xs[x] - xs[x - 1]) *
                                                          (ys[y] - ys[y - 1]) *
                                                          (bounds[2][1] - bounds[2][0]));
                                auto p = point(cell);
                                p["xyz_um"] = Json::array(
                                    {px * 1e6, py * 1e6, (bounds[2][0] + bounds[2][1]) * 0.5e6});
                                outside_candidates.push_back(std::move(p));
                            }
                        }
                }
            }
        std::sort(outside_candidates.begin(), outside_candidates.end(), before);
        const double outside = sum(outside_volumes), mean = sum(weighted) / sum(volumes) - 273.15;
        dies.push_back(Json{{"die_id", die.at("die_id")},
                            {"candidates", candidates},
                            {"mean_C", mean},
                            {"outside_spot",
                             {{"volume_m3", outside},
                              {"peak", outside > 0 ? outside_candidates.front() : Json(nullptr)},
                              {"reason", outside > 0 ? Json(nullptr) : Json("spots cover die")}}}});
    }
    std::sort(dies.begin(), dies.end(), [](const auto& a, const auto& b) {
        return a.at("die_id") < b.at("die_id");
    });
    return Json{{"dies", dies}};
}
Json merge_probes(const Json& probes, const Json& cells) {
    std::map<std::string, Json> merged;
    for (const auto& probe : probes) {
        auto& item = merged[canonical(probe.at("key"))];
        if (item.is_null())
            item = Json{{"key", probe.at("key")}, {"origins", Json::array()}};
        for (const auto& origin : probe.at("origins"))
            item["origins"].push_back(origin);
    }
    Json out = Json::array();
    for (auto& [key, item] : merged) {
        (void)key;
        auto& origins = item["origins"];
        std::sort(origins.begin(), origins.end());
        origins.erase(std::unique(origins.begin(), origins.end()), origins.end());
        item["point"] = nullptr;
        item["missing"] = Json::array();
        auto& requested = item.at("key");
        auto xyz = requested.at("xyz_um").get<std::array<double, 3>>();
        std::map<std::size_t, const Json*> hits;
        for (const auto& c : cells) {
            if (c.at("die_id") != requested.at("die_id") ||
                c.value("material_side", c.at("die_id")) != requested.at("material_side") ||
                requested.at("read_method") != "cv-cell/1")
                continue;
            auto boxes = c.value("boxes", Json::array({c.at("bounds_m")}));
            auto parts = c.value("parts", Json::array({c.at("cv_id")}));
            for (std::size_t p = 0; p < boxes.size(); ++p) {
                auto bounds = boxes.at(p).get<std::array<std::array<double, 2>, 3>>();
                bool inside = true;
                for (int d = 0; d < 3; ++d)
                    inside = inside && bounds[d][0] <= xyz[d] / 1e6 && xyz[d] / 1e6 <= bounds[d][1];
                if (inside)
                    hits.emplace(parts.at(p).get<std::size_t>(), &c);
            }
        }
        if (!hits.empty()) {
            auto value = point(*hits.begin()->second);
            value["xyz_um"] = xyz;
            value["parts"] = Json::array();
            for (auto& hit : hits)
                value["parts"].push_back(hit.first);
            item["point"] = std::move(value);
        }
        if (item["point"].is_null())
            item["missing"].push_back(Json{{"field", "point"},
                                           {"code", "POINT_MISSING"},
                                           {"reason", "no same-side support at requested point"}});
        out.push_back(item);
    }
    std::sort(out.begin(), out.end(), [](const Json& a, const Json& b) {
        for (auto k :
             {"source_result_id", "die_id", "frame", "xyz_um", "material_side", "read_method"}) {
            auto& l = a.at("key").at(k);
            auto& r = b.at("key").at(k);
            if (l != r)
                return l < r;
        }
        return false;
    });
    return Json{{"probes", out}};
}
} // namespace chipcae::io::screen_receipt
