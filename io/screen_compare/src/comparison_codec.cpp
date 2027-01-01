#include "../internal/types.hpp"

#include <cmath>
#include <set>
namespace chipcae::screen_compare::internal {
namespace {
void refs(const Value& a, const std::string& p) {
    if (!a.is_array())
        fail("INPUT_INVALID", p, "reference array required");
    std::string previous;
    bool first = true;
    for (const auto& x : a.array_range()) {
        text(x, p);
        auto v = x.as<std::string>();
        if (!first && previous >= v)
            fail("INPUT_INVALID", p, "references must be unique and UTF-8 sorted");
        previous = v;
        first = false;
    }
}
void xyz(const Value& a, const std::string& p) {
    if (a.is_null())
        return;
    if (!a.is_array() || a.size() != 3)
        fail("INPUT_INVALID", p, "three coordinates required");
    for (const auto& x : a.array_range())
        number(x, p);
}
} // namespace
void probe_key(const Value& a, const std::string& p) {
    if (a.is_null())
        return;
    keys(a, {"source_result_id", "die_id", "frame", "xyz_um", "material_side", "read_method"}, p);
    for (auto k : {"source_result_id", "die_id", "frame", "material_side", "read_method"})
        text(a[k], p + "/" + k);
    if (a["frame"] != "design" && a["frame"] != "material")
        fail("INPUT_INVALID", p + "/frame", "unknown probe frame");
    if (a["xyz_um"].is_null())
        fail("INPUT_INVALID", p + "/xyz_um", "probe coordinates required");
    xyz(a["xyz_um"], p + "/xyz_um");
}
namespace {
void missing(const Value& a, const std::string& p) {
    if (!a.is_array())
        fail("INPUT_INVALID", p, "missing array required");
    const std::set<std::string> codes = {
        "POINT_MISSING", "REFERENCE_MISSING", "IDENTITY_AMBIGUOUS"};
    for (std::size_t i = 0; i < a.size(); ++i) {
        auto q = p + "/" + std::to_string(i);
        keys(a[i], {"field", "code", "reason"}, q);
        for (auto k : {"field", "code", "reason"})
            text(a[i][k], q + "/" + k);
        if (!codes.contains(a[i]["code"].as<std::string>()))
            fail("INPUT_INVALID", q + "/code", "unknown missing code");
    }
}
} // namespace
std::string write_comparison(Value& v) {
    v.erase("assessment_hash");
    auto raw = canonical_bytes(v);
    v["assessment_hash"] = digest(raw);
    return canonical_bytes(v);
}
Value read_comparison(std::string_view raw) {
    auto v = parse(raw);
    if (!v.is_object())
        fail("INPUT_INVALID", "", "comparison object required");
    if (v.contains("schema") && v["schema"] != "comparison/1")
        fail("UNSUPPORTED", "/schema", "unknown comparison schema");
    keys(v,
         {"schema",
          "comparison_id",
          "left",
          "right",
          "relations",
          "purpose",
          "comparability",
          "dies",
          "evidence",
          "cost_refs",
          "additional_heat_solves",
          "eligible",
          "assessment_hash"});
    for (auto k : {"comparison_id", "assessment_hash"})
        text(v[k], "/" + std::string(k));
    for (auto side : {"left", "right"}) {
        auto p = "/" + std::string(side);
        const auto& b = v[side];
        keys(b,
             {"result_id", "result_hash", "design_id", "method", "native_mesh_sig", "read_method"},
             p);
        for (auto it = b.object_range().begin(); it != b.object_range().end(); ++it)
            text(it->value(), p + "/" + it->key());
        method(b["method"], p + "/method");
        read_method(b["read_method"], p + "/read_method");
        for (auto name : {"result_hash", "native_mesh_sig"})
            hash_text(b[name], p + "/" + name);
    }
    if (!v["eligible"].is_bool() || v["eligible"] != false)
        fail("INPUT_INVALID", "/eligible", "eligible must be false");
    if (!v["additional_heat_solves"].is_int64() || v["additional_heat_solves"] != 0)
        fail("INPUT_INVALID", "/additional_heat_solves", "zero solves required");
    if (v["purpose"] != "hypothesis" && v["purpose"] != "required_load" &&
        v["purpose"] != "alternative")
        fail("INPUT_INVALID", "/purpose", "unknown purpose");
    keys(v["relations"],
         {"design_parent_id", "comparison_baseline_result_id", "reuse_sources"},
         "/relations");
    if (v["relations"]["comparison_baseline_result_id"] != v["left"]["result_id"])
        fail("INTEGRITY_FAILED", "/relations/comparison_baseline_result_id", "baseline mismatch");
    keys(v["comparability"], {"status", "reasons", "method_effect"}, "/comparability");
    auto status = v["comparability"]["status"];
    if (status != "comparable" && status != "incomparable" && status != "unverified")
        fail("INPUT_INVALID", "/comparability/status", "unknown status");
    keys(v["evidence"], {"rule_version", "validation_refs", "tolerance_lock_sha256"}, "/evidence");
    const auto& lock = v["evidence"]["tolerance_lock_sha256"];
    if (!lock.is_null())
        hash_text(lock, "/evidence/tolerance_lock_sha256");
    if (status == "comparable" && (lock.is_null() || v["evidence"]["validation_refs"].empty()))
        fail("UNSUPPORTED", "/comparability/status", "comparison lacks locked evidence");
    const bool incompatible = v["left"]["method"] != v["right"]["method"] ||
                              v["left"]["read_method"] != v["right"]["read_method"];
    if (incompatible && status != "incomparable")
        fail("INPUT_INVALID", "/comparability/status", "incompatible methods");
    refs(v["relations"]["reuse_sources"], "/relations/reuse_sources");
    refs(v["evidence"]["validation_refs"], "/evidence/validation_refs");
    refs(v["cost_refs"], "/cost_refs");
    text(v["evidence"]["rule_version"], "/evidence/rule_version");
    if (!v["relations"]["design_parent_id"].is_null())
        text(v["relations"]["design_parent_id"], "/relations/design_parent_id");
    if (!v["comparability"]["reasons"].is_array())
        fail("INPUT_INVALID", "/comparability/reasons", "reason array required");
    for (auto& reason : v["comparability"]["reasons"].array_range())
        text(reason, "/comparability/reasons");
    auto& effect = v["comparability"]["method_effect"];
    if (!effect.is_null()) {
        keys(effect, {"reference_result_ids", "description"}, "/comparability/method_effect");
        refs(effect["reference_result_ids"], "/comparability/method_effect/reference_result_ids");
        text(effect["description"], "/comparability/method_effect/description");
    }
    unique(v["dies"], "die_id", "/dies");
    if (v["dies"].empty())
        fail("INPUT_INVALID", "/dies", "empty die union");
    for (std::size_t i = 0; i < v["dies"].size(); ++i) {
        auto p = "/dies/" + std::to_string(i);
        auto& d = v["dies"][i];
        keys(d,
             {"die_id",
              "material_side",
              "read_method",
              "left_peak_C",
              "right_peak_C",
              "peak_delta_K",
              "left_peak_xyz_um",
              "right_peak_xyz_um",
              "old_point",
              "peak_shift_um",
              "left_power_W",
              "right_power_W",
              "left_margin_K",
              "right_margin_K",
              "risks",
              "missing"},
             p);
        missing(d["missing"], p + "/missing");
        read_method(d["read_method"], p + "/read_method");
        for (auto k : {"material_side", "read_method"})
            text(d[k], p + "/" + k);
        for (auto k : {"left_peak_xyz_um", "right_peak_xyz_um", "peak_shift_um"})
            xyz(d[k], p + "/" + k);
        if (!d["risks"].is_array())
            fail("INPUT_INVALID", p + "/risks", "risk array required");
        for (auto& risk : d["risks"].array_range())
            text(risk, p + "/risks");
        if (i > 0 && v["dies"][i - 1]["die_id"].as<std::string>() >= d["die_id"].as<std::string>())
            fail("INPUT_INVALID", p + "/die_id", "die union must be UTF-8 sorted");
        for (auto k : {"left_peak_C",
                       "right_peak_C",
                       "peak_delta_K",
                       "left_power_W",
                       "right_power_W",
                       "left_margin_K",
                       "right_margin_K"})
            if (!d[k].is_null())
                number(d[k], p + "/" + k);
        keys(d["old_point"], {"key", "left_C", "right_C", "delta_K", "missing"}, p + "/old_point");
        missing(d["old_point"]["missing"], p + "/old_point/missing");
        probe_key(d["old_point"]["key"], p + "/old_point/key");
        for (auto k : {"left_C", "right_C", "delta_K"})
            if (!d["old_point"][k].is_null())
                number(d["old_point"][k], p + "/old_point/" + k);
        const auto& old = d["old_point"];
        const auto& key = old["key"];
        if (!key.is_null() &&
            (key["die_id"] != d["die_id"] || key["source_result_id"] != v["left"]["result_id"] ||
             key["material_side"] != d["material_side"] || key["read_method"] != d["read_method"]))
            fail("INTEGRITY_FAILED", p + "/old_point/key", "probe identity mismatch");
        if (key.is_null() && (!old["left_C"].is_null() || !old["right_C"].is_null()))
            fail("INPUT_INVALID", p + "/old_point/key", "probe readings require an identity");
        auto check_delta =
            [&](const Value& a, const Value& b, const Value& delta, const std::string& path) {
                if (delta.is_null())
                    return;
                if (incompatible || a.is_null() || b.is_null() ||
                    delta.as<double>() != b.as<double>() - a.as<double>())
                    fail("INTEGRITY_FAILED", path, "difference inconsistent with original values");
            };
        check_delta(d["left_peak_C"], d["right_peak_C"], d["peak_delta_K"], p + "/peak_delta_K");
        check_delta(old["left_C"], old["right_C"], old["delta_K"], p + "/old_point/delta_K");
        if (!d["peak_shift_um"].is_null()) {
            if (d["left_peak_xyz_um"].is_null() || d["right_peak_xyz_um"].is_null())
                fail("INPUT_INVALID", p + "/peak_shift_um", "migration requires both coordinates");
            for (std::size_t axis = 0; axis < 3; ++axis)
                check_delta(d["left_peak_xyz_um"][axis],
                            d["right_peak_xyz_um"][axis],
                            d["peak_shift_um"][axis],
                            p + "/peak_shift_um");
        }
        for (auto it = d.object_range().begin(); it != d.object_range().end(); ++it)
            if (it->value().is_null()) {
                bool found = false;
                for (auto& m : d["missing"].array_range())
                    if (m["field"] == it->key())
                        found = true;
                if (!found)
                    fail("INPUT_INVALID",
                         p + "/" + it->key(),
                         "null requires attributed missing value");
            }
        for (auto k : {"left_C", "right_C", "delta_K"})
            if (d["old_point"][k].is_null()) {
                bool found = false;
                for (auto& m : d["old_point"]["missing"].array_range())
                    if (m["field"] == k)
                        found = true;
                if (!found)
                    fail("INPUT_INVALID",
                         p + "/old_point/" + k,
                         "null requires attributed missing value");
            }
    }
    auto claimed = v["assessment_hash"];
    v.erase("assessment_hash");
    if (digest(canonical_bytes(v)) != claimed.as<std::string>())
        fail("INTEGRITY_FAILED", "/assessment_hash", "comparison preimage digest mismatch");
    v["assessment_hash"] = std::move(claimed);
    return v;
}
} // namespace chipcae::screen_compare::internal
