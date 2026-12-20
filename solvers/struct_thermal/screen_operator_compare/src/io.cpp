#include "screen_compare/compare_v1.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <fstream>

namespace chipcae::screen_compare::v1 {
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559 &&
              std::endian::native == std::endian::little);
std::string write_f8(const std::filesystem::path& path, const Field& values) {
    if (!std::ranges::all_of(values, [](double x) { return std::isfinite(x); }))
        return "INPUT_INVALID";
    auto f = std::fopen(path.c_str(), "wbx");
    if (!f)
        return "IO_ERROR";
    auto n = std::fwrite(values.data(), sizeof(double), values.size(), f);
    return std::fclose(f) == 0 && n == values.size() ? "OK" : "IO_ERROR";
}
Field read_f8(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    auto bytes = file.tellg();
    if (bytes < 0 || bytes % 8)
        return {};
    Field values(std::size_t(bytes) / 8);
    if (!file.seekg(0).read(reinterpret_cast<char*>(values.data()), bytes) ||
        !std::ranges::all_of(values, [](double x) { return std::isfinite(x); }))
        return {};
    return values;
}
} // namespace chipcae::screen_compare::v1
