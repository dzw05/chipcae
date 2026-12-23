#include "screen_account_check/fixture.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#if defined(__linux__) || defined(__APPLE__)
#include <sys/resource.h>
#endif

namespace {
void representable(const screen_account_check::Json& value) {
    if (value.tag() == jsoncons::semantic_tag::bigdec ||
        value.tag() == jsoncons::semantic_tag::bigint)
        throw std::runtime_error("numeric literal exceeds the fixture representation");
    if (value.is_number() && !std::isfinite(value.as<double>()))
        throw std::runtime_error("nonfinite numeric literal");
    if (value.is_array())
        for (const auto& item : value.array_range())
            representable(item);
    if (value.is_object())
        for (const auto& item : value.object_range())
            representable(item.value());
}
} // namespace
int main(int argc, char** argv) {
    using screen_account_check::Json;
    const auto started = std::chrono::steady_clock::now();
    screen_account_check::Report report;
    Json fixture;
    std::uintmax_t input_bytes = 0;
    try {
        if (argc != 2)
            throw std::runtime_error("expected one fixture path");
        const auto status = std::filesystem::symlink_status(argv[1]);
        if (!std::filesystem::is_regular_file(status))
            throw std::runtime_error("fixture must be a regular file");
        input_bytes = std::filesystem::file_size(argv[1]);
        std::ifstream input(argv[1]);
        if (!input)
            throw std::runtime_error("cannot read fixture");
        fixture = Json::parse(input);
        representable(fixture);
        report = screen_account_check::check(fixture);
    } catch (const std::exception& error) {
        screen_account_check::Accounting result;
        result.quantities["diagnostic"] = "validation.parse";
        fixture = Json::object();
        fixture["case_id"] = "parse";
        fixture["reference_result"] = "valid fixture";
        report = screen_account_check::make_report(fixture, result);
        report.value["implementation"][0]["missing_reason"] = error.what();
    }
    auto& cost = report.value["cost"];
    cost["wall_s"] =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    cost["input_bytes"] = input_bytes;
    cost["solver_calls"] = 0;
    cost["failed"] = report.rejected;
    cost["cells"] = fixture.contains("cells") ? fixture["cells"].size() : 0;
    cost["sources"] = fixture.contains("sources") ? fixture["sources"].size() : 0;
    if (!cost.contains("faces"))
        cost["faces"] = "UNVERIFIED: historical scalar probe";
    cost["production_stages"] = "UNVERIFIED";
    cost["tree_RSS_PSS"] = "UNVERIFIED: no external process-tree sampler";
    cost["PSS"] = "UNAVAILABLE: no process-tree sampler";
#if defined(__linux__) || defined(__APPLE__)
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) == 0) {
#if defined(__APPLE__)
        cost["self_peak_rss_bytes"] = static_cast<std::uint64_t>(usage.ru_maxrss);
        cost["PSS"] = "UNAVAILABLE on macOS";
#else
        cost["self_peak_rss_bytes"] = static_cast<std::uint64_t>(usage.ru_maxrss) * 1024;
#endif
    } else
        cost["self_peak_rss_bytes"] = "UNAVAILABLE: getrusage failed";
#else
    cost["self_peak_rss_bytes"] = "UNAVAILABLE on this platform";
#endif
    std::string output;
    jsoncons::json_options options;
    // Use the library's supported max_digits10 writer rather than its default
    // zero-normalizing fast path. This is serialization precision, not a tolerance.
    options.precision(std::numeric_limits<double>::max_digits10);
    for (int i = 0; i < 8; ++i) {
        output.clear();
        report.value.dump(output, options);
        const auto bytes = output.size() + 1;
        if (cost.contains("output_bytes") && cost["output_bytes"].as<std::size_t>() == bytes)
            break;
        cost["output_bytes"] = bytes;
        cost["exchange_bytes"] = input_bytes + bytes;
    }
    std::cout << output << '\n';
    return report.rejected ? 1 : 0;
}
