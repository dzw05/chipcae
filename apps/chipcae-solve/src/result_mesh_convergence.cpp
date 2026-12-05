#include "result_mesh_convergence.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <jsoncons/json.hpp>
#include <stdexcept>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace chipcae::solve {
namespace {
using namespace chipcae::adapt;
using Json = jsoncons::ojson; // Keep the original top-level key order on replacement.
constexpr std::array<const char*, kQoiCount> kNames{
    "temperature_rise", "warpage_pv", "traction_l2"};
static_assert(static_cast<std::size_t>(Qoi::TemperatureRise) == 0 &&
              static_cast<std::size_t>(Qoi::WarpagePv) == 1 &&
              static_cast<std::size_t>(Qoi::TractionL2) == 2 && kStopWindowLevels == 3);

bool valid_eta(const std::optional<double>& eta) {
    return eta && std::isfinite(*eta) && *eta >= 0.0;
}

Json finite_or_null(double value) {
    return std::isfinite(value) ? Json(value) : Json::null();
}

Json optional_json(const std::optional<double>& value) {
    // Reject an invalid supplied report rather than changing its optional state.
    if (value && !std::isfinite(*value))
        throw std::invalid_argument("nonfinite_report_quantity");
    return value ? Json(*value) : Json::null();
}

Json mesh_json(const MeshConvergenceReport& report) {
    Json mesh = Json::object();
    mesh["procedure"] = "celik_2008_jfe_gci + stern_2001_oscillatory";
    mesh["denominator"] = "abs_q_fine";
    mesh["stop_verdict"] = report.stop_verdict;
    mesh["terminal_failure"] = report.terminal_failure;
    mesh["reason"] = report.reason;
    Json doors = Json::array();
    for (std::size_t i = 0; i < kQoiCount; ++i) {
        const auto& block = report.doors[i];
        Json door = Json::object();
        door["qoi"] = kNames[i];
        Json q = Json::array();
        Json counts = Json::array();
        for (std::size_t j = 0; j < kStopWindowLevels; ++j) {
            q.push_back(finite_or_null(block.q[j]));
            counts.push_back(block.counts[j]);
        }
        door["q"] = std::move(q);
        door["counts"] = std::move(counts);
        door["observed_order"] = optional_json(block.observed_order);
        door["gci_fine"] = optional_json(block.gci_fine);
        door["eta"] = optional_json(block.eta);
        door["rho"] = optional_json(block.rho);
        door["oscillatory"] = block.oscillatory;
        door["passed"] = block.passed;
        doors.push_back(std::move(door));
    }
    mesh["doors"] = std::move(doors);
    return mesh;
}

Json synthetic_i6() {
    Json doc = Json::object();
    doc["schema"] = "chipcae.vv_result/0.2";
    doc["case_id"] = "mesh_convergence_synthetic";
    doc["data_class"] = "synthetic";
    doc["label"] = "计划值";
    // Frozen synthetic literals, not a measurement date or source revision.
    doc["date"] = "19700101";
    doc["commit"] = "0000000";
    doc["qoi"] = Json::object();
    doc["verdict"] = "fail";
    return doc;
}

bool case_variant(std::string key) {
    // The reserved key is ASCII. Non-ASCII bytes cannot fold to its ASCII letters.
    for (char& c : key)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return key == "mesh_convergence";
}

// mkstemp reserves a unique sibling without truncating any pre-existing file.
// Linux and macOS both provide this POSIX API. The guard also cleans up failures.
class TemporaryResultFile {
public:
    explicit TemporaryResultFile(const std::filesystem::path& target)
        : name_(target.string() + ".tmp.XXXXXX") {
        descriptor_ = mkstemp(name_.data());
        if (descriptor_ < 0)
            throw std::system_error(errno, std::generic_category(), "create temporary result");
    }
    TemporaryResultFile(const TemporaryResultFile&) = delete;
    TemporaryResultFile& operator=(const TemporaryResultFile&) = delete;
    ~TemporaryResultFile() {
        if (stream_)
            std::fclose(stream_);
        if (descriptor_ >= 0)
            close(descriptor_);
        std::error_code ignored;
        std::filesystem::remove(name_, ignored);
    }
    void replace(const std::filesystem::path& target, const std::string& content) {
        stream_ = fdopen(descriptor_, "wb");
        if (!stream_)
            throw std::system_error(errno, std::generic_category(), "open temporary result");
        descriptor_ = -1; // stream_ now owns the descriptor.
        if (std::fwrite(content.data(), 1, content.size(), stream_) != content.size() ||
            std::fflush(stream_) != 0)
            throw std::system_error(errno, std::generic_category(), "write temporary result");
        if (std::fclose(std::exchange(stream_, nullptr)) != 0)
            throw std::system_error(errno, std::generic_category(), "close temporary result");
        std::filesystem::rename(name_, target);
    }

private:
    std::string name_;
    int descriptor_{-1};
    std::FILE* stream_{};
};
} // namespace

