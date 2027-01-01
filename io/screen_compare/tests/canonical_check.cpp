#include "../internal/types.hpp"

#include <bit>
#include <cstdint>
#include <iostream>
#include <utility>
namespace chipcae::screen_compare::internal {
[[noreturn]] void fail(std::string c, std::string p, std::string r) {
    throw Diagnostic(std::move(c), std::move(p), std::move(r));
}
} // namespace chipcae::screen_compare::internal
int main() {
    using namespace chipcae::screen_compare::internal;
    const std::pair<const char*, const char*> vectors[] = {
        {"-0.0", "0"},
        {"1e-7", "1e-7"},
        {"1e-6", "0.000001"},
        {"1e20", "100000000000000000000"},
        {"1e21", "1e+21"},
        {"333333333.33333329", "333333333.3333333"},
        {"5e-324", "5e-324"},
        {"1.7976931348623157e308", "1.7976931348623157e+308"},
        {"{\"𐀀\":1,\"\ue000\":2,\"é\":-0}", "{\"é\":0,\"\ue000\":2,\"𐀀\":1}"}};
    for (auto [raw, expected] : vectors)
        if (canonical_bytes(Json::parse(raw)) != expected) {
            std::cerr << raw;
            return 1;
        }
    // Deterministic finite binary64 coverage beyond decimal fixture vectors.
    std::uint64_t bits = 1;
    for (int i = 0; i < 10000; ++i) {
        bits = bits * 6364136223846793005ULL + 1442695040888963407ULL;
        double v = std::bit_cast<double>(bits);
        if (!std::isfinite(v) || v == 0)
            continue;
        auto raw = canonical_bytes(Json(v));
        auto decoded = Json::parse(raw).get<double>();
        if (std::bit_cast<std::uint64_t>(decoded) != bits)
            return 2;
    }
    return 0;
}
