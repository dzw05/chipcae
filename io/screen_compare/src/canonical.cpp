#include "../internal/types.hpp"

#include <charconv>
#include <chipcae/jobmgr/local_paths.hpp>
#include <cmath>
namespace chipcae::screen_compare::internal {
std::string digest(std::string_view s) {
    return jobmgr::sha256_hex(s);
}
namespace {
// C++ shortest-roundtrip conversion, followed by ECMAScript decimal placement.
std::string numeric(double v) {
    if (!std::isfinite(v))
        fail("INPUT_INVALID", "", "nonfinite number");
    if (v == 0)
        return "0";
    bool negative = v < 0;
    if (negative)
        v = -v;
    char buf[64];
    auto [end, ec] = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::scientific);
    if (ec != std::errc{})
        fail("INPUT_INVALID", "", "number conversion failed");
    std::string s(buf, end);
    auto e = s.find('e');
    auto mantissa = s.substr(0, e);
    int exp = std::stoi(s.substr(e + 1));
    std::string digits;
    for (char c : mantissa)
        if (c != '.')
            digits += c;
    int point = exp + 1;
    std::string out;
    if (exp >= -6 && exp < 21) {
        if (point <= 0)
            out = "0." + std::string(static_cast<std::size_t>(-point), '0') + digits;
        else if (static_cast<std::size_t>(point) >= digits.size())
            out = digits + std::string(static_cast<std::size_t>(point) - digits.size(), '0');
        else
            out = digits.substr(0, static_cast<std::size_t>(point)) + "." +
                  digits.substr(static_cast<std::size_t>(point));
    } else {
        out = digits.substr(0, 1);
        if (digits.size() > 1)
            out += "." + digits.substr(1);
        out += "e";
        if (exp >= 0)
            out += "+";
        out += std::to_string(exp);
    }
    return (negative ? "-" : "") + out;
}
void emit(const Json& v, std::string& out) {
    if (v.is_object()) {
        out += '{';
        bool first = true;
        for (auto it = v.begin(); it != v.end(); ++it) {
            if (!first)
                out += ',';
            first = false;
            out += Json(it.key()).dump(-1, ' ', false, Json::error_handler_t::strict);
            out += ':';
            emit(it.value(), out);
        }
        out += '}';
    } else if (v.is_array()) {
        out += '[';
        bool first = true;
        for (const auto& x : v) {
            if (!first)
                out += ',';
            first = false;
            emit(x, out);
        }
        out += ']';
    } else if (v.is_number())
        out += numeric(v.get<double>());
    else
        out += v.dump(-1, ' ', false, Json::error_handler_t::strict);
}
} // namespace
std::string canonical_bytes(const Json& v) {
    std::string out;
    emit(v, out);
    return out;
}
std::string typed_digest(std::string_view type, const Json& v) {
    return digest(canonical_bytes(Json::array({type, "screen-c14n/1", v})));
}
} // namespace chipcae::screen_compare::internal