chipcae::adapt::Result<MeshConvergenceReport>
mesh_convergence_from_history(const chipcae::adapt::StopInput& input) {
    MeshConvergenceReport report;
    const auto size = input.history.size();
    const auto first = size > kStopWindowLevels ? size - kStopWindowLevels : 0;
    for (std::size_t i = 0; i < kQoiCount; ++i)
        for (std::size_t j = first; j < size; ++j) {
            report.doors[i].q[j - first] = input.history[j].qoi[i];
            report.doors[i].counts[j - first] = input.history[j].counts[i];
        }
    if (size < kStopWindowLevels) {
        report.reason = "short_history";
        return {report, {}};
    }
    // Preflight by defect class across every door, so reason priority is global.
    // No partial derived values escape in a terminal report.
    const auto terminal = [&](const char* reason) -> Result<MeshConvergenceReport> {
        report.terminal_failure = true;
        report.reason = reason;
        for (auto& door : report.doors) {
            door.observed_order.reset();
            door.gci_fine.reset();
            door.eta.reset();
            door.rho.reset();
            door.oscillatory = false;
            door.passed = false;
        }
        return {report, {}};
    };
    for (std::size_t i = 0; i < kQoiCount; ++i)
        for (std::size_t j = 0; j < size; ++j)
            if (input.history[j].counts[i] == 0 ||
                (j > 0 && input.history[j].counts[i] <= input.history[j - 1].counts[i]))
                return terminal("non_monotonic_counts");
    for (const auto& door : report.doors)
        for (double q : door.q)
            if (!std::isfinite(q))
                return terminal("nonfinite_q");
    for (const auto& door : report.doors)
        if (!(std::abs(door.q[kStopWindowLevels - 1]) > 0.0))
            return terminal("zero_q_fine");
    for (const auto& eta : input.dwr_eta)
        if (!valid_eta(eta))
            return terminal("missing_or_invalid_eta");

    bool all_passed = true;
    for (std::size_t i = 0; i < kQoiCount; ++i) {
        if (!input.tol_rel[i] || !std::isfinite(*input.tol_rel[i]) || !(*input.tol_rel[i] > 0.0))
            return {std::nullopt, "missing_or_invalid_tol_rel"};
        std::vector<double> values;
        std::vector<std::size_t> counts;
        values.reserve(size);
        counts.reserve(size);
        for (const auto& level : input.history) {
            values.push_back(level.qoi[i]);
            counts.push_back(level.counts[i]);
        }
        auto& door = report.doors[i];
        const double denominator = std::abs(door.q[kStopWindowLevels - 1]);
        const auto result = gci(values, counts, denominator, input.gci_policy[i]);
        if (!result)
            return {std::nullopt, result.error};
        const double rho = *input.dwr_eta[i] / denominator; // IEEE binary64 division.
        if (!std::isfinite(rho) || !std::isfinite(result.value->value) ||
            !std::isfinite(result.value->observed_order))
            return terminal("nonfinite_derived_quantity");
        door.observed_order = result.value->observed_order;
        door.gci_fine = result.value->value;
        door.oscillatory = result.value->oscillatory;
        door.eta = input.dwr_eta[i];
        door.rho = rho;
        door.passed = rho <= *input.tol_rel[i] && *door.gci_fine <= *input.tol_rel[i];
        all_passed = all_passed && door.passed;
    }
    report.stop_verdict = all_passed;
    report.reason = all_passed ? "all three QoIs passed DWR rho and GCI/Stern"
                               : "at least one dimensionless QoI door failed";
    return {report, {}};
}

UpsertResult upsert_mesh_convergence_result_json(const std::filesystem::path& result_json,
                                                 const MeshConvergenceReport& report) {
    if (result_json.empty())
        return {false, "empty_path"};
    try {
        Json doc;
        if (std::filesystem::exists(result_json)) {
            if (!std::filesystem::is_regular_file(result_json))
                return {false, "result_json_not_regular_file"};
            std::ifstream stream(result_json, std::ios::binary);
            if (!stream)
                return {false, "cannot_read_result_json"};
            const std::string content{std::istreambuf_iterator<char>(stream),
                                      std::istreambuf_iterator<char>()};
            if (stream.bad())
                return {false, "cannot_read_result_json"};
            doc = content.empty() ? synthetic_i6() : Json::parse(content);
        } else {
            doc = synthetic_i6();
        }
        constexpr std::array required{
            "schema", "case_id", "data_class", "label", "date", "commit", "qoi", "verdict"};
        if (!doc.is_object() || std::any_of(required.begin(), required.end(), [&](const char* key) {
                return !doc.contains(key);
            }))
            return {false, "missing_required_i6_fields"};
        for (const auto& member : doc.object_range()) {
            const std::string key(member.key());
            if (key != "mesh_convergence" && case_variant(key))
                return {false, "case_variant_key"};
        }
        doc["verdict"] = report.stop_verdict && !report.terminal_failure ? "pass" : "fail";
        doc["mesh_convergence"] = mesh_json(report);
        jsoncons::json_options options;
        options.float_format(jsoncons::float_chars_format::general).precision(17);
        std::string content;
        doc.dump(content, options); // Finish validation/serialization before opening output.
        TemporaryResultFile temporary(result_json);
        temporary.replace(result_json, content);
        return {true, {}};
    } catch (const std::exception& error) {
        return {false, error.what()};
    }
}
} // namespace chipcae::solve
