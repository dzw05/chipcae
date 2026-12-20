#include "driver.hpp"

#include <fstream>
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv) try {
    using namespace chipcae::screen_compare::v1;
    std::map<std::string, std::string> args;
    if (argc != 9)
        throw std::invalid_argument("screen_compare --input CASE --output NEW_DIRECTORY --cells "
                                    "5000|50000|100000 --scenario cold|multi_rhs|reassemble");
    for (int i = 1; i < argc; i += 2)
        if (!args.emplace(argv[i], argv[i + 1]).second)
            throw std::invalid_argument("duplicate option");
    const std::filesystem::path input = args.at("--input"), output = args.at("--output");
    const auto bytes = std::filesystem::file_size(input);
    if (!bytes || bytes > 1024 * 1024)
        throw std::invalid_argument("invalid case size");
    std::ifstream in(input, std::ios::binary);
    std::string raw(bytes, '\0');
    if (!in.read(raw.data(), bytes) || in.peek() != EOF)
        throw std::runtime_error("case read failed");
    auto plan = synthetic_plan(raw, args.at("--cells"), args.at("--scenario"));
    if (!std::filesystem::create_directories(output))
        throw std::runtime_error("output already exists");
    auto report = compare(plan, output);
    save(output, raw, plan, report);
    std::cout << "synthetic " << report.status << " rows=" << report.matched.size()
              << " wall_s=" << report.elapsed_s << " peak_rss_bytes=" << report.peak_rss_bytes
              << '\n';
    return report.status == "UNVERIFIED" ? 0 : 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
