#pragma once
#include <jsoncons/json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
namespace chipcae::screen {
using Json = jsoncons::json;
struct Rejection : std::runtime_error {
    std::string code, kind, id, field;
    std::vector<Rejection> related;
    Rejection(
        std::string code, std::string kind, std::string id, std::string field, std::string reason);
};
Json parse_strict(std::string_view bytes);
void validate_envelope(const Json& command);
void validate_error_code(std::string_view code);
Json reject(const Json& command, const Rejection& error);
Json envelope(const Json& command, std::string_view status);
std::string text(const Json& value, std::string_view key, std::string fallback = {});
} // namespace chipcae::screen
