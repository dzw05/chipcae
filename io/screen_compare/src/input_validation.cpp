#include "../internal/result_source.hpp"

#include <charconv>
#include <chipcae/io/file_sha256.hpp>
#include <cmath>
#include <set>
namespace chipcae::screen_compare::internal {
[[noreturn]] void fail(std::string c, std::string p, std::string r) {
    throw Diagnostic(std::move(c), std::move(p), std::move(r));
}
namespace {
std::string escape(std::string s) {
    std::string r;
    for (char c : s)
        r += c == '~' ? "~0" : c == '/' ? "~1" : std::string(1, c);
    return r;
}
class Parser {
    std::string_view s;
    std::size_t at = 0;
    void ws() {
        while (at < s.size() && (s[at] == ' ' || s[at] == '\n' || s[at] == '\r' || s[at] == '\t'))
            ++at;
    }
    bool take(char c) {
        ws();
        if (at < s.size() && s[at] == c) {
            ++at;
            return true;
        }
        return false;
    }
    Value scalar(const std::string& p) {
        ws();
        auto start = at;
        if (at < s.size() && s[at] == '"') {
            ++at;
            while (at < s.size()) {
                char c = s[at++];
                if (c == '"')
                    break;
                if (c == '\\' && at < s.size())
                    ++at;
            }
        } else
            while (at < s.size() && s[at] != ',' && s[at] != ']' && s[at] != '}' && s[at] != ' ' &&
                   s[at] != '\n' && s[at] != '\r' && s[at] != '\t')
                ++at;
        try {
            auto token = s.substr(start, at - start);
            auto v = Json::parse(token).value;
            // jsoncons preserves out-of-range decimals as tagged strings.
            // Do not allow conversion to silently substitute a zero.
            if (v.is_number() && v.is_string()) {
                double d;
                auto end = token.data() + token.size();
                auto result = std::from_chars(token.data(), end, d);
                if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(d))
                    fail("INPUT_INVALID", p, "invalid JSON token or overflow");
                return d;
            }
            if (v.is_number() && !std::isfinite(v.as<double>()))
                fail("INPUT_INVALID", p, "invalid JSON token or overflow");
            return v;
        } catch (const jsoncons::json_exception&) {
            fail("INPUT_INVALID", p, "invalid JSON token or overflow");
        }
    }
    Value value(const std::string& p, unsigned depth) {
        if (depth > 128)
            fail("INPUT_INVALID", p, "nesting limit exceeded");
        if (take('{')) {
            Value v;
            if (take('}'))
                return v;
            do {
                auto k = scalar(p);
                if (!k.is_string())
                    fail("INPUT_INVALID", p, "object key must be a string");
                auto name = k.as<std::string>();
                auto child = p + "/" + escape(name);
                if (v.contains(name))
                    fail("INPUT_INVALID", child, "duplicate JSON key");
                if (!take(':'))
                    fail("INPUT_INVALID", child, "missing colon");
                v[name] = value(child, depth + 1);
            } while (take(','));
            if (!take('}'))
                fail("INPUT_INVALID", p, "missing closing object");
            return v;
        }
        if (take('[')) {
            Value v = array();
            if (take(']'))
                return v;
            do {
                v.push_back(value(p + "/" + std::to_string(v.size()), depth + 1));
            } while (take(','));
            if (!take(']'))
                fail("INPUT_INVALID", p, "missing closing array");
            return v;
        }
        return scalar(p);
    }

public:
    explicit Parser(std::string_view raw) : s(raw) {}
    Value run() {
        auto v = value("", 0);
        ws();
        if (at != s.size())
            fail("INPUT_INVALID", "", "trailing input");
        return v;
    }
};
} // namespace
Value parse(std::string_view raw) {
    if (raw.empty() || raw.size() > 32 * 1024 * 1024)
        fail("INPUT_INVALID", "", "empty or oversized input");
    return Parser(raw).run();
}
void keys(const Value& v,
          std::initializer_list<std::string_view> names,
          std::string p,
          bool required) {
    if (!v.is_object())
        fail("INPUT_INVALID", p, "object required");
    for (auto it = v.object_range().begin(); it != v.object_range().end(); ++it) {
        if (std::find(names.begin(), names.end(), it->key()) == names.end())
            fail("INPUT_INVALID", p + "/" + escape(it->key()), "unknown field");
    }
    if (required)
        for (auto k : names)
            if (!v.contains(k))
                fail("INPUT_INVALID", p + "/" + std::string(k), "required field absent");
}
void text(const Value& v, std::string p) {
    if (!v.is_string() || v.as_string_view().empty())
        fail("INPUT_INVALID", p, "nonempty string required");
}
void number(const Value& v, std::string p) {
    if (!v.is_number() || !std::isfinite(v.as<double>()))
        fail("INPUT_INVALID", p, "finite number required");
}
void unique(const Value& a, std::string_view key, std::string p) {
    if (!a.is_array())
        fail("INPUT_INVALID", p, "array required");
    std::set<std::string> seen;
    for (std::size_t i = 0; i < a.size(); ++i) {
        auto q = p + "/" + std::to_string(i) + "/" + std::string(key);
        if (!a[i].contains(key))
            fail("INPUT_INVALID", q, "identity absent");
        text(a[i][key], q);
        if (!seen.insert(a[i][key].as<std::string>()).second)
            fail("INPUT_INVALID", q, "duplicate identity");
    }
}
void method(const Value& v, std::string p) {
    text(v, p);
    if (v != "cc_struct_tpfa/1" && v != "fvm_hmm_face/1")
        fail("UNSUPPORTED", p, "unknown method");
}
void hash_text(const Value& v, std::string p) {
    text(v, p);
    auto str = v.as_string_view();
    if (str.size() != 64 || str.find_first_not_of("0123456789abcdef") != std::string_view::npos)
        fail("INPUT_INVALID", p, "lowercase SHA-256 required");
}
void read_method(const Value& v, const std::string& p) {
    text(v, p);
    if (v != "cv-cell/1" && v != "fe-side/1")
        fail("UNSUPPORTED", p, "unknown recovery method");
}
void validate_result(const Value& v) {
    if (!v.is_object())
        fail("INPUT_INVALID", "", "result object required");
    if (v.contains("schema") && v["schema"] != "screen/1")
        fail("UNSUPPORTED", "/schema", "unknown schema");
    const std::initializer_list<std::string_view> fields = {"result_id",
                                                            "design_id",
                                                            "method",
                                                            "native_mesh_sig",
                                                            "read_method",
                                                            "temperature_reference",
                                                            "dies",
                                                            "probes",
                                                            "files"};
    for (auto field : fields)
        if (!v.contains(field))
            fail("INPUT_INVALID", "/" + std::string(field), "required field absent");
    for (const auto& member : v.object_range())
        if (member.key() != "schema" &&
            std::find(fields.begin(), fields.end(), member.key()) == fields.end())
            fail("INPUT_INVALID", "/" + escape(member.key()), "unknown field");
    for (auto k : {"result_id", "design_id", "native_mesh_sig", "read_method"})
        text(v[k], "/" + std::string(k));
    method(v["method"], "/method");
    read_method(v["read_method"], "/read_method");
    hash_text(v["native_mesh_sig"], "/native_mesh_sig");
    if (v["temperature_reference"].is_null())
        fail(
            "REFERENCE_MISSING", "/temperature_reference", "absolute temperature reference absent");
    keys(v["temperature_reference"], {"kind", "ambient_C"}, "/temperature_reference");
    if (v["temperature_reference"]["kind"] != "absolute_C")
        fail("REFERENCE_MISSING", "/temperature_reference", "unsupported temperature reference");
    number(v["temperature_reference"]["ambient_C"], "/temperature_reference/ambient_C");
    unique(v["dies"], "die_id", "/dies");
    double total = 0;
    for (std::size_t i = 0; i < v["dies"].size(); ++i) {
        const auto& d = v["dies"][i];
        auto p = "/dies/" + std::to_string(i);
        keys(d,
             {"die_id",
              "native_region_id",
              "peak_C",
              "peak_xyz_um",
              "power_W",
              "volume_m3",
              "material_side",
              "read_method",
              "candidates"},
             p);
        for (auto k : {"peak_C", "power_W", "volume_m3"})
            number(d[k], p + "/" + k);
        if (d["volume_m3"].as<double>() <= 0)
            fail("INPUT_INVALID", p + "/volume_m3", "positive volume required");
        if (d["power_W"].as<double>() < 0)
            fail("INPUT_INVALID", p + "/power_W", "negative power");
        total += d["power_W"].as<double>();
        if (!std::isfinite(total))
            fail("INPUT_INVALID", "/dies", "power overflow");
        for (auto k : {"native_region_id", "material_side", "read_method"})
            text(d[k], p + "/" + k);
        read_method(d["read_method"], p + "/read_method");
        if (!d["peak_xyz_um"].is_array() || d["peak_xyz_um"].size() != 3)
            fail("INPUT_INVALID", p + "/peak_xyz_um", "three coordinates required");
        for (auto& x : d["peak_xyz_um"].array_range())
            number(x, p + "/peak_xyz_um");
        if (!d["candidates"].is_array())
            fail("INPUT_INVALID", p + "/candidates", "array required");
    }
    for (std::size_t i = 0; i < v["dies"].size(); ++i) {
        const auto& candidates = v["dies"][i]["candidates"];
        for (std::size_t j = 0; j < candidates.size(); ++j) {
            auto p = "/dies/" + std::to_string(i) + "/candidates/" + std::to_string(j);
            const auto& c = candidates[j];
            keys(c, {"temperature_C", "xyz_um", "material_side", "support_key"}, p);
            number(c["temperature_C"], p + "/temperature_C");
            for (auto k : {"material_side", "support_key"})
                text(c[k], p + "/" + k);
            if (!c["xyz_um"].is_array() || c["xyz_um"].size() != 3)
                fail("INPUT_INVALID", p + "/xyz_um", "three coordinates required");
            for (auto& x : c["xyz_um"].array_range())
                number(x, p + "/xyz_um");
        }
    }
    if (v["dies"].empty() || total == 0)
        fail("INPUT_INVALID", "/dies", "empty or all-zero package");
    unique(v["files"], "name", "/files");
    if (!v["probes"].is_array())
        fail("INPUT_INVALID", "/probes", "array required");
}
Json SyntheticSource::resolve(std::string_view id, std::string_view side) const {
    auto prefix = "/" + std::string(side);
    const auto& results = source_.value.at("results");
    if (!results.contains(id))
        fail("RESULT_UNAVAILABLE", prefix, "published result unavailable");
    const auto& obj = results.at(id);
    keys(obj, {"binding", "raw", "payload", "result_hash"}, prefix);
    keys(obj.at("binding"),
         {"result_id", "design_id", "method", "native_mesh_sig", "read_method"},
         prefix);
    text(obj.at("raw"), prefix + "/raw");
    auto raw = obj.at("raw").as_string_view();
    if (raw.size() > 1024 * 1024)
        fail("INPUT_INVALID", "", "synthetic result view exceeds 1 MiB limit");
    if (digest(raw) != obj.at("result_hash").as<std::string>())
        fail("INTEGRITY_FAILED", prefix + "/result_hash", "original result hash mismatch");
    auto v = parse(raw);
    validate_result(v);
    if (v != obj.at("payload"))
        fail("INTEGRITY_FAILED", prefix, "raw result and view disagree");
    for (auto k : {"result_id", "design_id", "method", "native_mesh_sig", "read_method"})
        if (v[k] != obj.at("binding").at(k))
            fail("INTEGRITY_FAILED", prefix + "/" + k, "immutable binding mismatch");
    if (v["result_id"] != id)
        fail("INTEGRITY_FAILED", prefix + "/result_id", "index identity mismatch");
    for (std::size_t i = 0; i < v["files"].size(); ++i) {
        auto& f = v["files"][i];
        auto p = "/files/" + std::to_string(i);
        keys(f, {"name", "path", "bytes", "sha256"}, p);
        text(f.at("path"), p + "/path");
        hash_text(f.at("sha256"), p + "/sha256");
        if (!f.at("bytes").is_uint64())
            fail("INPUT_INVALID", p + "/bytes", "unsigned integer required");
        auto rel = std::filesystem::path(f.at("path").as<std::string>());
        if (rel.is_absolute() || rel.string().find('\0') != std::string::npos ||
            std::find(rel.begin(), rel.end(), "..") != rel.end())
            fail("INPUT_INVALID", p + "/path", "relative attachment required");
        auto path = workspace_;
        for (const auto& component : rel) {
            path /= component;
            if (std::filesystem::is_symlink(path))
                fail("INTEGRITY_FAILED", p + "/path", "attachment may not follow symbolic links");
        }
        if (!std::filesystem::is_regular_file(path))
            fail("INTEGRITY_FAILED", p + "/path", "attachment unavailable");
        auto h = io::file_sha256(path);
        if (!h || h->hex != f["sha256"].as<std::string>() ||
            h->bytes != f["bytes"].as<std::uint64_t>())
            fail("INTEGRITY_FAILED", p + "/sha256", "attachment binding mismatch");
    }
    return v;
}
} // namespace chipcae::screen_compare::internal
