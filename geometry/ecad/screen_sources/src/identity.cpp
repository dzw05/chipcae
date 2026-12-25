#include <array>
#include <chipcae/screen_sources/v1.hpp>
#include <limits>
#include <map>
#include <set>
namespace chipcae::screen_sources::v1 {
Object failure(std::string code, std::string field, std::string reason) {
    Object e;
    e["code"] = code;
    e["field"] = field;
    e["reason"] = reason;
    e["affected_object"] = "screen_sources";
    e["next_action"] = "correct input or provide verified evidence";
    e["scope"] = "adapter";
    Object r;
    r["ok"] = false;
    r["state_unchanged"] = true;
    r["eligible"] = false;
    r["errors"] = Object::array();
    r["errors"].push_back(e);
    return r;
}
using SourceKey = std::array<std::string, 4>;
static SourceKey key(const Object& c) {
    return {c.at("project_id").as<std::string>(),
            c.at("namespace").as<std::string>(),
            c.at("source_id").as<std::string>(),
            c.at("object_type").as<std::string>()};
}
Object reconcile(Object& map, const Object& r) {
    auto next = map;
    auto records = next.at("records");
    if (r.at("op") == "restore") {
        if (!r.contains("evidence") || !r.at("evidence").contains("deleted_source") ||
            r.at("evidence").at("deleted_source") != r.at("source"))
            return failure("IDENTITY_AMBIGUOUS", "/", "explicit deleted-source evidence required");
        const auto k = key(r.at("source"));
        for (auto& rec : records.array_range())
            if (key(rec.at("source")) == k && !rec.at("active").as<bool>()) {
                rec["active"] = true;
                next["records"] = records;
                map = next;
                Object out;
                out["ok"] = true;
                out["die_id"] = rec.at("id");
                return out;
            }
        return failure("IDENTITY_AMBIGUOUS", "/", "deleted source not found");
    }
    std::map<SourceKey, Object> candidates;
    std::set<std::string> engineering;
    std::size_t i = 0;
    for (auto c : r.at("candidates").array_range()) {
        if (c.at("source_id").is_null()) {
            bool found = false;
            if (r.contains("explicit_matches"))
                for (const auto& m : r.at("explicit_matches").array_range()) {
                    if (m.at("candidate").as<std::size_t>() != i || !m.contains("evidence") ||
                        m.at("evidence").size() != 4)
                        continue;
                    auto p = m.at("previous_source");
                    bool same = true;
                    for (auto f : {"project_id", "namespace", "layer_id", "material_id", "rect_um"})
                        same = same && c.at(f) == p.at(f);
                    if (same) {
                        c["source_id"] = p.at("source_id");
                        found = true;
                    }
                }
            if (!found)
                return failure(
                    "IDENTITY_AMBIGUOUS", "/", "name does not establish unique provenance");
        }
        if (!c.at("source_id").is_string() || c.at("source_id").as<std::string>().empty())
            return failure("INVALID_INPUT",
                           "/candidates/" + std::to_string(i) + "/source_id",
                           "nonempty source required");
        for (auto f : {"project_id", "namespace", "object_type"})
            if (!c.at(f).is_string() || c.at(f).as<std::string>().empty())
                return failure("INVALID_INPUT", "/", "invalid source key");
        if (c.at("object_type") != "die" && c.at("object_type") != "spot")
            return failure("INVALID_INPUT", "/", "unknown object type");
        auto k = key(c);
        if (c.contains("die_id") && !engineering.insert(c.at("die_id").as<std::string>()).second &&
            !candidates.contains(k))
            return failure("CONFLICT", "/", "duplicate engineering id");
        if (candidates.contains(k) && candidates.at(k) != c)
            return failure("CONFLICT", "/", "conflicting source evidence");
        candidates[k] = c;
        ++i;
    }
    std::uint64_t counter = r.contains("next_id") ? r.at("next_id").as<std::uint64_t>()
                                                  : next.at("next_id").as<std::uint64_t>();
    Object identity;
    Object ids = Object::array();
    for (const auto& [k, c] : candidates) {
        std::string id;
        for (auto& rec : records.array_range())
            if (key(rec.at("source")) == k && rec.at("active").as<bool>()) {
                auto p = rec.at("source");
                for (auto f : {"layer_id", "material_id", "parent"})
                    if (p.contains(f) != c.contains(f) || (p.contains(f) && p.at(f) != c.at(f)))
                        return failure("CONFLICT", "/", "source ownership changed");
                id = rec.at("id").as<std::string>();
                rec["source"] = c;
            }
        if (id.empty()) {
            if (counter == std::numeric_limits<std::uint64_t>::max())
                return failure("OVERFLOW", "/", "identity counter exhausted");
            id = "die-" + std::to_string(counter++);
            Object rec;
            rec["source"] = c;
            rec["id"] = id;
            rec["active"] = true;
            records.push_back(rec);
        }
        identity[c.at("source_id").as<std::string>()] = id;
        ids.push_back(id);
    }
    for (auto& rec : records.array_range())
        if (!candidates.contains(key(rec.at("source"))))
            rec["active"] = false;
    next["next_id"] = counter;
    next["records"] = records;
    map = next;
    Object out;
    out["ok"] = true;
    out["identity"] = identity;
    out["ids"] = ids;
    return out;
}
} // namespace chipcae::screen_sources::v1
