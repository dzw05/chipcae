#include "../internal/result_source.hpp"

#include <map>
#include <set>
namespace chipcae::screen_compare::internal {
namespace {
Value sorted_refs(const Value& a) {
    if (!a.is_array())
        fail("INPUT_INVALID", "", "reference array required");
    std::set<std::string> s;
    for (auto& x : a.array_range()) {
        text(x, "/references");
        s.insert(x.as<std::string>());
    }
    return Value(s);
}
void absent(Value& a, std::string field, std::string why, std::string code = "POINT_MISSING") {
    a.push_back(object(
        {{"field", std::move(field)}, {"code", std::move(code)}, {"reason", std::move(why)}}));
}
Value difference(const Value& a, const Value& b) {
    if (a.is_null() || b.is_null())
        return null_type{};
    auto v = b.as<double>() - a.as<double>();
    number(Value(v), "/difference");
    return v;
}
std::map<std::string, Value> probes(const Value& result) {
    std::map<std::string, Value> out;
    for (auto p : result["probes"].array_range()) {
        keys(p, {"key", "temperature_C", "origins", "valid"}, "/probes");
        if (p["key"].is_null())
            fail("INPUT_INVALID", "/probes/key", "stored probe requires an identity");
        probe_key(p["key"], "/probes/key");
        number(p["temperature_C"], "/probes/temperature_C");
        if (!p["valid"].is_bool())
            fail("INPUT_INVALID", "/probes/valid", "boolean required");
        p["origins"] = sorted_refs(p["origins"]);
        auto k = canonical_bytes(p["key"]);
        if (out.contains(k)) {
            auto& prior = out[k];
            if (prior["temperature_C"] != p["temperature_C"] || prior["valid"] != p["valid"])
                fail("INTEGRITY_FAILED", "/probes", "conflicting identical probe key");
            for (auto& x : p["origins"].array_range())
                prior["origins"].push_back(x);
            prior["origins"] = sorted_refs(prior["origins"]);
        } else
            out[k] = p;
    }
    return out;
}
} // namespace
Json compare(const Json& request, const ResultSource& source) {
    const auto& req = request.value;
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
    const auto& s = source.snapshot().value;
    keys(s, {"project_id", "results", "relations", "rules", "validation", "costs", "reuse"});
    keys(s["relations"], {"design_parent_id", "reuse_sources"}, "/relations");
    for (auto name : {"rules", "results", "validation", "costs", "reuse"})
        if (!s.at(name).is_object())
            fail("INPUT_INVALID", "/" + std::string(name), "reference index required");
    if (req.at("project_id") != s.at("project_id"))
        fail("INTEGRITY_FAILED", "/project_id", "project scope mismatch");
    auto left = source.resolve(req.at("left").as<std::string>(), "left").value;
    auto right = source.resolve(req.at("right").as<std::string>(), "right").value;
    auto lp = probes(left), rp = probes(right);
    bool compatible =
        left["method"] == right["method"] && left["read_method"] == right["read_method"];
    const auto rule_ref = req.at("rule_ref").as<std::string>();
    if (!s.at("rules").contains(rule_ref))
        fail("REFERENCE_MISSING", "/rule_ref", "rule unavailable");
    const auto& rule = s["rules"][rule_ref];
    keys(rule, {"version", "limit_C"}, "/rule", false);
    if (!rule.contains("version"))
        fail("INPUT_INVALID", "/rule/version", "rule version required");
    text(rule.at("version"), "/rule/version");
    Value limit = rule.get_value_or<Value>("limit_C", Value::null());
    if (!limit.is_null())
        number(limit, "/rule/limit_C");
    auto binding = [&](std::string_view side) {
        const auto& obj = s["results"][req.at(std::string(side)).as<std::string>()];
        Value b = obj["binding"];
        b["result_hash"] = obj["result_hash"];
        return b;
    };
    Value c = object({{"schema", "comparison/1"},
                      {"comparison_id", req.at("comparison_id")},
                      {"left", binding("left")},
                      {"right", binding("right")},
                      {"relations",
                       object({{"design_parent_id", s["relations"]["design_parent_id"]},
                               {"comparison_baseline_result_id", req.at("left")},
                               {"reuse_sources", sorted_refs(s["relations"]["reuse_sources"])}})},
                      {"purpose", req.at("purpose")},
                      {"comparability",
                       object({{"status", compatible ? "unverified" : "incomparable"},
                               {"reasons",
                                array({compatible ? "synthetic unsigned evidence"
                                                  : "incompatible method meanings"})},
                               {"method_effect", null_type{}}})},
                      {"dies", array()},
                      {"evidence",
                       object({{"rule_version", rule.at("version")},
                               {"validation_refs", sorted_refs(req.at("validation_refs"))},
                               {"tolerance_lock_sha256", null_type{}}})},
                      {"cost_refs", sorted_refs(req.at("cost_refs"))},
                      {"additional_heat_solves", 0},
                      {"eligible", false}});
    for (const auto& ref : c["cost_refs"].array_range())
        if (!s.at("costs").contains(ref.as<std::string>()))
            fail("REFERENCE_MISSING", "/cost_refs", "cost reference unresolved");
    for (const auto& ref : c["relations"]["reuse_sources"].array_range())
        if (!s.at("reuse").contains(ref.as<std::string>()))
            fail("REFERENCE_MISSING", "/relations/reuse_sources", "reuse reference unresolved");
    Value ev = object(
        {{"probes", array()},
         {"peaks", Value{}},
         {"capability",
          object({{"status", "UNVERIFIED"},
                  {"reason", "synthetic source lacks externally countersigned capability"}})},
         {"rules", s["rules"]},
         {"validation", s["validation"]},
         {"costs", s["costs"]},
         {"reuse", s["reuse"]}});
    for (auto& [k, p] : rp) {
        (void)k;
        ev["probes"].push_back(p);
    }
    // Use stable references to the two immutable views instead of duplicating all dies.
    struct Pair {
        const Value* left = nullptr;
        const Value* right = nullptr;
    };
    std::map<std::string, Pair> dies;
    for (const auto& die : left["dies"].array_range())
        dies[die.at("die_id").as<std::string>()].left = &die;
    for (const auto& die : right["dies"].array_range())
        dies[die.at("die_id").as<std::string>()].right = &die;
    for (const auto& [id, pair] : dies) {
        const Value& ld = pair.left ? *pair.left : Value::null();
        const Value& rd = pair.right ? *pair.right : Value::null();
        const auto& present = ld.is_null() ? rd : ld;
        Value d = object({{"die_id", id},
                          {"material_side", present["material_side"]},
                          {"read_method", present["read_method"]},
                          {"missing", array()},
                          {"risks", array()}});
        for (auto side : {"left", "right"}) {
            auto& src = std::string_view(side) == "left" ? ld : rd;
            for (auto field : {"peak_C", "peak_xyz_um", "power_W"}) {
                auto target = std::string(side) + "_" + field;
                d[target] = src.is_null() ? Value::null() : src[field];
                if (src.is_null())
                    absent(d["missing"],
                           target,
                           std::string(side) + " die absent from published result");
            }
            auto margin = std::string(side) + "_margin_K";
            d[margin] =
                src.is_null() || limit.is_null() ? Value::null() : difference(src["peak_C"], limit);
            if (d[margin].is_null())
                absent(d["missing"],
                       margin,
                       src.is_null() ? "die absent" : "current rule has no temperature limit",
                       "REFERENCE_MISSING");
        }
        bool meaning = compatible && (ld.is_null() || rd.is_null() ||
                                      (ld["read_method"] == rd["read_method"] &&
                                       ld["material_side"] == rd["material_side"]));
        if (!meaning && compatible) {
            c["comparability"]["status"] = "incomparable";
            c["comparability"]["reasons"].push_back("incompatible material side or recovery for " +
                                                    id);
        }
        d["peak_delta_K"] =
            meaning ? difference(d["left_peak_C"], d["right_peak_C"]) : Value::null();
        if (d["peak_delta_K"].is_null())
            absent(d["missing"], "peak_delta_K", "missing peak or incompatible meaning");
        Value old = object({{"key", null_type{}},
                            {"left_C", null_type{}},
                            {"right_C", null_type{}},
                            {"delta_K", null_type{}},
                            {"missing", array()}});
        if (!ld.is_null()) {
            Value key = object({{"source_result_id", left["result_id"]},
                                {"die_id", id},
                                {"frame", "design"},
                                {"xyz_um", ld["peak_xyz_um"]},
                                {"material_side", ld["material_side"]},
                                {"read_method", ld["read_method"]}});
            old["key"] = key;
            auto k = canonical_bytes(key);
            if (lp.contains(k) && lp[k]["valid"] == true)
                old["left_C"] = lp[k]["temperature_C"];
            if (!rd.is_null() && rd["material_side"] == ld["material_side"] &&
                rd["read_method"] == ld["read_method"] && rp.contains(k) && rp[k]["valid"] == true)
                old["right_C"] = rp[k]["temperature_C"];
        }
        for (auto field : {"left_C", "right_C"})
            if (old[field].is_null())
                absent(
                    old["missing"], field, "complete stored probe key unavailable or invalidated");
        old["delta_K"] = meaning ? difference(old["left_C"], old["right_C"]) : Value::null();
        if (old["delta_K"].is_null())
            absent(old["missing"], "delta_K", "same-point difference unavailable");
        d["old_point"] = old;
        auto ranked = [](const Value& die) {
            Value candidates = die.is_null() ? array() : die["candidates"];
            std::sort(candidates.array_range().begin(),
                      candidates.array_range().end(),
                      [](const Value& a, const Value& b) {
                          if (a.at("temperature_C") != b.at("temperature_C"))
                              return a.at("temperature_C").as<double>() >
                                     b.at("temperature_C").as<double>();
                          for (std::size_t axis = 0; axis < 3; ++axis) {
                              auto x = a.at("xyz_um")[axis].as<double>(),
                                   y = b.at("xyz_um")[axis].as<double>();
                              if (x != y)
                                  return x < y;
                          }
                          if (a.at("material_side") != b.at("material_side"))
                              return a.at("material_side").as<std::string>() <
                                     b.at("material_side").as<std::string>();
                          return a.at("support_key").as<std::string>() <
                                 b.at("support_key").as<std::string>();
                      });
            return candidates;
        };
        auto candidates = ranked(rd), left_candidates = ranked(ld);
        auto tied = [](const Value& sorted) {
            return sorted.size() > 1 && sorted[0]["temperature_C"] == sorted[1]["temperature_C"];
        };
        bool ambiguous = tied(candidates) || tied(left_candidates);
        ev["peaks"][id] = object({{"ambiguous", ambiguous},
                                  {"candidates", candidates},
                                  {"left_candidates", left_candidates}});
        d["peak_shift_um"] = null_type{};
        if (!ld.is_null() && !rd.is_null() && !ambiguous && meaning) {
            d["peak_shift_um"] = array();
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
    Value result_bytes = Value{}, hashes = Value{};
    for (auto it = s["results"].object_range().begin(); it != s["results"].object_range().end();
         ++it) {
        result_bytes[it->key()] = it->value()["raw"];
        hashes[it->key()] = it->value()["result_hash"];
    }
    return object({{"comparison", c},
                   {"evidence", ev},
                   {"assessment_bytes", bytes},
                   {"assessment_hash", c["assessment_hash"]},
                   {"result_bytes", result_bytes},
                   {"result_hashes", hashes}});
}
} // namespace chipcae::screen_compare::internal
