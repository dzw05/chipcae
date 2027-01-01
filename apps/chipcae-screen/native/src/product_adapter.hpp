#pragma once
#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>

namespace chipcae::screen::native_v1 {
// Same budget as the product Reader; checked at compile time in the adapter.
inline constexpr std::size_t max_input_bytes = 512ULL * 1024 * 1024;
class ParsedProduct {
public:
    virtual ~ParsedProduct() = default;
    virtual std::string solve(const std::filesystem::path& output) = 0;
};
std::unique_ptr<ParsedProduct> parse_product(std::string bytes);
} // namespace chipcae::screen::native_v1
