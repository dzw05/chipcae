#include "check.hpp"
namespace chipcae::mesh::screen_patch_check::v1 {
double field(const InputV1& v, const Vec& p) {
    double t = v.a;
    for (int d = 0; d < 3; ++d)
        t = finite(t + v.b[d] * p[d]);
    return t;
}
void temperatures(const InputV1& v, Check& linear, ReportV1& result, bool exact) {
    const auto& ref = v.document.at("reference");
    for (const auto& c : v.cells) {
        auto p = center(v, c);
        double t = field(v, p);
        auto expected = number(ref.contains("temperatures")
                                   ? ref.at("temperatures").at(static_cast<std::size_t>(c.id))
                                   : ref.at("center_temperature"));
        std::string id = std::to_string(c.id);
        linear.numeric("center/" + id, expected, t, "K", array(p), exact);
        linear.numeric("temperature/" + id, t, c.temperature, "K", array(p), exact);
    }
    int col = 4;
    for (auto baseline : {"full_domain", "whole_layer"}) {
        Json pair;
        pair["baseline_id"] = baseline;
        pair["candidate_id"] = "local_candidate";
        pair["temperature_source"] = "analytic";
        pair["real_temperature"] = nullptr;
        pair["probes"] = Json::array();
        pair["max_abs_K"] = nullptr;
        if (ref.contains("probes")) {
            const auto& probes = ref.at("probes");
            require(probes.is_array() && probes.size() == v.cells.size(), "invalid probe count");
            double maximum = 0;
            for (std::size_t i = 0; i < v.cells.size(); ++i) {
                const auto& probe = probes.at(i);
                require(probe.is_array() && probe.size() == 6, "invalid probe");
                auto p = center(v, v.cells[i]);
                for (int d = 0; d < 3; ++d)
                    require(bits(p[d], number(probe[d])), "different probe coordinates");
                double local = number(probe[3]), base = number(probe[col]),
                       delta = finite(local - base);
                maximum = std::max(maximum, std::abs(delta));
                auto id = std::string(baseline) + "/" + std::to_string(i);
                linear.numeric(id + "/local", field(v, p), local, "K", array(p), exact);
                linear.numeric(id, base, local, "K", array(p), exact);
                pair.at("probes").push_back(Json::array(
                    {array(p),
                     base,
                     local,
                     delta,
                     std::abs(delta),
                     std::abs(base) > 0 ? Json(finite(std::abs(delta / base))) : Json(nullptr)}));
            }
            pair["max_abs_K"] = maximum;
        }
        ++col;
        result.comparisons.push_back(std::move(pair));
    }
}
} // namespace chipcae::mesh::screen_patch_check::v1
