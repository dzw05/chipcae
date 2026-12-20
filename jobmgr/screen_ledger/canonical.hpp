#pragma once
#include "protocol.hpp"
namespace chipcae::screen {
std::string canonical(const Json& value);
std::string digest(std::string_view type, const Json& payload);
Json canonical_case(Json value);
Json hashes(std::string_view case_bytes, Json snapshot, Json command);
Json numeric_gate(std::string_view gate, const Json& values);
} // namespace chipcae::screen
