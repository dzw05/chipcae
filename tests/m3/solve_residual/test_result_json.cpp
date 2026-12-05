#include "result_solve_residual.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <jsoncons/json.hpp>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
namespace fs = std::filesystem;
namespace solve = chipcae::solve;
using json = jsoncons::json;
void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}
void near(double actual, double reference, const std::string& message) {
    constexpr double u = 0x1p-53;
    require(std::isfinite(actual) && std::isfinite(reference) &&
                std::abs(actual - reference) <= 100 * u * std::max(1.0, std::abs(reference)),
            message);
}
std::string bytes(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    require(bool(input), "cannot read test file: " + path.string());
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
void write_bytes(const fs::path& path, const std::string& contents) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << contents;
    output.close();
    require(bool(output), "cannot write test fixture: " + path.string());
}
json read_json(const fs::path& path) {
    return json::parse(bytes(path));
}
void write_json(const fs::path& path, const json& value) {
    jsoncons::json_options options;
    options.float_format(jsoncons::float_chars_format::general).precision(17);
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    value.dump(output, options);
    output.close();
    require(bool(output), "cannot serialize test fixture");
}
const fs::path source = CHIPCAE_SOURCE_DIR;
const fs::path frozen = source / "tests/contract/fixtures/i6-result-subset-1.0/"
                                 "vv_result_nightly/nightly.vv_result.json";
