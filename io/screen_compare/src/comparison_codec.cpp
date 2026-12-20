#include "../internal/types.hpp"

#include <charconv>
#include <chipcae/jobmgr/local_paths.hpp>
#include <cmath>
#include <set>
namespace chipcae::screen_compare::internal {
std::string digest(std::string_view s) {
    return jobmgr::sha256_hex(s);
}
namespace {
// C++ shortest-roundtrip conversion, followed by ECMAScript decimal placement.
std::string numeric(double v) {
    if (!std::isfinite(v))
        fail("INPUT_INVALID", "", "nonfinite number");
    if (v == 0)
        return "0";
    bool negative = v < 0;
    if (negative)
        v = -v;
    char buf[64];
    auto [end, ec] = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::scientific);
    if (ec != std::errc{})
        fail("INPUT_INVALID", "", "number conversion failed");
    std::string s(buf, end);
    auto e = s.find('e');
    auto mantissa = s.substr(0, e);
    int exp = std::stoi(s.substr(e + 1));
    std::string digits;
    for (char c : mantissa)
        if (c != '.')
            digits += c;
    int point = exp + 1;
    std::string out;
    if (exp >= -6 && exp < 21) {
        if (point <= 0)
            out = "0." + std::string(static_cast<std::size_t>(-point), '0') + digits;
        else if (static_cast<std::size_t>(point) >= digits.size())
            out = digits + std::string(static_cast<std::size_t>(point) - digits.size(), '0');
        else
            out = digits.substr(0, static_cast<std::size_t>(point)) + "." +
                  digits.substr(static_cast<std::size_t>(point));
    } else {
        out = digits.substr(0, 1);
        if (digits.size() > 1)
            out += "." + digits.substr(1);
        out += "e";
        if (exp >= 0)
            out += "+";
        out += std::to_string(exp);
    }
    return (negative ? "-" : "") + out;
}
void emit(const Json& v, std::string& out) {
    if (v.is_object()) {
        out += '{';
        bool first = true;
        for (auto it = v.begin(); it != v.end(); ++it) {
            if (!first)
                out += ',';
            first = false;
            out += Json(it.key()).dump(-1, ' ', false, Json::error_handler_t::strict);
            out += ':';
            emit(it.value(), out);
        }
        out += '}';
    } else if (v.is_array()) {
        out += '[';
        bool first = true;
        for (const auto& x : v) {
            if (!first)
                out += ',';
            first = false;
            emit(x, out);
        }
        out += ']';
    } else if (v.is_number())
        out += numeric(v.get<double>());
    else
        out += v.dump(-1, ' ', false, Json::error_handler_t::strict);
}
void missing(const Json& a, const std::string& p) {
    if (!a.is_array())
        fail("INPUT_INVALID", p, "missing array required");
    const std::set<std::string> codes = {
        "POINT_MISSING", "REFERENCE_MISSING", "INPUT_INVALID", "UNSUPPORTED", "INTEGRITY_FAILED"};
    for (std::size_t i = 0; i < a.size(); ++i) {
        auto q = p + "/" + std::to_string(i);
        keys(a[i], {"field", "code", "reason"}, q);
        for (auto k : {"field", "code", "reason"})
            text(a[i][k], q + "/" + k);
        if (!codes.contains(a[i]["code"].get<std::string>()))
            fail("INPUT_INVALID", q + "/code", "unknown missing code");
    }
}
} // namespace
std::string canonical_bytes(const Json& v) {
    std::string out;
    emit(v, out);
    return out;
}
std::string typed_digest(std::string_view type, const Json& v) {
    return digest(canonical_bytes(Json::array({type, "screen-c14n/1", v})));
}
std::string write_comparison(Json& v) {
    v.erase("assessment_hash");
    auto raw = canonical_bytes(v);
    v["assessment_hash"] = digest(raw);
    return canonical_bytes(v);
}
Json read_comparison(std::string_view raw) {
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
        for (auto it = b.begin(); it != b.end(); ++it)
            text(it.value(), p + "/" + it.key());
        method(b["method"], p + "/method");
    }
    if (!v["eligible"].is_boolean() || v["eligible"] != false)
        fail("INPUT_INVALID", "/eligible", "eligible must be false");
    if (!v["additional_heat_solves"].is_number_integer() || v["additional_heat_solves"] != 0)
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
    }
    auto claimed = v["assessment_hash"];
    auto pre = v;
    pre.erase("assessment_hash");
    if (digest(canonical_bytes(pre)) != claimed.get<std::string>())
        fail("INTEGRITY_FAILED", "/assessment_hash", "comparison preimage digest mismatch");
    return v;
}
} // namespace chipcae::screen_compare::internal
