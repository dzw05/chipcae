#include <algorithm>
#include <bit>
#include <charconv>
#include <chipcae/screen_sources/v1.hpp>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <vector>
namespace chipcae::screen_sources::v1 {
static std::u16string utf16(std::string_view text) {
    std::u16string out;
    for (std::size_t i = 0; i < text.size();) {
        auto c = static_cast<unsigned char>(text[i++]);
        std::uint32_t cp = c;
        unsigned int count = 0;
        if (c >= 0xf0) {
            cp = c & 7;
            count = 3;
        } else if (c >= 0xe0) {
            cp = c & 15;
            count = 2;
        } else if (c >= 0xc0) {
            cp = c & 31;
            count = 1;
        }
        for (unsigned int j = 0; j < count; ++j) {
            if (i == text.size())
                throw std::runtime_error("invalid UTF-8");
            cp = (cp << 6) | (static_cast<unsigned char>(text[i++]) & 63);
        }
        if (cp > 0xffff) {
            cp -= 0x10000;
            out.push_back(static_cast<char16_t>(0xd800 + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xdc00 + (cp & 1023)));
        } else
            out.push_back(static_cast<char16_t>(cp));
    }
    return out;
}
std::string canonical(const Object& v) {
    if (v.is_array()) {
        std::string s = "[";
        for (const auto& x : v.array_range()) {
            if (s.size() > 1)
                s += ",";
            s += canonical(x);
        }
        return s + "]";
    }
    if (v.is_object()) {
        std::string s = "{";
        std::vector<std::string> keys;
        for (const auto& m : v.object_range())
            keys.emplace_back(m.key());
        std::sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) {
            return utf16(a) < utf16(b);
        });
        for (const auto& key : keys) {
            if (s.size() > 1)
                s += ",";
            s += Object(key).to_string() + ":" + canonical(v.at(key));
        }
        return s + "}";
    }
    if (v.is_number()) {
        auto n = v.as<double>();
        if (!std::isfinite(n))
            throw std::runtime_error("nonfinite JSON");
        if (n == 0)
            return "0";
        char b[64];
        auto result = std::to_chars(b, b + 64, n);
        std::string text(b, result.ptr);
        auto e = text.find('e');
        if (e == std::string::npos)
            return text;
        int exponent = std::stoi(text.substr(e + 1));
        std::string mantissa = text.substr(0, e), sign;
        if (mantissa.front() == '-') {
            sign = "-";
            mantissa.erase(0, 1);
        }
        auto dot = mantissa.find('.');
        int position =
            dot == std::string::npos ? static_cast<int>(mantissa.size()) : static_cast<int>(dot);
        if (dot != std::string::npos)
            mantissa.erase(dot, 1);
        position += exponent;
        if (exponent >= -6 && exponent < 21) {
            if (position <= 0)
                return sign + "0." + std::string(static_cast<std::size_t>(-position), '0') +
                       mantissa;
            if (position >= static_cast<int>(mantissa.size()))
                return sign + mantissa +
                       std::string(static_cast<std::size_t>(position) - mantissa.size(), '0');
            mantissa.insert(static_cast<std::size_t>(position), ".");
            return sign + mantissa;
        }
        return text.substr(0, e) + "e" + (exponent >= 0 ? "+" : "") + std::to_string(exponent);
    }
    return v.to_string();
}
Session::Session(std::filesystem::path directory, Rules rules)
    : directory_(std::move(directory)), rules_(std::move(rules)),
      map_(Object::parse(R"({"next_id":1,"records":[]})")), snapshot_(nullptr) {}
