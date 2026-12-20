#include "screen_account_check/fixture.hpp"

#include <cmath>
#include <stdexcept>

namespace screen_account_check {
void canonical_numbers(Json& value);
namespace {
Json row(const std::string& id,
         const Json& expected,
         const Json& actual,
         const std::string& status,
         const std::string& reason = "") {
    Json r;
    r["case_id"] = id;
    r["expected"] = expected;
    r["actual"] = actual;
    r["status"] = status;
    r["missing_reason"] = reason;
    if (expected.is_number() && actual.is_number()) {
        const double ref = expected.as<double>(), value = actual.as<double>();
        r["absolute_difference"] = std::abs(value - ref);
        if (ref != 0)
            r["relative_difference"] = std::abs((value - ref) / ref);
        else
            r["relative_difference"] = Json::null();
    }
    return r;
}
} // namespace
Report make_report(const Json& input, const Accounting& result) {
    Json out;
    out["implementation"] = Json::array();
    out["engineering"] = Json::array();
    out["eligible"] = false;
    out["retain_baseline"] = true;
    out["solver_calls"] = 0;
    const auto id = input.contains("case_id") ? input["case_id"].as<std::string>() : "parse";
    const Json expected =
        input.contains("reference_result") ? input["reference_result"] : Json::null();
    const bool has_error = result.quantities.contains("diagnostic");
    Json actual = has_error ? Json("REJECT") : Json(0);
    bool failed = has_error || expected != actual;
    auto summary = row(id, expected, actual, failed ? "FAIL" : "PASS");
    if (has_error)
        summary["diagnostic"] = result.quantities["diagnostic"];
    else if (failed)
        summary["diagnostic"] = "reference.mismatch";
    out["implementation"].push_back(summary);
    std::size_t seq = 0;
    for (const auto& finding : result.findings) {
        out["implementation"].push_back(row(id + "/" + finding.item + "/" + std::to_string(seq++),
                                            finding.expected,
                                            finding.actual,
                                            finding.status,
                                            finding.missing_reason));
        failed = failed || finding.status == "FAIL";
    }
    out["quantities"] = result.quantities;
    for (const auto* item : {"integration",
                             "method_dual_signatures",
                             "engineering_limits",
                             "native_residual_zero_rhs_underflow",
                             "production_stage_cost",
                             "million_cell_tree_RSS_PSS"}) {
        auto evidence = row(std::string("engineering.") + item,
                            "independent signed evidence",
                            "UNVERIFIED",
                            "UNVERIFIED",
                            std::string("missing ") + item);
        if (std::string(item) == "native_residual_zero_rhs_underflow" &&
            input.contains("native_residual"))
            evidence["observed"] = input["native_residual"];
        evidence["owner"] = "Zhiwei";
        evidence["source"] = "I25@3.2 audit-data 5.2; checker-lock; screen-checks-struct.json and "
                             "screen-checks-hmm.json";
        out["engineering"].push_back(evidence);
    }
    auto& cost = out["cost"];
    cost["cells"] = input.contains("cells") ? input["cells"].size() : 0;
    cost["sources"] = input.contains("sources") ? input["sources"].size() : 0;
    cost["faces"] =
        result.quantities.contains("faces")
            ? result.quantities["faces"].size() + result.quantities["internal_faces"].size()
            : 0;
    cost["solver_calls"] = 0;
    cost["failed"] = failed;
    canonical_numbers(out);
    return {out, failed};
}
Report check_arrays(const Json& input) {
    Accounting result;
    try {
        account(parse_fixture(input), result);
    } catch (const std::exception& e) {
        const std::string code = e.what();
        const bool stable = code.starts_with("validation.") || code.starts_with("operator.") ||
                            code.starts_with("source.") || code.starts_with("face.") ||
                            code.starts_with("balance.") || code.starts_with("readout.") ||
                            code == "UNIT_MISMATCH" || code == "identity" ||
                            code == "POINT_MISSING";
        result.quantities["diagnostic"] = stable ? code : "validation.shape";
    }
    return make_report(input, result);
}
} // namespace screen_account_check
