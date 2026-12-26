#pragma once
#include "protocol.hpp"
namespace chipcae::screen {
std::string canonical(const Json& value);
std::string digest(std::string_view type, const Json& payload);
Json canonical_case(Json value);
Json canonical_command(Json value);
Json input_identity(Json value, Json files = Json::array());
void check_native_size(std::uint64_t bytes);
std::string native_entry_bytes(const Json& command);
Json submission_identity(const Json& command);
Json hashes(std::string_view case_bytes, Json snapshot, Json command);
Json ordering(std::uint64_t nx, std::uint64_t ny, std::uint64_t nz, const Json& value);
Json numeric_gate(std::string_view gate, const Json& values);
} // namespace chipcae::screen
