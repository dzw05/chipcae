#pragma once

#include "chipcae/mesh/screen_real_trace/v1.hpp"

#include <chrono>
#include <string_view>

namespace chipcae::mesh::screen_real_trace::detail {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
inline double seconds(Clock::time_point since) {
    return std::chrono::duration<double>(Clock::now() - since).count();
}
inline Json object(std::initializer_list<std::pair<std::string, Json>> values) {
    return Json(jsoncons::json_object_arg, values);
}
inline Json array(std::initializer_list<Json> values = {}) {
    return Json(jsoncons::json_array_arg, values);
}
[[noreturn]] inline void invalid(const std::string& path, const std::string& reason) {
    throw Error{path, "INPUT_INVALID " + reason};
}
[[noreturn]] inline void integrity(const std::string& path, const std::string& reason) {
    throw Error{path, "INTEGRITY_FAILED " + reason};
}
std::string digest(std::string_view bytes);
Json parse_json(const std::string& bytes, const std::string& field);
std::string read_file(const fs::path& file, const std::string& field);
void write_file(const fs::path& file, std::string_view bytes);
std::string canonical(const Json& value);
} // namespace chipcae::mesh::screen_real_trace::detail
