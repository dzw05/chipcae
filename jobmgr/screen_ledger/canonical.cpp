#include "canonical.hpp"

#include "chipcae/jobmgr/local_paths.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <vector>
namespace chipcae::screen {
namespace {
std::u16string utf16(std::string_view s) {
    std::u16string out;
    for (std::size_t i = 0; i < s.size();) {
        auto c = static_cast<unsigned char>(s[i++]);
        std::uint32_t cp = c;
        unsigned n = 0;
        if (c >= 0xf0) {
            cp = c & 7;
            n = 3;
        } else if (c >= 0xe0) {
            cp = c & 15;
            n = 2;
        } else if (c >= 0xc0) {
            cp = c & 31;
            n = 1;
        }
        while (n-- > 0)
            cp = (cp << 6) | (static_cast<unsigned char>(s.at(i++)) & 63);
        if (cp > 0xffff) {
            cp -= 0x10000;
            out.push_back(static_cast<char16_t>(0xd800 + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xdc00 + (cp & 1023)));
        } else
            out.push_back(static_cast<char16_t>(cp));
    }
    return out;
}
std::string number(double v) {
    if (!std::isfinite(v))
        throw Rejection("INPUT_INVALID", "envelope", "", "", "nonfinite number");
    if (v == 0)
        return "0";
    char b[64];
    const auto r = std::to_chars(b, b + sizeof b, v);
    std::string s(b, r.ptr);
    const auto e = s.find('e');
    if (e == std::string::npos)
        return s;
    const int exponent = std::stoi(s.substr(e + 1));
    std::string mantissa = s.substr(0, e);
    const bool negative = mantissa.front() == '-';
    if (negative)
        mantissa.erase(0, 1);
    const auto dot = mantissa.find('.');
    int point =
        dot == std::string::npos ? static_cast<int>(mantissa.size()) : static_cast<int>(dot);
    if (dot != std::string::npos)
        mantissa.erase(dot, 1);
    point += exponent;
    if (exponent >= -6 && exponent < 21) {
        if (point <= 0)
            s = "0." + std::string(static_cast<std::size_t>(-point), '0') + mantissa;
        else if (point >= static_cast<int>(mantissa.size()))
            s = mantissa + std::string(static_cast<std::size_t>(point) - mantissa.size(), '0');
        else {
            s = mantissa;
            s.insert(static_cast<std::size_t>(point), ".");
        }
        return negative ? "-" + s : s;
    }
    return s.substr(0, e) + "e" + (exponent >= 0 ? "+" : "-") + std::to_string(std::abs(exponent));
}
void sort_ids(Json& v, const char* name, const char* id) {
    if (!v.contains(name))
        return;
    auto& a = v[name];
    if (!a.is_array())
        throw Rejection("INPUT_INVALID", "case", "", "/" + std::string(name), "expected list");
    std::sort(a.array_range().begin(), a.array_range().end(), [&](const Json& x, const Json& y) {
        return text(x, id) < text(y, id);
    });
    std::string last;
    bool first = true;
    for (const auto& x : a.array_range()) {
        const auto key = text(x, id);
        if (key.empty() || (!first && key == last))
            throw Rejection("INPUT_INVALID",
                            "case",
                            key,
                            "/" + std::string(name),
                            "duplicate or empty stable ID");
        last = key;
        first = false;
    }
}
} // namespace
std::string canonical(const Json& v) {
    if (v.is_object()) {
        std::vector<std::string> keys;
        for (const auto& p : v.object_range())
            keys.emplace_back(p.key());
        std::sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) {
            return utf16(a) < utf16(b);
        });
        std::string s = "{";
        bool first = true;
        for (const auto& k : keys) {
            if (!first)
                s += ',';
            first = false;
            s += Json(k).to_string() + ":" + canonical(v.at(k));
        }
        return s + "}";
    }
    if (v.is_array()) {
        std::string s = "[";
        bool first = true;
        for (const auto& x : v.array_range()) {
            if (!first)
                s += ',';
            first = false;
            s += canonical(x);
        }
        return s + "]";
    }
    if (v.is_number())
        return number(v.as<double>());
    return v.to_string();
}
std::string digest(std::string_view type, const Json& payload) {
    Json a = Json::array();
    a.push_back(type);
    a.push_back("screen-c14n/1");
    a.push_back(payload);
    return jobmgr::sha256_hex(canonical(a));
}
Json canonical_case(Json c) {
    sort_ids(c, "materials", "material_id");
    sort_ids(c, "dies", "die_id");
    if (c.contains("dies"))
        for (auto& d : c["dies"].array_range())
            sort_ids(d, "spots", "spot_id");
    if (c.contains("material_blocks")) {
        auto& blocks = c["material_blocks"];
        if (!blocks.is_array())
            throw Rejection("INPUT_INVALID", "case", "", "/material_blocks", "expected list");
        std::sort(blocks.array_range().begin(),
                  blocks.array_range().end(),
                  [](const Json& a, const Json& b) {
                      return a.at("block_id").as<std::uint64_t>() <
                             b.at("block_id").as<std::uint64_t>();
                  });
        std::uint64_t last = 0;
        for (const auto& block : blocks.array_range()) {
            const auto id = block.at("block_id").as<std::uint64_t>();
            if (id == 0 || id <= last || id > 9007199254740991ULL)
                throw Rejection("INPUT_INVALID",
                                "case",
                                "",
                                "/material_blocks",
                                "duplicate or unsafe block ID");
            last = id;
        }
    }
    if (c.contains("metrics"))
        std::sort(
            c["metrics"].array_range().begin(),
            c["metrics"].array_range().end(),
            [](const Json& a, const Json& b) { return a.as<std::string>() < b.as<std::string>(); });
    return c;
}
Json canonical_command(Json value) {
    if (value.contains("case")) {
        // Comparison precedes semantic rejection: malformed content must still
        // conflict with an already bound request rather than bypass identity.
        try {
            value["case"] = canonical_case(value.at("case"));
        } catch (const Rejection&) {
        }
    }
    if (value.contains("probes") && value.at("probes").is_array()) {
        auto& points = value["probes"];
        std::sort(points.array_range().begin(),
                  points.array_range().end(),
                  [](const Json& a, const Json& b) { return canonical(a) < canonical(b); });
        auto last = std::unique(points.array_range().begin(), points.array_range().end());
        points.erase(last, points.array_range().end());
    }
    return value;
}
void check_native_size(std::uint64_t bytes) {
    if (bytes > 512ULL * 1024 * 1024)
        throw Rejection("INPUT_INVALID",
                        "file",
                        "input.native",
                        "/input.native",
                        "native input exceeds 512 MiB");
}
std::string native_entry_bytes(const Json& command) {
    const auto& entry = command.at("input.native");
    if (!entry.is_object() || entry.size() != 2 || text(entry, "encoding") != "hex" ||
        !entry.contains("bytes") || !entry.at("bytes").is_string())
        throw Rejection("INPUT_INVALID",
                        "file",
                        "input.native",
                        "/input.native",
                        "expected encoding hex and bytes string");
    const auto hex = entry.at("bytes").as<std::string_view>();
    check_native_size(hex.size() / 2);
    if (hex.size() % 2 || hex.find_first_not_of("0123456789abcdef") != std::string_view::npos)
        throw Rejection("INPUT_INVALID",
                        "file",
                        "input.native",
                        "/input.native/bytes",
                        "expected lowercase hex pairs");
    std::string raw;
    raw.reserve(hex.size() / 2);
    const std::string_view digits = "0123456789abcdef";
    for (std::size_t i = 0; i < hex.size(); i += 2)
        raw += static_cast<char>((digits.find(hex[i]) << 4) | digits.find(hex[i + 1]));
    return raw;
}
Json submission_identity(const Json& command) {
    Json files = Json::array();
    if (command.contains("input.native")) {
        Json entry = Json::object();
        entry["name"] = "input.native";
        entry["sha256"] = jobmgr::sha256_hex(native_entry_bytes(command));
        files.push_back(entry);
    }
    return input_identity(command.at("case"), files);
}
Json input_identity(Json c, Json files) {
    c = canonical_case(std::move(c));
    Json payload = Json::object();
    payload["case"] = c;
    payload["files"] = std::move(files);
    Json r = Json::object();
    r["input_hash"] = digest("input", payload);
    c.erase("metrics");
    c.erase("material_evidence");
    if (c.contains("dies"))
        for (auto& d : c["dies"].array_range())
            d.erase("display_name");
    r["physics_hash"] = digest("physics", c);
    return r;
}
Json hashes(std::string_view raw, Json snapshot, Json command) {
    auto r = input_identity(parse_strict(raw));
    r["source_hash"] = jobmgr::sha256_hex(raw);
    r["selection_mesh_sig"] = digest("selection-mesh", snapshot["selection"]);
    r["preview_sha256"] = digest("preview", snapshot);
    command.erase("case");
    command["preview_sha256"] = r["preview_sha256"];
    r["command_hash"] = digest("command", command);
    return r;
}
Json ordering(std::uint64_t nx, std::uint64_t ny, std::uint64_t nz, const Json& value) {
    if (nx == 0 || ny == 0 || nz == 0 || nx > 1000000 / ny || nx * ny > 1000000 / nz)
        throw Rejection("INPUT_INVALID", "mesh", "", "", "invalid or overflowing mesh dimensions");
    Json r = Json::object();
    r["v3_indices"] = Json::array();
    r["prototype_indices"] = Json::array();
    for (std::uint64_t j = 0; j < ny; ++j)
        for (std::uint64_t i = 0; i < nx; ++i)
            for (std::uint64_t k = 0; k < nz; ++k) {
                r["v3_indices"].push_back((j * nx + i) * nz + k);
                r["prototype_indices"].push_back((i * ny + j) * nz + k);
            }
    const auto c = canonical_case(value);
    r["die_ids"] = Json::array();
    for (const auto& d : c.at("dies").array_range()) {
        const auto id = text(d, "die_id");
        r["die_ids"].push_back(id);
        r[id + "_power_W"] = d.at("power_W");
        r[id + "_spots"] = d.at("spots");
    }
    r["probes"] = Json::array();
    return r;
}
Json numeric_gate(std::string_view gate, const Json& values) {
    Json r = Json::object();
    r["eligible"] = false;
    if (gate == "unresolved-engineering-threshold") {
        r["verdict"] = "UNVERIFIED";
        r["source"] = "I25@3.2 final signoff";
        r["reason"] = "threshold has no independently signed ruling";
        return r;
    }
    const double threshold = gate == "residual" ? 3e-10 : gate == "cell" ? 1e-8 : 1e-9;
    r["verdicts"] = Json::array();
    bool pass = true;
    for (const auto& x : values.array_range()) {
        const auto str = x.as<std::string>();
        char* end = nullptr;
        const double v = std::strtod(str.c_str(), &end);
        const bool ok = end == str.c_str() + str.size() && std::isfinite(v) &&
                        (gate == "residual" ? std::abs(v) <= threshold : std::abs(v) < threshold);
        r["verdicts"].push_back(ok ? "PASS" : "FAIL");
        pass = pass && ok;
    }
    r["verdict"] = pass ? "PASS" : "FAIL";
    return r;
}
} // namespace chipcae::screen
