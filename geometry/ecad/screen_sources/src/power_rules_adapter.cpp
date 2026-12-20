#include <algorithm>
#include <charconv>
#include <chipcae/screen_sources/v1.hpp>
#include <cmath>
#include <vector>
namespace chipcae::screen_sources::v1 {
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
        for (const auto& m : v.object_range()) {
            if (s.size() > 1)
                s += ",";
            s += Object(m.key()).to_string() + ":" + canonical(m.value());
        }
        return s + "}";
    }
    if (v.is_double()) {
        auto n = v.as<double>();
        if (!std::isfinite(n))
            throw std::runtime_error("nonfinite JSON");
        if (n == 0)
            return "0";
        char b[64];
        auto result = std::to_chars(b, b + 64, n);
        return std::string(b, result.ptr);
    }
    return v.to_string();
}
Session::Session(std::filesystem::path directory, Rules rules)
    : directory_(std::move(directory)), rules_(std::move(rules)),
      map_(Object::parse(R"({"next_id":1,"records":[]})")), snapshot_(nullptr) {}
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
            out["bits"] = r.at("bits");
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
