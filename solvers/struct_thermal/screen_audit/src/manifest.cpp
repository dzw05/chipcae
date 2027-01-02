#include "chipcae/solvers/struct_thermal/screen_audit/structured_v1.hpp"
#include "sha256_stream.hpp"

#include <charconv>
#include <cmath>
#include <jsoncons/json.hpp>
#include <jsoncons/json_cursor.hpp>
#include <limits>
#include <memory>
#include <set>
#include <stdexcept>
namespace chipcae::solvers::struct_thermal::screen_audit::v1 {
namespace {
void reject_duplicates(const std::string& input) {
    jsoncons::json_string_cursor cursor(input);
    std::vector<std::set<std::string>> keys;
    for (; !cursor.done(); cursor.next()) {
        auto type = cursor.current().event_type();
        if (type == jsoncons::staj_event_type::begin_object)
            keys.emplace_back();
        if (type == jsoncons::staj_event_type::end_object) {
            if (keys.empty())
                throw std::invalid_argument("unmatched object");
            else
                keys.pop_back();
        }
        if (type == jsoncons::staj_event_type::key)
            if (keys.empty() || !keys.back().insert(cursor.current().get<std::string>()).second)
                throw std::invalid_argument("duplicate JSON key");
    }
}
std::u16string utf16(std::string_view text) {
    std::u16string out;
    for (std::size_t i = 0; i < text.size();) {
        auto c = static_cast<unsigned char>(text[i++]);
        std::uint32_t cp = c;
        unsigned more = 0;
        if (c >= 0xf0) {
            cp = c & 7;
            more = 3;
        } else if (c >= 0xe0) {
            cp = c & 15;
            more = 2;
        } else if (c >= 0xc0) {
            cp = c & 31;
            more = 1;
        }
        const auto count = more;
        if (c >= 0x80 && (c < 0xc2 || c > 0xf4))
            throw std::invalid_argument("invalid UTF8 lead");
        while (more--) {
            if (i == text.size())
                throw std::invalid_argument("truncated UTF8");
            auto next = static_cast<unsigned char>(text[i++]);
            if ((next & 0xc0) != 0x80)
                throw std::invalid_argument("invalid UTF8 continuation");
            cp = (cp << 6) | (next & 63);
        }
        if ((count == 1 && cp < 0x80) || (count == 2 && cp < 0x800) ||
            (count == 3 && cp < 0x10000) || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
            throw std::invalid_argument("invalid UTF8 code point");
        if (cp > 0xffff) {
            cp -= 0x10000;
            out.push_back(static_cast<char16_t>(0xd800 + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xdc00 + (cp & 1023)));
        } else
            out.push_back(static_cast<char16_t>(cp));
    }
    return out;
}
std::string number(double value) {
    if (!std::isfinite(value))
        throw std::invalid_argument("nonfinite canonical number");
    if (value == 0)
        return "0";
    char buffer[64];
    auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    if (result.ec != std::errc{})
        throw std::invalid_argument("number conversion");
    std::string text(buffer, result.ptr);
    auto exp = text.find_first_of("eE");
    if (exp == std::string::npos)
        return text;
    int exponent = std::stoi(text.substr(exp + 1));
    auto mantissa = text.substr(0, exp);
    bool negative = mantissa.front() == '-';
    if (negative)
        mantissa.erase(0, 1);
    auto dot = mantissa.find('.');
    int decimal =
        dot == std::string::npos ? static_cast<int>(mantissa.size()) : static_cast<int>(dot);
    if (dot != std::string::npos)
        mantissa.erase(dot, 1);
    decimal += exponent;
    std::string out;
    if (exponent >= -6 && exponent < 21) {
        if (decimal <= 0)
            out = "0." + std::string(static_cast<std::size_t>(-decimal), '0') + mantissa;
        else if (static_cast<std::size_t>(decimal) >= mantissa.size())
            out = mantissa + std::string(static_cast<std::size_t>(decimal) - mantissa.size(), '0');
        else {
            out = mantissa;
            out.insert(static_cast<std::size_t>(decimal), ".");
        }
    } else {
        out = mantissa.substr(0, 1);
        if (mantissa.size() > 1)
            out += "." + mantissa.substr(1);
        int e = decimal - 1;
        out += "e";
        if (e >= 0)
            out += "+";
        out += std::to_string(e);
    }
    return negative ? "-" + out : out;
}
std::string canonical(const jsoncons::json& value) {
    if (value.is_object()) {
        std::vector<std::string> keys;
        for (const auto& kv : value.object_range()) {
            (void)utf16(kv.key()); // Retain UTF-8 validation independently of ordering.
            keys.emplace_back(kv.key());
        }
        // std::string compares the original UTF-8 bytes, including supplementary keys.
        std::sort(keys.begin(), keys.end());
        std::string out = "{";
        bool first = true;
        for (const auto& item : keys) {
            if (!first)
                out += ",";
            first = false;
            out += jsoncons::json(item).to_string() + ":" + canonical(value.at(item));
        }
        return out + "}";
    }
    if (value.is_array()) {
        std::string out = "[";
        bool first = true;
        for (const auto& v : value.array_range()) {
            if (!first)
                out += ",";
            first = false;
            out += canonical(v);
        }
        return out + "]";
    }
    if (value.is_number()) {
        double v = value.as<double>();
        if ((value.is_int64() || value.is_uint64()) && std::abs(v) > 9007199254740991.)
            throw std::invalid_argument("unsafe integer");
        return number(v);
    }
    return value.to_string();
}
} // namespace
Error canonical_digest(const std::string& type, const std::string& metadata, std::string& digest) {
    try {
        reject_duplicates(metadata);
        auto payload = jsoncons::json::parse(metadata);
        jsoncons::json preimage = jsoncons::json::array();
        preimage.push_back(type);
        preimage.push_back("screen-c14n/1");
        preimage.push_back(payload);
        auto bytes = canonical(preimage);
        chipcae::jobmgr::detail::Sha256 hash;
        hash.update(bytes);
        digest = hash.hex_final();
        return {};
    } catch (const std::exception& e) {
        return {"manifest", e.what()};
    }
}
Error validate_metadata(const StructuredProductionViewV1& v) {
    try {
        reject_duplicates(v.mg_json);
        reject_duplicates(v.order_json);
        reject_duplicates(v.binding_json);
        auto mg = jsoncons::json::parse(v.mg_json), order = jsoncons::json::parse(v.order_json),
             binding = jsoncons::json::parse(v.binding_json);
        if (!mg.is_object() || !order.is_object() || !binding.is_object() || !mg.contains("pc") ||
            !mg.contains("arrays"))
            return {"metadata", "missing actual metadata"};
        // Only this replay arithmetic and grid traversal are implemented.
        if (order.at("grid").as<std::string>() != "jik" ||
            order.at("precision").as<std::string>() != "binary64" ||
            order.at("rounding").as<std::string>() != "nearest" ||
            order.at("sum").as<std::string>() != "compensated" ||
            binding.at("attempt_id").as<std::string>().empty() ||
            binding.at("native_version").as<std::string>().empty())
            return {"metadata", "unsupported replay metadata or missing binding"};
        const auto& directions = order.at("directions");
        const std::array<const char*, 6> names{"-x", "+x", "-y", "+y", "-z", "+z"};
        if (!directions.is_array() || directions.size() != names.size())
            return {"metadata", "missing direction order"};
        for (std::size_t i = 0; i < names.size(); ++i)
            if (v.directions[i] >= names.size() ||
                directions.at(i).as<std::string>() != names[v.directions[i]])
                return {"metadata", "direction order contradicts replay"};
        std::set<std::string> supplied;
        for (const auto& a : v.raw_arrays) {
            if (!supplied.insert(a.path).second)
                return {"metadata", "duplicate logical array"};
            std::size_t width = a.dtype == "u1" ? 1 : a.dtype == "ascii96" ? 96 : 8;
            if (a.dtype != "u1" && a.dtype != "f8" && a.dtype != "i8" && a.dtype != "ascii96")
                return {"metadata", "unsupported raw dtype"};
            std::size_t count = 1;
            for (auto d : a.shape) {
                if (!d || count > std::numeric_limits<std::size_t>::max() / d / width)
                    return {"metadata", "raw array overflow"};
                count *= d;
            }
            if (a.little_endian_bytes.size() != count * width)
                return {"metadata", "truncated raw array"};
        }
        const auto& arrays = mg.at("arrays");
        if (!arrays.is_array())
            return {"metadata", "mg arrays not a list"};
        std::set<std::string> referenced;
        for (const auto& item : arrays.array_range()) {
            auto path =
                item.is_string() ? item.as<std::string>() : item.at("path").as<std::string>();
            if (!referenced.insert(path).second || !supplied.contains(path) ||
                path.find("/struct/mg_arrays/") != 0)
                return {"metadata", "missing or duplicate mg original"};
        }
        if (mg.at("pc").as<std::string>() != "none") {
            if (arrays.empty() || !mg.contains("application_order") || !mg.contains("levels") ||
                !mg.at("levels").is_array() || mg.at("levels").empty() ||
                !mg.at("application_order").is_array() || mg.at("application_order").empty())
                return {"metadata", "missing actual coarse arrays or application order"};
            // Entries name original arrays, either directly or via an explicit path object.
            for (const auto* key : {"levels", "application_order"}) {
                for (const auto& item : mg.at(key).array_range()) {
                    if (!item.is_string() && (!item.is_object() || !item.contains("path") ||
                                              !item.at("path").is_string()))
                        return {"metadata", "invalid mg level or application reference"};
                    const auto path = item.is_string() ? item.as<std::string>()
                                                       : item.at("path").as<std::string>();
                    if (!referenced.contains(path))
                        return {"metadata", "unknown mg level or application reference"};
                }
            }
        }
        return {};
    } catch (const std::exception& e) {
        return {"metadata", e.what()};
    }
}
} // namespace chipcae::solvers::struct_thermal::screen_audit::v1

namespace chipcae::solvers::struct_thermal::screen_audit::v1 {
Error validate_publication_lock(const std::string& input, const std::string& method) {
    try {
        reject_duplicates(input);
        const auto lock = jsoncons::json::parse(input);
        if (!lock.is_object() || !lock.contains("method") || !lock.at("method").is_string() ||
            lock.at("method").as<std::string>() != method || method != "cc_struct_tpfa/1")
            return {"lock", "missing or mismatched method"};
        if (!lock.contains("checks") || !lock.at("checks").is_array() || lock.at("checks").empty())
            return {"lock", "missing checks"};
        std::set<std::string> checks;
        for (const auto& check : lock.at("checks").array_range()) {
            if (!check.is_string() || check.as<std::string>().empty() ||
                !checks.insert(check.as<std::string>()).second)
                return {"lock", "invalid or duplicate check"};
        }
        if (!lock.contains("signatures") || !lock.at("signatures").is_array() ||
            lock.at("signatures").size() < 2)
            return {"lock", "missing dual signatures"};
        std::set<std::string> signers;
        for (const auto& signature : lock.at("signatures").array_range()) {
            if (!signature.is_object() || !signature.contains("signer") ||
                !signature.at("signer").is_string() ||
                signature.at("signer").as<std::string>().empty() ||
                !signature.contains("signature") || !signature.at("signature").is_string() ||
                signature.at("signature").as<std::string>().empty() ||
                !signers.insert(signature.at("signer").as<std::string>()).second)
                return {"lock", "invalid or duplicate signer"};
        }
        // Shape validation cannot certify external signatures or full method inventory.
        return {};
    } catch (const std::exception&) {
        return {"lock", "invalid lock JSON"};
    }
}
} // namespace chipcae::solvers::struct_thermal::screen_audit::v1
