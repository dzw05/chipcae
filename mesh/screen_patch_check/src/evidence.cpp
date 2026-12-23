#include "check.hpp"

#include <algorithm>
namespace chipcae::mesh::screen_patch_check::v1 {
void Check::row(const std::string& id,
                Json expected,
                Json actual,
                bool ok,
                const char* reason,
                const char* unit,
                Json detail,
                bool known) {
    Json diff = nullptr, absolute = nullptr, relative = nullptr;
    if (expected.is_number() && actual.is_number()) {
        double ref = number(expected), d = finite(number(actual) - ref);
        diff = d;
        absolute = std::abs(d);
        if (std::abs(ref) > 0 && std::isfinite(d / ref))
            relative = std::abs(d / ref);
    }
    if (!known)
        unknown = true;
    else if (!ok)
        ++failures;
    rows.push_back(Json::array({id,
                                std::move(expected),
                                std::move(actual),
                                diff,
                                unit,
                                !known ? "UNVERIFIED"
                                : ok   ? "PASS"
                                       : "FAIL",
                                known && !ok ? reason : "",
                                known ? Json(nullptr) : Json(reason),
                                absolute,
                                relative,
                                std::move(detail)}));
}
void Check::numeric(const std::string& id,
                    double expected,
                    double actual,
                    const char* unit,
                    Json detail,
                    bool exact) {
    finite(expected);
    finite(actual);
    row(id,
        expected,
        actual,
        bits(expected, actual) || (std::abs(expected) <= 0 && std::abs(actual) <= 0),
        exact ? "value mismatch" : "unsigned tolerance",
        unit,
        std::move(detail),
        exact);
}
void Check::finish(ReportV1& result, const std::string& id) {
    Json item;
    item["case_id"] = id;
    item["object_id"] = "all";
    item["check_id"] = name;
    item["expected"] = 0;
    item["actual"] = failures;
    item["difference"] = failures;
    item["unit"] = "violations";
    item["status"] = failures ? "FAIL" : unknown ? "UNVERIFIED" : "PASS";
    item["reason"] = failures ? "see object rows" : "";
    item["missing_reason"] = unknown ? Json("unsigned tolerance") : Json(nullptr);
    item["columns"] = Json::array({"object_id",
                                   "expected",
                                   "actual",
                                   "difference",
                                   "unit",
                                   "status",
                                   "reason",
                                   "missing_reason",
                                   "absolute",
                                   "relative",
                                   "detail"});
    item["objects"] = std::move(rows);
    result.failed |= failures != 0;
    result.unverified |= unknown;
    result.items.push_back(std::move(item));
}
namespace {
struct Gate {
    const char* name;
    double bound;
    bool strict;
    const char* unit;
    int line;
    bool minimum = false;
    bool nonnegative = false;
};
constexpr Gate gates[] = {{"original_relative", 3e-10, false, "1", 22},
                          {"max_cell_abs", 1e-8, true, "W", 23},
                          {"global_abs", 1e-9, true, "W", 24},
                          {"xmin", 1e-9, true, "W", 25},
                          {"xmax", 1e-9, true, "W", 25},
                          {"ymin", 1e-9, true, "W", 25},
                          {"ymax", 1e-9, true, "W", 25},
                          {"copper_nonzero", 1e-12, false, "1", 60},
                          {"copper_zero", 0, false, "m3", 60},
                          {"mms_order", 1.8, false, "1", 65, true},
                          {"anisotropy_residual", 3e-10, false, "1", 66},
                          {"iteration_growth", 1.5, false, "1", 67, false, true},
                          {"layer_temperature", 1e-6, false, "K", 68},
                          {"same_grid_temperature", 1e-5, false, "K", 68},
                          {"diag3", 1e-9, false, "1", 64},
                          {"affine", 1e-6, false, "1", 68},
                          {"near_zero", 1e-10, false, "W", 68},
                          {"hmm_floor_nonzero", 1e-12, false, "1", 0}};
void numerical(const Json& x, const std::string& id, const ReportV1& physical, ReportV1& result) {
    const Json empty;
    const auto& metrics = x.contains("metrics") ? x.at("metrics") : empty;
    require(metrics.is_object(), "invalid metrics");
    Check check("gates");
    // A supplied summary cannot hide an individual affine face violation.
    for (const auto& item : physical.items.array_range()) {
        if (key(item.at("check_id")) != "linear_field" || key(item.at("status")) == "PASS")
            continue;
        for (const auto& row : item.at("objects").array_range()) {
            auto face = key(row[0]);
            if (!face.starts_with("face/") || face.ends_with("/analytic"))
                continue;
            if (std::abs(number(row[1])) <= 0) {
                check.row("diag3/" + face,
                          nullptr,
                          row[2],
                          false,
                          "zero rule missing",
                          "W",
                          nullptr,
                          false);
            } else {
                const auto& relative = row[9];
                check.row("diag3/" + face,
                          1e-9,
                          relative,
                          !relative.is_null() && number(relative) <= 1e-9,
                          "affine flux exceeded",
                          "1",
                          Json::array({row[1], row[2]}));
                check.row("affine/" + face,
                          1e-6,
                          relative,
                          !relative.is_null() && number(relative) <= 1e-6,
                          "general flux exceeded",
                          "1",
                          Json::array({row[1], row[2]}));
            }
        }
    }
    for (auto gate : gates) {
        if (!metrics.contains(gate.name) || metrics.at(gate.name).is_null()) {
            check.row(gate.name,
                      gate.bound,
                      nullptr,
                      false,
                      "missing measurement",
                      gate.unit,
                      nullptr,
                      false);
            continue;
        }
        const auto& value = metrics.at(gate.name);
        bool valid = value.is_number();
        double signed_value = valid ? number(value) : 0;
        double a = std::abs(signed_value);
        bool pass = valid && (!gate.nonnegative || signed_value >= 0) &&
                    (gate.minimum  ? signed_value >= gate.bound
                     : gate.strict ? a < gate.bound
                                   : a <= gate.bound);
        check.row(gate.name,
                  gate.bound,
                  value,
                  pass,
                  valid ? "threshold exceeded" : "nonfinite",
                  gate.unit,
                  Json::array({gate.minimum  ? ">="
                               : gate.strict ? "<"
                                             : "<=",
                               gate.line}));
    }
    if (metrics.contains("diag3_zero_reference"))
        check.row("diag3_zero_reference",
                  nullptr,
                  metrics.at("diag3_zero_reference"),
                  false,
                  "zero rule missing",
                  "W",
                  nullptr,
                  false);
    if (metrics.contains("native")) {
        const auto& n = metrics.at("native");
        double rhs = number(n.at("bnorm")), r = number(n.at("rnorm")), rtol = number(n.at("rtol"));
        require(rhs >= 0 && r >= 0 && rtol > 0 && n.at("exit_ok").is_bool(),
                "invalid native metrics");
        bool pass = n.at("exit_ok").as<bool>() && r <= finite(rhs * rtol);
        if (rhs <= 0)
            pass = pass && n.at("zero_branch").as<bool>() && n.at("zero_solution").as<bool>();
        check.row("native", rhs * rtol, r, pass, "native convergence or exit", "W", n);
    }
    check.finish(result, id);
}
void costs(const Json& x, Json& pair) {
    Json components;
    const Json empty;
    const auto& records = x.contains("costs") ? x.at("costs") : empty;
    auto base = key(pair.at("baseline_id"));
    const auto& b = records.contains(base) ? records.at(base) : empty;
    const auto& c = records.contains("local_candidate") ? records.at("local_candidate") : empty;
    bool same = true;
    for (auto name : {"hardware",
                      "threads",
                      "build_sha",
                      "input_sha",
                      "boundary",
                      "material",
                      "power",
                      "output",
                      "reference_version"}) {
        same = same && b.contains(name) && c.contains(name) && !b.at(name).is_null() &&
               b.at(name) == c.at(name);
    }
    bool complete = true, nonincrease = true, decrease = false;
    for (auto name : {"import_s",
                      "map_s",
                      "assemble_s",
                      "solve_s",
                      "write_s",
                      "exit_s",
                      "total_s",
                      "rss_B",
                      "pss_B",
                      "exchange_B",
                      "solve_calls",
                      "failure_s"}) {
        const Json baseline = b.contains(name) ? b.at(name) : Json(nullptr);
        const Json candidate = c.contains(name) ? c.at(name) : Json(nullptr);
        for (auto p : {&baseline, &candidate})
            if (!p->is_null())
                require(number(*p) >= 0, "negative cost");
        Json difference = nullptr;
        if (same && !baseline.is_null() && !candidate.is_null()) {
            double d = finite(number(candidate) - number(baseline));
            difference = d;
            nonincrease &= d <= 0;
            decrease |= d < 0;
        } else
            complete = false;
        Json component;
        component["baseline"] = baseline;
        component["candidate"] = candidate;
        component["difference"] = difference;
        components[name] = std::move(component);
    }
    pair["costs"] = std::move(components);
    pair["matched_conditions"] = same;
    pair["complete_costs"] = complete;
    pair["component_improvement"] = complete && nonincrease && decrease &&
                                    pair.at("engineering").at("status").as<std::string>() == "PASS";
    pair["benefit"] = "UNVERIFIED";
    pair["eligible"] = false;
    pair["retain_baseline"] = true;
}
} // namespace
Json evidence(const Json& x, const std::string& id, ReportV1& result) {
    ReportV1 engineering;
    numerical(x, id, result, engineering);
    Json item;
    item["check_id"] = "engineering";
    item["case_id"] = id;
    item["object_id"] = "candidate";
    item["expected"] = "signed evidence";
    item["actual"] = nullptr;
    item["difference"] = nullptr;
    item["unit"] = "1";
    item["status"] = engineering.failed ? "FAIL" : "UNVERIFIED";
    item["reason"] = engineering.failed ? "known gate violation" : "dispatch unsupported";
    item["missing_reason"] = Json::array({"integrated version",
                                          "independent verification",
                                          "dual signatures",
                                          "real temperature",
                                          "local limits",
                                          "cost policy"});
    constexpr auto lock = "a1f6495a5c1ad82958959a2f1c665573ea34f5655435116532a2e0baefe73769";
    if (!x.contains("evidence") || !x.at("evidence").contains("checker_lock_sha256")) {
        item.at("missing_reason").push_back("missing lock");
    } else if (key(x.at("evidence").at("checker_lock_sha256")) != lock) {
        item.at("missing_reason").push_back("digest mismatch");
    }
    item["owner"] = "Zhiwei";
    item["gates"] = std::move(engineering.items);
    item["dispatch"] = "UNSUPPORTED";
    item["eligible"] = false;
    item["retain_baseline"] = true;
    for (auto& pair : result.comparisons.array_range()) {
        pair["engineering"]["status"] = item.at("status");
        pair["engineering"]["missing_reason"] = item.at("missing_reason");
        costs(x, pair);
    }
    result.items.push_back(item);
    return item.at("status");
}
ReportV1 check_candidate(const InputV1& v, const std::string& id) {
    ReportV1 result;
    Check grid("coverage"), transition("transition_area"), balance("face_conservation"),
        linear("linear_field");
    coverage(v, grid);
    grid.finish(result, id);
    if (!validate_input(v).valid)
        return result;
    int exponent = 0;
    // Restrict exact arithmetic to the bounded dyadic construction. Other
    // input retains signed diagnostics, without inventing a tolerance.
    bool exact = bits(v.a, 300) && bits(std::frexp(v.scale, &exponent), 0.5);
    for (int i = 0; i < 3; ++i)
        exact = exact && bits(v.k[i], 1 << i) && bits(v.b[i], 2 << i);
    exact = exact && exponent >= -16 && exponent <= 16;
    for (auto endpoint : v.domain)
        exact = exact && std::abs(endpoint) <= 65536;
    for (const auto& cell : v.cells)
        for (int d = 0; d < 3; ++d) {
            auto length = cell.region.box[d + 3] - cell.region.box[d];
            exact = exact && std::has_single_bit(static_cast<std::uint64_t>(length));
        }
    temperatures(v, linear, result, exact);
    faces(v, transition, balance, linear, exact);
    transition.finish(result, id);
    balance.finish(result, id);
    linear.finish(result, id);
    return result;
}
Json invalid(const std::string& id, const std::string& reason) {
    Json item;
    item["case_id"] = id;
    item["check_id"] = "input";
    item["object_id"] = "input";
    item["status"] = "INPUT_INVALID";
    item["expected"] = "valid input";
    item["actual"] = nullptr;
    item["difference"] = nullptr;
    item["unit"] = "1";
    item["reason"] = reason;
    item["missing_reason"] = nullptr;
    Json output;
    output["items"] = Json::array({item});
    output["status"] = "INPUT_INVALID";
    output["implementation"] = "INPUT_INVALID";
    output["engineering"] = "UNVERIFIED";
    output["eligible"] = false;
    output["retain_baseline"] = true;
    output["solve_calls"] = 0;
    return output;
}
Json run(const Json& x, const std::string& id) {
    try {
        auto v = decode(x);
        auto validation = validate_input(v);
        auto result = check_candidate(v, id);
        if (!validation.valid) {
            auto output = invalid(id, validation.reason);
            for (auto& item : result.items.array_range())
                output.at("items").push_back(std::move(item));
            return output;
        }
        Json output;
        output["implementation"] = result.failed       ? "FAIL"
                                   : result.unverified ? "UNVERIFIED"
                                                       : "PASS";
        output["engineering"] = evidence(x, id, result);
        output["status"] = result.failed || output.at("engineering").as<std::string>() == "FAIL"
                               ? "FAIL"
                               : output.at("implementation").as<std::string>();
        output["items"] = std::move(result.items);
        output["comparisons"] = std::move(result.comparisons);
        output["eligible"] = false;
        output["retain_baseline"] = true;
        output["solve_calls"] = 0;
        return output;
    } catch (const std::exception& e) {
        return invalid(id, e.what());
    }
}
} // namespace chipcae::mesh::screen_patch_check::v1
