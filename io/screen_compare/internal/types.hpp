#pragma once
#include <filesystem>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
namespace chipcae::screen_compare::internal {
using Json = nlohmann::json;
struct Diagnostic : std::runtime_error {
    std::string code, pointer;
    Diagnostic(std::string c, std::string p, std::string reason)
        : std::runtime_error(std::move(reason)), code(std::move(c)), pointer(std::move(p)) {}
};
[[noreturn]] void fail(std::string code, std::string pointer, std::string reason);
Json parse(std::string_view raw);
void keys(const Json&,
          std::initializer_list<std::string_view>,
          std::string path = "",
          bool required = true);
void text(const Json&, std::string path);
void number(const Json&, std::string path);
void unique(const Json&, std::string_view key, std::string path);
void method(const Json&, std::string path);
void validate_result(const Json&);
std::string canonical_bytes(const Json&);
std::string digest(std::string_view);
std::string typed_digest(std::string_view type, const Json&);
Json read_comparison(std::string_view);
std::string write_comparison(Json&);
Json audit_reuse(const Json&);
Json run_request(const Json&);
std::string acceptance_request(std::string_view);
} // namespace chipcae::screen_compare::internal
