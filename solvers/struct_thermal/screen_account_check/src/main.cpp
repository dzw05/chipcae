#include "screen_account_check/check.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#if defined(__linux__) || defined(__APPLE__)
#include <sys/resource.h>
#endif
#include <iostream>

int main(int argc, char** argv) {
    const auto started = std::chrono::steady_clock::now();
    try {
        if (argc != 2)
            throw std::runtime_error("expected one fixture path");
        std::ifstream input(argv[1]);
        if (!input)
            throw std::runtime_error("cannot read fixture");
        auto report = screen_account_check::check(screen_account_check::Json::parse(input));
        auto& cost = report.value["cost"];
        cost["wall_s"] =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        cost["input_bytes"] = std::filesystem::file_size(argv[1]);
        cost["solver_calls"] = 0;
        cost["production_stages"] = "UNVERIFIED";
        cost["tree_RSS_PSS"] = "UNVERIFIED: no external process-tree sampler";
#if defined(__linux__) || defined(__APPLE__)
        rusage usage{};
        if (getrusage(RUSAGE_SELF, &usage) == 0) {
#if defined(__APPLE__)
            cost["self_peak_rss_bytes"] = static_cast<std::uint64_t>(usage.ru_maxrss);
            cost["PSS"] = "UNAVAILABLE on macOS";
#else
            cost["self_peak_rss_bytes"] = static_cast<std::uint64_t>(usage.ru_maxrss) * 1024;
#endif
        }
#endif
        std::cout << report.value << '\n';
        return report.rejected ? 1 : 0;
    } catch (const std::exception& error) {
        screen_account_check::Json report;
        report["implementation"] = screen_account_check::Json::array();
        screen_account_check::Json row;
        row["case_id"] = "parse";
        row["expected"] = "valid fixture";
        row["actual"] = "REJECT";
        row["status"] = "FAIL";
        row["diagnostic"] = "validation.parse";
        row["missing_reason"] = error.what();
        report["implementation"].push_back(row);
        report["engineering"] = screen_account_check::Json::array();
        report["eligible"] = false;
        report["retain_baseline"] = true;
        report["solver_calls"] = 0;
        std::cout << report << '\n';
        std::cerr << error.what() << '\n';
        return 1;
    }
}