std::string Session::state_bytes() const {
    return map_.to_string() + snapshot_.to_string();
}
std::string Session::snapshot_bytes() const {
    return snapshot_.to_string();
}
Object Session::apply(const Object& r) {
    try {
        const auto op = r.at("op").as<std::string>();
        if (op == "reconcile" || op == "restore")
            return reconcile(map_, r);
        if (op == "save_map" || op == "load_map")
            return persist(map_, r, directory_);
        if (op == "adapt_ecad")
            return adapt_ecad(r);
        if (op == "build_snapshot" || op == "edit_snapshot")
            return snapshot(snapshot_, r, rules_);
        if (op == "digest_raw" || op == "digest") {
            Object out;
            out["ok"] = true;
            std::string bytes;
            if (op == "digest_raw")
                bytes = r.at("raw").as<std::string>();
            else {
                Object a = Object::array();
                a.push_back(r.at("object_type"));
                a.push_back(r.at("version"));
                a.push_back(r.at("payload"));
                bytes = canonical(a);
                out["canonical"] = bytes;
            }
            out["sha256"] = digest(bytes);
            return out;
        }
        if (op == "serialize") {
            Object out = r;
            out["ok"] = true;
            if (r.contains("block_id")) {
                std::uint64_t last = 0;
                for (const auto& n : r.at("block_id").array_range()) {
                    if (!n.is_uint64() || n.as<std::uint64_t>() <= last)
                        return failure("INVALID_INPUT", "/", "block ids must increase numerically");
                    last = n.as<std::uint64_t>();
                }
            }
            if (r.contains("ids")) {
                std::vector<std::string> ids;
                for (const auto& id : r.at("ids").array_range())
                    ids.push_back(id.as<std::string>());
                std::sort(ids.begin(), ids.end());
                out["ids"] = Object::array();
                for (const auto& id : ids)
                    out["ids"].push_back(id);
            }
            return out;
        }
        if (op == "roundtrip") {
            Object out;
            out["ok"] = true;
            out["bits"] = Object::array();
            for (const auto& item : r.at("bits").array_range()) {
                auto text = item.as<std::string>();
                std::uint64_t bits = 0;
                auto parsed = std::from_chars(text.data(), text.data() + text.size(), bits, 16);
                if (text.size() != 16 || parsed.ec != std::errc{})
                    return failure("INVALID_INPUT", "/bits", "invalid binary64 encoding");
                auto value = std::bit_cast<double>(bits);
                if (!std::isfinite(value))
                    return failure("INVALID_INPUT", "/bits", "nonfinite binary64");
                char buffer[64];
                auto end = std::to_chars(buffer, buffer + 64, value).ptr;
                // General text round trip, including negative zero and subnormals.
                double restored = 0;
                auto decoded = std::from_chars(buffer, end, restored);
                if (decoded.ec != std::errc{})
                    return failure("INVALID_INPUT", "/bits", "binary64 roundtrip failed");
                std::ostringstream hex;
                hex << std::hex << std::setfill('0') << std::setw(16)
                    << std::bit_cast<std::uint64_t>(restored);
                out["bits"].push_back(hex.str());
            }
            return out;
        }
        if (op == "production_request" || op == "collect_evidence") {
            if (r.contains("lock") && !r.at("lock").is_null() &&
                digest(r.at("lock").at("bytes").as<std::string>()) !=
                    r.at("lock").at("digest").as<std::string>())
                return failure("INTEGRITY_FAILED", "/", "lock digest mismatch");
            if (op == "production_request" && !r.contains("lock_status"))
                return failure("UNSUPPORTED", "/", "signed method lock unavailable");
            Object out, e;
            out["ok"] = true;
            out["eligible"] = false;
            e["status"] = r.contains("lock_status") ? r.at("lock_status") : Object("UNVERIFIED");
            e["owner"] = "Zhiwei";
            e["source"] = "I25@3.2 checker-lock";
            if (op == "collect_evidence")
                e["missing"] =
                    Object::parse(R"(["B=0","original-boundary","adjacent-representable"])");
            out["evidence"] = Object::array();
            out["evidence"].push_back(e);
            return out;
        }
        return failure("UNSUPPORTED", "/", "unknown operation");
    } catch (const std::exception& e) {
        return failure("INVALID_INPUT", "/", e.what());
    }
}
} // namespace chipcae::screen_sources::v1

#ifdef SCREEN_SOURCES_HAVE_N1
#include <power_rules.hpp>
namespace chipcae::screen_sources::v1 {
Rules linked_power_rules() {
    return [](std::string_view request) { return chipcae::screen::power_rules_v1(request); };
}
} // namespace chipcae::screen_sources::v1
#endif