struct CaseFiles {
    fs::path directory, result;
    CaseFiles() {
        std::random_device random;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int attempt = 0; attempt < 100; ++attempt) {
            const auto candidate =
                fs::temp_directory_path() /
                ("chipcae-residual-json-" + std::to_string(stamp) + "-" + std::to_string(random()));
            if (fs::create_directory(candidate)) {
                directory = candidate;
                result = directory / "result.json";
                fs::copy_file(frozen, result);
                return;
            }
        }
        throw std::runtime_error("cannot create isolated temporary directory");
    }
    CaseFiles(const CaseFiles&) = delete;
    CaseFiles& operator=(const CaseFiles&) = delete;
    ~CaseFiles() {
        std::error_code error;
        fs::remove_all(directory, error);
        if (error)
            std::cerr << "test cleanup: " << error.message() << '\n';
    }
};
solve::KspSolveResidual record(bool converged = true, std::string field = "thermal") {
    return {std::move(field),
            "cg",
            "jacobi",
            converged ? 4 : 1,
            std::sqrt(2.0),
            converged ? 1.2345678901234567e-15 : .5,
            converged ? "CONVERGED_RTOL" : "DIVERGED_ITS",
            converged};
}
solve::SolveResidualReport report(bool converged = true) {
    solve::SolveResidualReport value;
    value.linear_solves.push_back(record(converged));
    return value;
}
void preserved(const json& before, const json& after) {
    for (const auto& member : before.object_range()) {
        if (member.key() == "verdict" || member.key() == "solve_residuals")
            continue;
        require(after.contains(member.key()),
                "upsert lost top-level key: " + std::string(member.key()));
        require(after.at(member.key()) == member.value(),
                "upsert changed foreign value: " + std::string(member.key()));
    }
}
void validate_i6(const json& document) {
    const auto schema = read_json(source / "tools/vv/schema/vv-result-0.2.schema.json");
    require(schema.at("additionalProperties").as<bool>(), "I6 must allow optional result fields");
    require(schema.at("properties").at("schema").at("const").as<std::string>() ==
                "chipcae.vv_result/0.2",
            "frozen I6 schema constant");
    for (const auto& key : schema.at("required").array_range())
        require(document.contains(key.as<std::string>()), "missing I6 required key");
    require(document.at("schema").as<std::string>() == "chipcae.vv_result/0.2", "schema value");
    require(document.at("data_class").as<std::string>() == "synthetic", "synthetic data only");
}
void validate_record(const json& actual, const solve::KspSolveResidual& expected) {
    require(actual.at("field").as<std::string>() == expected.field, "exact field");
    require(actual.at("ksp_type").as<std::string>() == expected.ksp_type, "exact KSP type");
    require(actual.at("pc_type").as<std::string>() == expected.pc_type, "exact PC type");
    require(actual.at("iterations").as<int>() == expected.iterations, "exact iteration count");
    require(actual.at("converged_reason").as<std::string>() == expected.converged_reason,
            "exact symbolic reason");
    require(actual.at("converged").as<bool>() == expected.converged, "converged boolean");
    near(actual.at("initial_true_residual").as<double>(),
         expected.initial_true_residual,
         "initial norm serialization precision");
    near(actual.at("final_true_residual").as<double>(),
         expected.final_true_residual,
         "final norm serialization precision");
}
void rejected_unchanged(const fs::path& path,
                        const solve::SolveResidualReport& value,
                        const std::string& expected) {
    const auto before = bytes(path);
    const auto status = solve::upsert_solve_residuals_result_json(path, value);
    require(bytes(path) == before, "rejected input must remain byte-for-byte unchanged");
    require(status.error == expected, "expected " + expected + ", got " + status.error);
}
void writes_i6_required_and_solve_residuals() {
    CaseFiles files;
    const auto before = read_json(files.result);
    auto value = report();
    value.balance = solve::GlobalBalanceResidual{6, 6, 0, {-1, 2, -3}};
    const auto status = solve::upsert_solve_residuals_result_json(files.result, value);
    require(status.error.empty(), "valid report must write: " + status.error);
    const auto after = read_json(files.result);
    validate_i6(after);
    preserved(before, after);
    require(after.at("verdict").as<std::string>() == "pass", "all converged must pass");
    const auto& residuals = after.at("solve_residuals");
    require(residuals.at("norm").as<std::string>() == "unpreconditioned_true_residual_l2",
            "exact norm descriptor");
    require(residuals.at("linear_solves").size() == 1, "one serialized solve");
    validate_record(residuals.at("linear_solves").at(0), value.linear_solves[0]);
    const auto& balance = residuals.at("balance");
    near(balance.at("net_heat_flux").as<double>(), 6, "net heat flux");
    near(balance.at("source_power").as<double>(), 6, "source power");
    near(balance.at("heat_imbalance").as<double>(), 0, "signed heat imbalance");
    require(balance.at("net_force").size() == 3, "three force components");
    for (std::size_t d = 0; d < 3; ++d)
        near(balance.at("net_force").at(d).as<double>(),
             value.balance->net_force[d],
             "signed force component");
}
void upsert_preserves_foreign_keys() {
    CaseFiles files;
    auto before = read_json(files.result);
    before["notes"] = json::parse(R"(["keep"])");
    write_json(files.result, before);
    const auto status = solve::upsert_solve_residuals_result_json(files.result, report());
    require(status.error.empty(), "notes report must write: " + status.error);
    const auto after = read_json(files.result);
    preserved(before, after);
    require(after.at("notes") == json::parse(R"(["keep"])"), "exact notes preservation");
}
void nonconverged_report_verdict_is_fail(bool mixed) {
    CaseFiles files;
    auto value = report(false);
    if (mixed)
        value.linear_solves.insert(value.linear_solves.begin(), record(true, "mechanics"));
    const auto status = solve::upsert_solve_residuals_result_json(files.result, value);
    require(status.error.empty(), "valid divergent report is successful I/O: " + status.error);
    require(fs::is_regular_file(files.result), "divergent report must exist");
    const auto after = read_json(files.result);
    require(after.at("verdict").as<std::string>() == "fail", "divergent report must fail verdict");
    const auto& solves = after.at("solve_residuals").at("linear_solves");
    require(solves.size() == value.linear_solves.size(), "all records retained in order");
    for (std::size_t i = 0; i < value.linear_solves.size(); ++i)
        validate_record(solves.at(i), value.linear_solves[i]);
}
void repeated_upsert_replaces_entire_object() {
    CaseFiles files;
    auto before = read_json(files.result);
    before["solve_residuals"] = json::parse(R"({"obsolete":42})");
    write_json(files.result, before);
    auto first = report();
    first.linear_solves.push_back(record(false, "mechanics"));
    first.balance = solve::GlobalBalanceResidual{6, 5, 1, {1, 2, 3}};
    auto status = solve::upsert_solve_residuals_result_json(files.result, first);
    require(status.error.empty(), "first upsert: " + status.error);
    const auto once = read_json(files.result);
    require(!once.at("solve_residuals").contains("obsolete"), "replace old optional object");
    auto second = report();
    second.linear_solves[0].field = "mechanics";
    status = solve::upsert_solve_residuals_result_json(files.result, second);
    require(status.error.empty(), "second upsert: " + status.error);
    const auto twice = read_json(files.result);
    preserved(before, twice);
    const auto& residuals = twice.at("solve_residuals");
    require(!residuals.contains("balance"), "absent optional balance must not survive replacement");
    require(residuals.at("linear_solves").size() == 1, "replace rather than append solves");
    validate_record(residuals.at("linear_solves").at(0), second.linear_solves[0]);
    require(twice.at("verdict").as<std::string>() == "pass",
            "new converged report updates verdict");
    const auto raw = bytes(files.result);
    const std::string key = "\"solve_residuals\"";
    const auto offset = raw.find(key);
    require(offset != std::string::npos && raw.find(key, offset + key.size()) == std::string::npos,
            "exactly one solve_residuals key after repeated upsert");
}
} // namespace
int main() {
    int failed = 0;
    auto run = [&](const std::string& name, const std::function<void()>& body) {
        try {
            body();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& e) {
            ++failed;
            std::cerr << "FAIL " << name << ": " << e.what() << '\n';
        }
    };
    run("writes_i6_required_and_solve_residuals", writes_i6_required_and_solve_residuals);
    run("upsert_preserves_foreign_keys", upsert_preserves_foreign_keys);
    run("nonconverged_report_verdict_is_fail", [] { nonconverged_report_verdict_is_fail(false); });
    run("mixed_report_verdict_is_fail", [] { nonconverged_report_verdict_is_fail(true); });
    run("repeated_upsert_replaces_entire_object", repeated_upsert_replaces_entire_object);
    // U+017F (long s) folds to ASCII s; bytewise tolower is insufficient.
    for (const std::string key :
         {"Solve_Residuals", "SOLVE_RESIDUALS", "solve_Residuals", "\xC5\xBFolve_residuals"})
        run("upsert_rejects_wrong_case_keys_" + key, [=] {
            CaseFiles files;
            auto before = read_json(files.result);
            before[key] = json::object();
            write_json(files.result, before);
            rejected_unchanged(files.result, report(), "case_variant_key");
        });
    run("upsert_rejects_empty_path", [] {
        const auto status = solve::upsert_solve_residuals_result_json({}, report());
        require(status.error == "empty_path", "empty path must be rejected first");
    });
    for (const std::string key :
         {"schema", "case_id", "data_class", "label", "date", "commit", "qoi", "verdict"})
        run("missing_required_i6_field_" + key, [=] {
            CaseFiles files;
            auto before = read_json(files.result);
            before.erase(key);
            write_json(files.result, before);
            rejected_unchanged(files.result, report(), "missing_required_i6_fields");
        });
    run("error_precedence_empty_path_before_invalid_report", [] {
        require(solve::upsert_solve_residuals_result_json({}, {}).error == "empty_path",
                "empty path precedes empty report");
        auto value = report();
        value.linear_solves[0].field = "Thermal";
        require(solve::upsert_solve_residuals_result_json({}, value).error == "empty_path",
                "empty path precedes invalid field");
    });
    run("error_precedence_missing_keys_before_case_and_report", [] {
        CaseFiles files;
        auto before = read_json(files.result);
        before.erase("qoi");
        before["Solve_Residuals"] = json::object();
        write_json(files.result, before);
        rejected_unchanged(files.result, {}, "missing_required_i6_fields");
    });
    run("error_precedence_case_before_report", [] {
        CaseFiles files;
        auto before = read_json(files.result);
        before["Solve_Residuals"] = json::object();
        write_json(files.result, before);
        rejected_unchanged(files.result, {}, "case_variant_key");
        auto value = report();
        value.linear_solves[0].field = "Thermal";
        rejected_unchanged(files.result, value, "case_variant_key");
    });
    run("upsert_rejects_empty_report", [] {
        CaseFiles files;
        rejected_unchanged(files.result, {}, "empty_report");
        const auto missing = files.directory / "missing.json";
        require(solve::upsert_solve_residuals_result_json(missing, {}).error == "empty_report",
                "empty report cannot create synthetic document");
        require(!fs::exists(missing), "invalid report must not create a file");
    });
    for (const std::string field : {"Thermal", "MECHANICS", "", "other"})
        run("upsert_rejects_invalid_field_" + field, [=] {
            CaseFiles files;
            auto value = report();
            value.linear_solves[0].field = field;
            rejected_unchanged(files.result, value, "invalid_field");
        });
    run("balance_only_is_valid_and_verdict_fail", [] {
        CaseFiles files;
        solve::SolveResidualReport value;
        value.balance = solve::GlobalBalanceResidual{5, 6, -1, {-1, 2, -3}};
        const auto status = solve::upsert_solve_residuals_result_json(files.result, value);
        require(status.error.empty(), "balance-only report must write: " + status.error);
        const auto after = read_json(files.result);
        require(after.at("verdict").as<std::string>() == "fail",
                "no solve establishes convergence");
        const auto& residuals = after.at("solve_residuals");
        require(residuals.at("linear_solves").empty(), "balance only has no linear solves");
        near(residuals.at("balance").at("heat_imbalance").as<double>(), -1, "signed imbalance");
    });
    run("nonexistent_destination_uses_frozen_synthetic_template", [] {
        CaseFiles files;
        fs::remove(files.result);
        const auto status = solve::upsert_solve_residuals_result_json(files.result, report());
        require(status.error.empty(), "new destination must write: " + status.error);
        require(fs::is_regular_file(files.result), "synthetic destination must be created");
        const auto after = read_json(files.result);
        const auto fixture = read_json(frozen);
        validate_i6(after);
        for (const std::string key :
             {"schema", "case_id", "data_class", "label", "date", "commit", "qoi"})
            require(after.at(key) == fixture.at(key), "synthetic required template value: " + key);
        require(after.at("verdict").as<std::string>() == "pass", "new converged result verdict");
    });
    for (const double nonfinite : {std::numeric_limits<double>::quiet_NaN(),
                                   std::numeric_limits<double>::infinity(),
                                   -std::numeric_limits<double>::infinity()})
        for (int member = 0; member < 8; ++member)
            run("reject_nonfinite_" + std::to_string(member) + "_" + std::to_string(nonfinite),
                [=] {
                    CaseFiles files;
                    auto value = report();
                    value.balance = solve::GlobalBalanceResidual{};
                    if (member == 0)
                        value.linear_solves[0].initial_true_residual = nonfinite;
                    else if (member == 1)
                        value.linear_solves[0].final_true_residual = nonfinite;
                    else if (member == 2)
                        value.balance->net_heat_flux = nonfinite;
                    else if (member == 3)
                        value.balance->source_power = nonfinite;
                    else if (member == 4)
                        value.balance->heat_imbalance = nonfinite;
                    else
                        value.balance->net_force[member - 5] = nonfinite;
                    const auto before = bytes(files.result);
                    const auto status =
                        solve::upsert_solve_residuals_result_json(files.result, value);
                    require(!status.error.empty(), "nonfinite numeric payload must be rejected");
                    require(bytes(files.result) == before,
                            "nonfinite rejection must preserve bytes");
                });
    run("malformed_json_is_unchanged_and_reports_error", [] {
        CaseFiles files;
        write_bytes(files.result, "{ broken json\n");
        const auto before = bytes(files.result);
        const auto status = solve::upsert_solve_residuals_result_json(files.result, report());
        require(!status.error.empty(), "parse failure must report an error");
        require(bytes(files.result) == before, "malformed input must remain unchanged");
    });
    run("unwritable_path_reports_error_without_touching_existing_file", [] {
        CaseFiles files;
        const auto before = bytes(files.result);
        // ENOTDIR is deterministic even when tests run with elevated filesystem permissions.
        const auto status =
            solve::upsert_solve_residuals_result_json(files.result / "child.json", report());
        require(!status.error.empty(), "non-directory parent must report filesystem failure");
        require(bytes(files.result) == before, "filesystem failure must preserve parent bytes");
    });
    return failed ? 1 : 0;
}
