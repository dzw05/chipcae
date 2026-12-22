#include "chipcae/screen_source/case_adapter.hpp"

#include "power_rules.hpp"

#include <algorithm>
#include <cmath>
#include <jsoncons/json.hpp>
#include <map>
namespace chipcae::screen_source::v1 {
namespace {
// Escape each opaque ID as a JSON Pointer token before joining internal source paths.
std::string source_token(std::string_view id) {
    std::string token;
    for (char ch : id) {
        if (ch == '~')
            token += "~0";
        else if (ch == '/')
            token += "~1";
        else
            token += ch;
    }
    return token;
}
} // namespace

AdaptedCase adapt_case(std::string_view request) {
    using J = jsoncons::json;
    AdaptedCase result;
    auto checked = J::parse(chipcae::screen::power_rules_v1(request));
    if (!checked["ok"].as<bool>()) {
        result.error = checked["errors"].to_string();
        return result;
    }
    const auto& c = checked["case"];
    std::map<std::string, std::pair<double, double>> layers;
    double height = 0;
    result.layer_z_m.push_back(0);
    for (const auto& layer : c["layers"].array_range()) {
        double next = height + layer["thickness_um"].as<double>() * 1e-6;
        layers.emplace(layer["layer_id"].as<std::string>(), std::pair{height, next});
        height = next;
        result.layer_z_m.push_back(height);
    }
    for (const auto& row : checked["rows"].array_range()) {
        auto id = row["die_id"].as<std::string>();
        for (const auto& die : c["dies"].array_range()) {
            if (die["die_id"].as<std::string>() != id)
                continue;
            auto [lo, hi] = layers.at(die["layer_id"].as<std::string>());
            auto bounds = [&](const J& rect) {
                return std::array<double, 6>{rect[0].as<double>() * 1e-6,
                                             rect[2].as<double>() * 1e-6,
                                             rect[1].as<double>() * 1e-6,
                                             rect[3].as<double>() * 1e-6,
                                             lo,
                                             hi};
            };
            const auto prefix = source_token(id);
            result.sources.push_back(
                {prefix + "/background", bounds(die["rect_um"]), row["background_W"].as<double>()});
            double sum = 0;
            std::vector<double> xs;
            for (const auto& spot : die["spots"].array_range()) {
                xs.push_back(spot["rect_um"][0].as<double>());
                xs.push_back(spot["rect_um"][2].as<double>());
                sum += spot["power_W"].as<double>();
            }
            result.signed_background_W.push_back(die["power_W"].as<double>() - sum);
            for (const auto& sr : row["spots"].array_range())
                for (const auto& spot : die["spots"].array_range())
                    if (spot["spot_id"] == sr["spot_id"])
                        result.sources.push_back(
                            {prefix + "/spot/" + source_token(sr["spot_id"].as<std::string>()),
                             bounds(spot["rect_um"]),
                             sr["power_W"].as<double>()});
            std::sort(xs.begin(), xs.end());
            xs.erase(std::unique(xs.begin(), xs.end()), xs.end());
            double area = 0;
            for (std::size_t i = 1; i < xs.size(); ++i) {
                std::vector<std::pair<double, double>> ys;
                for (const auto& spot : die["spots"].array_range()) {
                    const auto& r = spot["rect_um"];
                    if (r[0].as<double>() < xs[i] && r[2].as<double>() > xs[i - 1])
                        ys.emplace_back(r[1].as<double>(), r[3].as<double>());
                }
                std::sort(ys.begin(), ys.end());
                double length = 0, end = 0;
                for (auto [a, b] : ys) {
                    length += std::max(0., b - std::max(a, end));
                    end = std::max(end, b);
                }
                area += (xs[i] - xs[i - 1]) * length;
            }
            const auto& r = die["rect_um"];
            double full =
                (r[2].as<double>() - r[0].as<double>()) * (r[3].as<double>() - r[1].as<double>());
            if (!std::isfinite(full) || !std::isfinite(area) || full < area) {
                J error;
                error["code"] = "INPUT_INVALID";
                error["affected_object"]["type"] = "input";
                error["affected_object"]["id"] = id;
                error["field"] = "/dies/" + prefix + "/rect_um";
                error["reason"] = "finite full and spot areas with full >= area required";
                error["next_action"] = "correct input";
                error["scope"] = "request";
                result.error = J(J::array({error})).to_string();
                return result;
            }
            result.outside_spots_m3.push_back((full - area) * 1e-12 * (hi - lo));
        }
    }
    return result;
}
} // namespace chipcae::screen_source::v1
