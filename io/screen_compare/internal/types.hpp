#pragma once
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <jsoncons/json.hpp>
#include <ostream>
#include <stdexcept>
#include <string>
#include <string_view>
namespace chipcae::screen_compare::internal {
using Value = jsoncons::json;
// Own documents at the ResultSource boundary. Nested values are borrowed
// directly from jsoncons, including during the canonical conversion check.
struct Json {
    Value value;
    Json(Value v) : value(std::move(v)) {}
    static Json parse(std::string_view raw) {
        return Value::parse(raw,
                            jsoncons::json_options{}.err_handler(jsoncons::strict_json_parsing{}));
    }
    template <class T>
    T get() const {
        return value.as<T>();
    }
};
inline Value object(std::initializer_list<std::pair<std::string, Value>> members) {
    return Value(jsoncons::json_object_arg, members);
}
inline Value array(std::initializer_list<Value> items = {}) {
    return Value(jsoncons::json_array_arg, items);
}
using jsoncons::null_type;

struct Diagnostic : std::runtime_error {
    std::string code, pointer;
    Diagnostic(std::string c, std::string p, std::string reason)
        : std::runtime_error(std::move(reason)), code(std::move(c)), pointer(std::move(p)) {}
};
[[noreturn]] void fail(std::string code, std::string pointer, std::string reason);
Value parse(std::string_view raw);
void keys(const Value&,
          std::initializer_list<std::string_view>,
          std::string path = "",
          bool required = true);
void text(const Value&, std::string path);
void number(const Value&, std::string path);
void unique(const Value&, std::string_view key, std::string path);
void method(const Value&, std::string path);
void hash_text(const Value&, std::string path);
void probe_key(const Value&, const std::string& path);
void read_method(const Value&, const std::string& path);
void emit_canonical(const Value&, std::ostream&);
void validate_result(const Value&);
std::string canonical_bytes(const Value&);
inline std::string canonical_bytes(const Json& doc) {
    return canonical_bytes(doc.value);
}
std::string digest(std::string_view);
std::string typed_digest(std::string_view type, const Value&);
Value read_comparison(std::string_view);
std::string write_comparison(Value&);
Value audit_reuse(const Value&);
Value run_request(const Value&);
Value dispatch(std::string_view, const std::function<void(std::string_view)>&);
std::string acceptance_request(std::string_view);
} // namespace chipcae::screen_compare::internal
