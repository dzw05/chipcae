#include "../internal/result_source.hpp"

#include <map>
#include <set>
namespace chipcae::screen_compare::internal {
namespace {
Json sorted_refs(Json a) {
    if (!a.is_array())
        fail("INPUT_INVALID", "", "reference array required");
    std::set<std::string> s;
    for (auto& x : a) {
        text(x, "/references");
        s.insert(x.get<std::string>());
    }
    return Json(s);
}
void absent(Json& a, std::string field, std::string why, std::string code = "POINT_MISSING") {
    a.push_back(
        {{"field", std::move(field)}, {"code", std::move(code)}, {"reason", std::move(why)}});
}
Json difference(const Json& a, const Json& b) {
    if (a.is_null() || b.is_null())
        return nullptr;
    auto v = b.get<double>() - a.get<double>();
    number(Json(v), "/difference");
    return v;
}
std::map<std::string, Json> probes(const Json& result) {
    std::map<std::string, Json> out;
    for (auto p : result["probes"]) {
        keys(p, {"key", "temperature_C", "origins", "valid"}, "/probes");
        keys(p["key"],
             {"source_result_id", "die_id", "frame", "xyz_um", "material_side", "read_method"},
             "/probes/key");
        number(p["temperature_C"], "/probes/temperature_C");
        if (!p["valid"].is_boolean())
            fail("INPUT_INVALID", "/probes/valid", "boolean required");
        p["origins"] = sorted_refs(p["origins"]);
        auto k = canonical_bytes(p["key"]);
        if (out.contains(k)) {
            auto& prior = out[k];
            if (prior["temperature_C"] != p["temperature_C"] || prior["valid"] != p["valid"])
                fail("INTEGRITY_FAILED", "/probes", "conflicting identical probe key");
            for (auto& x : p["origins"])
                prior["origins"].push_back(x);
            prior["origins"] = sorted_refs(prior["origins"]);
        } else
            out[k] = p;
    }
    return out;
}
} // namespace
Json compare(const Json& req, const ResultSource& source) {
    keys(req,
         {"op",
          "project_id",
          "comparison_id",
          "left",
          "right",
          "purpose",
          "rule_ref",
          "validation_refs",
          "cost_refs",
          "source",
          "spots",
          "requested_points",
          "workspace",
          "output_dir"},
         "",
         false);
    for (auto k : {"project_id", "comparison_id", "left", "right", "purpose", "rule_ref"}) {
        if (!req.contains(k))
            fail("INPUT_INVALID", "/" + std::string(k), "required request field absent");
        text(req[k], "/" + std::string(k));
    }
    for (auto k : {"spots", "requested_points"})
        if (req.contains(k) && !req[k].is_array())
            fail("INPUT_INVALID", "/" + std::string(k), "array required");
    const auto& s = source.snapshot();
    keys(s, {"project_id", "results", "relations", "rules", "validation", "costs", "reuse"});
    if (req.at("project_id") != s.at("project_id"))
        fail("INTEGRITY_FAILED", "/project_id", "project scope mismatch");
    auto left = source.resolve(req.at("left").get<std::string>(), "left");
    auto right = source.resolve(req.at("right").get<std::string>(), "right");
    auto lp = probes(left), rp = probes(right);
    bool compatible =
        left["method"] == right["method"] && left["read_method"] == right["read_method"];
    const auto rule_ref = req.at("rule_ref").get<std::string>();
    if (!s.at("rules").contains(rule_ref))
        fail("REFERENCE_MISSING", "/rule_ref", "rule unavailable");
    const auto& rule = s["rules"][rule_ref];
    Json limit = rule.value("limit_C", Json(nullptr));
    if (!limit.is_null())
        number(limit, "/rule/limit_C");
    auto binding = [&](std::string_view side) {
        const auto& obj = s["results"][req.at(std::string(side)).get<std::string>()];
        Json b = obj["binding"];
        b["result_hash"] = obj["result_hash"];
        return b;
    };
    Json c = {{"schema", "comparison/1"},
              {"comparison_id", req.at("comparison_id")},
              {"left", binding("left")},
              {"right", binding("right")},
              {"relations",
               {{"design_parent_id", s["relations"]["design_parent_id"]},
                {"comparison_baseline_result_id", req.at("left")},
                {"reuse_sources", sorted_refs(s["relations"]["reuse_sources"])}}},
              {"purpose", req.at("purpose")},
              {"comparability",
               {{"status", compatible ? "unverified" : "incomparable"},
                {"reasons",
                 Json::array({compatible ? "synthetic unsigned evidence"
                                         : "incompatible method meanings"})},
                {"method_effect", nullptr}}},
              {"dies", Json::array()},
              {"evidence",
               {{"rule_version", rule.at("version")},
                {"validation_refs", sorted_refs(req.at("validation_refs"))},
                {"tolerance_lock_sha256", nullptr}}},
              {"cost_refs", sorted_refs(req.at("cost_refs"))},
              {"additional_heat_solves", 0},
              {"eligible", false}};
    for (const auto& ref : c["cost_refs"])
        if (!s.at("costs").contains(ref.get<std::string>()))
            fail("REFERENCE_MISSING", "/cost_refs", "cost reference unresolved");
    for (const auto& ref : c["relations"]["reuse_sources"])
        if (!s.at("reuse").contains(ref.get<std::string>()))
            fail("REFERENCE_MISSING", "/relations/reuse_sources", "reuse reference unresolved");
    Json ev = {{"probes", Json::array()},
               {"peaks", Json::object()},
               {"capability",
                {{"status", "UNVERIFIED"},
                 {"reason", "synthetic source lacks externally countersigned capability"}}},
               {"rules", s["rules"]},
               {"validation", s["validation"]},
               {"costs", s["costs"]},
               {"reuse", s["reuse"]}};
    for (auto& [k, p] : rp) {
        (void)k;
        ev["probes"].push_back(p);
    }
    std::map<std::string, Json> l, r;
    for (auto& d : left["dies"])
        l[d["die_id"].get<std::string>()] = d;
    for (auto& d : right["dies"])
        r[d["die_id"].get<std::string>()] = d;
    std::set<std::string> ids;
    for (auto& [id, d] : l) {
        (void)d;
        ids.insert(id);
    }
    for (auto& [id, d] : r) {
        (void)d;
        ids.insert(id);
    }
    for (const auto& id : ids) {
        Json ld = l.contains(id) ? l[id] : Json(nullptr),
             rd = r.contains(id) ? r[id] : Json(nullptr);
        const auto& present = ld.is_null() ? rd : ld;
        Json d = {{"die_id", id},
                  {"material_side", present["material_side"]},
                  {"read_method", present["read_method"]},
                  {"missing", Json::array()},
                  {"risks", Json::array()}};
        for (auto side : {"left", "right"}) {
            auto& src = std::string_view(side) == "left" ? ld : rd;
            for (auto field : {"peak_C", "peak_xyz_um", "power_W"}) {
                auto target = std::string(side) + "_" + field;
                d[target] = src.is_null() ? Json(nullptr) : src[field];
                if (src.is_null())
                    absent(d["missing"],
                           target,
                           std::string(side) + " die absent from published result");
            }
            auto margin = std::string(side) + "_margin_K";
            d[margin] =
                src.is_null() || limit.is_null() ? Json(nullptr) : difference(src["peak_C"], limit);
            if (d[margin].is_null())
                absent(d["missing"],
                       margin,
                       src.is_null() ? "die absent" : "current rule has no temperature limit",
                       "REFERENCE_MISSING");
        }
        bool meaning = compatible && (ld.is_null() || rd.is_null() ||
                                      (ld["read_method"] == rd["read_method"] &&
                                       ld["material_side"] == rd["material_side"]));
        d["peak_delta_K"] =
            meaning ? difference(d["left_peak_C"], d["right_peak_C"]) : Json(nullptr);
        if (d["peak_delta_K"].is_null())
            absent(d["missing"], "peak_delta_K", "missing peak or incompatible meaning");
        Json old = {{"key", nullptr},
                    {"left_C", nullptr},
                    {"right_C", nullptr},
                    {"delta_K", nullptr},
                    {"missing", Json::array()}};
        if (!ld.is_null()) {
            Json key = {{"source_result_id", left["result_id"]},
                        {"die_id", id},
                        {"frame", "design"},
                        {"xyz_um", ld["peak_xyz_um"]},
                        {"material_side", ld["material_side"]},
                        {"read_method", ld["read_method"]}};
            old["key"] = key;
            auto k = canonical_bytes(key);
            if (lp.contains(k) && lp[k]["valid"] == true)
                old["left_C"] = lp[k]["temperature_C"];
            if (rp.contains(k) && rp[k]["valid"] == true)
                old["right_C"] = rp[k]["temperature_C"];
        }
        for (auto field : {"left_C", "right_C"})
            if (old[field].is_null())
                absent(
                    old["missing"], field, "complete stored probe key unavailable or invalidated");
        old["delta_K"] = meaning ? difference(old["left_C"], old["right_C"]) : Json(nullptr);
        if (old["delta_K"].is_null())
            absent(old["missing"], "delta_K", "same-point difference unavailable");
        d["old_point"] = old;
        Json candidates = rd.is_null() ? Json::array() : rd["candidates"];
        std::sort(candidates.begin(), candidates.end(), [](const Json& a, const Json& b) {
            if (a.at("temperature_C") != b.at("temperature_C"))
                return a.at("temperature_C").get<double>() > b.at("temperature_C").get<double>();
            for (std::size_t axis = 0; axis < 3; ++axis) {
                auto x = a.at("xyz_um")[axis].get<double>(), y = b.at("xyz_um")[axis].get<double>();
                if (x != y)
                    return x < y;
            }
            if (a.at("material_side") != b.at("material_side"))
                return a.at("material_side").get<std::string>() <
                       b.at("material_side").get<std::string>();
            return a.at("support_key").get<std::string>() < b.at("support_key").get<std::string>();
        });
        bool ambiguous = candidates.size() > 1 &&
                         candidates[0]["temperature_C"] == candidates[1]["temperature_C"];
        if (!ld.is_null()) {
            std::size_t tied = 0;
            for (const auto& candidate : ld["candidates"])
                if (candidate["temperature_C"] == ld["peak_C"])
                    ++tied;
            ambiguous = ambiguous || tied > 1;
        }
        ev["peaks"][id] = {{"ambiguous", ambiguous},
                           {"candidates", candidates},
                           {"left_candidates", ld.is_null() ? Json::array() : ld["candidates"]}};
        d["peak_shift_um"] = nullptr;
        if (!ld.is_null() && !rd.is_null() && !ambiguous && meaning) {
            d["peak_shift_um"] = Json::array();
            for (std::size_t i = 0; i < 3; ++i)
                d["peak_shift_um"].push_back(
                    difference(ld["peak_xyz_um"][i], rd["peak_xyz_um"][i]));
        } else
            absent(d["missing"],
                   "peak_shift_um",
                   ambiguous ? "tied peak candidates; unique migration ambiguous"
                             : "missing identity or incomparable meaning");
        c["dies"].push_back(d);
    }
    auto bytes = write_comparison(c);
    // Exercise the exact same validated representation as offline readers.
    c = read_comparison(bytes);
    Json result_bytes = Json::object(), hashes = Json::object();
    for (auto it = s["results"].begin(); it != s["results"].end(); ++it) {
        result_bytes[it.key()] = it.value()["raw"];
        hashes[it.key()] = it.value()["result_hash"];
    }
    return {{"comparison", c},
            {"evidence", ev},
            {"assessment_bytes", bytes},
            {"assessment_hash", c["assessment_hash"]},
            {"result_bytes", result_bytes},
            {"result_hashes", hashes}};
}
} // namespace chipcae::screen_compare::internal
