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
                {"material_side", c.at("die_id")},
                {"read_method", "cv-cell/1"},
                {"xyz_um", xyz},
                {"cv_id", c.at("cv_id")},
                {"parts", Json::array({c.at("cv_id")})},
                {"temperature_C", t},
                {"rise_ambient_K", t - 35.}};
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
        // Split the die rectangle at every spot boundary; union membership is tested per box.
        const auto rect = die.at("rect_um").get<std::vector<double>>();
        std::vector<double> xs{rect[0], rect[2]}, ys{rect[1], rect[3]};
        for (const auto& s : die.at("spots")) {
            auto r = s.at("rect_um").get<std::vector<double>>();
            xs.push_back(std::clamp(r[0], rect[0], rect[2]));
            xs.push_back(std::clamp(r[2], rect[0], rect[2]));
            ys.push_back(std::clamp(r[1], rect[1], rect[3]));
            ys.push_back(std::clamp(r[3], rect[1], rect[3]));
        }
        std::sort(xs.begin(), xs.end());
        std::sort(ys.begin(), ys.end());
        double outside = 0;
        for (std::size_t x = 1; x < xs.size(); ++x)
            for (std::size_t y = 1; y < ys.size(); ++y) {
                const double px = (xs[x - 1] + xs[x]) / 2, py = (ys[y - 1] + ys[y]) / 2;
                bool covered = false;
                for (const auto& s : die.at("spots")) {
                    const auto& r = s.at("rect_um");
                    covered |= px >= r[0].get<double>() && px < r[2].get<double>() &&
                               py >= r[1].get<double>() && py < r[3].get<double>();
                }
                if (!covered)
                    outside += (xs[x] - xs[x - 1]) * (ys[y] - ys[y - 1]);
            }
        const double volume = sum(volumes), mean = sum(weighted) / volume - 273.15;
        dies.push_back(
            Json{{"die_id", die.at("die_id")},
                 {"candidates", candidates},
                 {"mean_C", mean},
                 {"outside_spot",
                  {{"volume_m3", volume * outside / ((rect[2] - rect[0]) * (rect[3] - rect[1]))},
                   {"peak", outside > 0 ? candidates.front() : Json(nullptr)},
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
        for (const auto& c : cells)
            if (!c.at("die_id").is_null() && c.at("die_id") == item["key"].at("material_side") &&
                c.at("die_id") == item["key"].at("die_id")) {
                auto p = point(c);
                if (p["xyz_um"] == item["key"].at("xyz_um")) {
                    item["point"] = p;
                    break;
                }
            }
        if (item["point"].is_null())
            item["missing"].push_back(Json{{"field", "point"},
                                           {"code", "POINT_MISSING"},
                                           {"reason", "no same-side support at requested point"}});
        out.push_back(item);
    }
    return Json{{"probes", out}};
}
} // namespace chipcae::io::screen_receipt
