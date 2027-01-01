#include <algorithm>
#include <charconv>
#include <chipcae/io/file_sha256.hpp>
#include <chipcae/io/screen_receipt/codec.hpp>
#include <cmath>
namespace chipcae::io::screen_receipt {
namespace {
std::u16string utf16(const std::string& text) {
    std::u16string out;
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i++]);
        std::uint32_t cp = lead;
        int trailing = 0;
        if (lead >= 0xc2 && lead <= 0xdf) {
            cp = lead & 31;
            trailing = 1;
        } else if (lead >= 0xe0 && lead <= 0xef) {
            cp = lead & 15;
            trailing = 2;
        } else if (lead >= 0xf0 && lead <= 0xf4) {
            cp = lead & 7;
            trailing = 3;
        } else if (lead >= 0x80)
            throw CodecError({"INPUT_INVALID", "json", "/", "invalid UTF-8 lead"});
        for (int j = 0; j < trailing; ++j) {
            if (i == text.size())
                throw CodecError({"INPUT_INVALID", "json", "/", "truncated UTF-8"});
            const auto c = static_cast<unsigned char>(text[i++]);
            if ((c & 0xc0) != 0x80)
                throw CodecError({"INPUT_INVALID", "json", "/", "invalid UTF-8 continuation"});
            cp = (cp << 6) | (c & 63);
        }
        if ((trailing == 1 && cp < 0x80) || (trailing == 2 && cp < 0x800) ||
            (trailing == 3 && cp < 0x10000) || (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff)
            throw CodecError({"INPUT_INVALID", "json", "/", "non-scalar or overlong UTF-8"});
        if (cp <= 0xffff)
            out.push_back(static_cast<char16_t>(cp));
        else {
            cp -= 0x10000;
            out.push_back(static_cast<char16_t>(0xd800 + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xdc00 + (cp & 1023)));
        }
    }
    return out;
}
std::string number(double value) {
    if (!std::isfinite(value))
        throw CodecError({"INPUT_INVALID", "json", "/", "nonfinite number"});
    if (value == 0)
        return "0";
    char buffer[64];
    const auto result =
        std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::general);
    if (result.ec != std::errc{})
        throw std::runtime_error("number formatting failed");
    std::string s(buffer, result.ptr);
    auto e = s.find_first_of("eE");
    int exponent = e == std::string::npos ? 0 : std::stoi(s.substr(e + 1));
    std::string digits = s.substr(0, e);
    const bool negative = digits.front() == '-';
    if (negative)
        digits.erase(0, 1);
    auto dot = digits.find('.');
    int decimal =
        dot == std::string::npos ? static_cast<int>(digits.size()) : static_cast<int>(dot);
    if (dot != std::string::npos)
        digits.erase(dot, 1);
    decimal += exponent;
    while (digits.size() > 1 && digits.front() == '0') {
        digits.erase(0, 1);
        --decimal;
    }
    while (digits.size() > 1 && digits.back() == '0')
        digits.pop_back();
    std::string out;
    if (decimal > 0 && decimal <= 21) {
        out = digits;
        if (decimal >= static_cast<int>(digits.size()))
            out.append(decimal - digits.size(), '0');
        else
            out.insert(static_cast<std::size_t>(decimal), ".");
    } else if (decimal <= 0 && decimal > -6) {
        out = "0." + std::string(static_cast<std::size_t>(-decimal), '0') + digits;
    } else {
        out = digits.substr(0, 1);
        if (digits.size() > 1)
            out += "." + digits.substr(1);
        const int power = decimal - 1;
        out += "e" + std::string(power >= 0 ? "+" : "") + std::to_string(power);
    }
    return negative ? "-" + out : out;
}
void emit(std::string& out, const Json& j) {
    if (j.is_double())
        out += number(j.as<double>());
    else if (j.is_int64() || j.is_uint64()) {
        const double v = j.as<double>();
        if (std::abs(v) > 9007199254740991.)
            throw CodecError({"INPUT_INVALID", "json", "/", "unsafe integer"});
        out += number(v);
    } else if (j.is_object()) {
        std::vector<std::string> keys;
        for (const auto& member : j.object_range())
            keys.push_back(member.key());
        std::sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) {
            return utf16(a) < utf16(b);
        });
        out += '{';
        bool first = true;
        for (const auto& key : keys) {
            if (!first)
                out += ',';
            first = false;
            out += Json(key).to_string();
            out += ':';
            emit(out, j.at(key));
        }
        out += '}';
    } else if (j.is_array()) {
        out += '[';
        bool first = true;
        for (const auto& item : j.array_range()) {
            if (!first)
                out += ',';
            first = false;
            emit(out, item);
        }
        out += ']';
    } else
        out += j.to_string();
}
void sort_id(Json& array, const char* key) {
    std::sort(array.array_range().begin(),
              array.array_range().end(),
              [key](const auto& a, const auto& b) {
                  return a.at(key).template as<std::string>() <
                         b.at(key).template as<std::string>();
              });
    for (std::size_t i = 1; i < array.size(); ++i)
        if (array[i - 1].at(key) == array[i].at(key))
            throw CodecError({"INPUT_INVALID", "case", key, "duplicate stable id"});
}
} // namespace
std::string canonical(const Json& value) {
    std::string out;
    emit(out, value);
    return out;
}
std::string byte_hash(std::string_view bytes) {
    file_sha256_detail::Sha256 hash;
    hash.update(bytes.data(), bytes.size());
    return hash.hex_final();
}
std::string typed_hash(std::string_view kind, Json payload) {
    if (kind == "input" || kind == "physics") {
        if (payload.contains("materials"))
            sort_id(payload["materials"], "material_id");
        if (payload.contains("dies")) {
            sort_id(payload["dies"], "die_id");
            for (auto& die : payload["dies"].array_range()) {
                sort_id(die["spots"], "spot_id");
                if (kind == "physics")
                    die.erase("display_name");
            }
        }
        if (payload.contains("metrics"))
            std::sort(payload["metrics"].array_range().begin(),
                      payload["metrics"].array_range().end());
        if (kind == "input")
            payload = Json{jsoncons::json_object_arg,
                           {{"case", payload}, {"files", Json(jsoncons::json_array_arg)}}};
        else {
            payload.erase("metrics");
            payload.erase("material_evidence");
        }
    } else if (kind == "command")
        payload.erase("case");
    else if (kind == "model") {
        payload.erase("model_id");
        payload.erase("model_hash");
    } else if (kind == "result")
        payload.erase("result_hash");
    return byte_hash(
        canonical(Json(jsoncons::json_array_arg, {std::string(kind), "screen-c14n/1", payload})));
}
} // namespace chipcae::io::screen_receipt
