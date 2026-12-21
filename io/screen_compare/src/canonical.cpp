#include "../internal/types.hpp"

#include <charconv>
#include <chipcae/jobmgr/local_paths.hpp>
#include <cmath>
#include <sstream>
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
// jsoncons escapes DEL and uses uppercase hex. comparison-c14n/1 requires
// literal DEL and lowercase escapes for C0 controls, even in member names.
void quote(std::string_view text, std::ostream& out) {
    constexpr char hex[] = "0123456789abcdef";
    out.put('"');
    std::size_t start = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        auto c = static_cast<unsigned char>(text[i]);
        if (c >= 32 && c != '"' && c != '\\')
            continue;
        out << text.substr(start, i - start) << '\\';
        switch (c) {
        case '"':
        case '\\':
            out.put(static_cast<char>(c));
            break;
        case '\b':
            out.put('b');
            break;
        case '\f':
            out.put('f');
            break;
        case '\n':
            out.put('n');
            break;
        case '\r':
            out.put('r');
            break;
        case '\t':
            out.put('t');
            break;
        default:
            out << "u00" << hex[c >> 4] << hex[c & 15];
        }
        start = i + 1;
    }
    out << text.substr(start) << '"';
}
} // namespace
void emit_canonical(const Value& v, std::ostream& out) {
    if (v.is_object()) {
        out.put('{');
        bool first = true;
        for (const auto& member : v.object_range()) {
            if (!first)
                out.put(',');
            first = false;
            quote(member.key(), out);
            out.put(':');
            emit_canonical(member.value(), out);
        }
        out.put('}');
    } else if (v.is_array()) {
        out.put('[');
        bool first = true;
        for (const auto& x : v.array_range()) {
            if (!first)
                out.put(',');
            first = false;
            emit_canonical(x, out);
        }
        out.put(']');
    } else if (v.is_number())
        out << numeric(v.as<double>());
    else if (v.is_string())
        quote(v.as_string_view(), out);
    else
        v.dump(out);
}
std::string canonical_bytes(const Value& v) {
    std::ostringstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    emit_canonical(v, out);
    return std::move(out).str();
}
std::string typed_digest(std::string_view type, const Value& v) {
    return digest(canonical_bytes(array({type, "screen-c14n/1", v})));
}
} // namespace chipcae::screen_compare::internal
