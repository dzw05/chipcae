#include "../internal/types.hpp"

#include <set>
namespace chipcae::screen_compare::internal {
Json audit_reuse(const Json& req) {
    const auto& l = req.at("left");
    const auto& r = req.at("right");
    std::set<std::string> changes;
    for (auto it = l.begin(); it != l.end(); ++it)
        if (!r.contains(it.key()) || it.value() != r[it.key()])
            changes.insert(it.key());
    for (auto it = r.begin(); it != r.end(); ++it)
        if (!l.contains(it.key()))
            changes.insert(it.key());
    const std::set<std::string> all = {
        "M", "L", "K", "b", "RHS", "recovery", "metrics", "evidence"};
    std::set<std::string> invalid;
    for (const auto& change : changes) {
        if (change == "power")
            invalid.insert({"RHS", "recovery", "metrics", "evidence"});
        else if (change == "fixed_temperature")
            invalid.insert({"b", "RHS", "recovery", "metrics", "evidence"});
        else if (change == "convection")
            invalid.insert({"K", "RHS", "recovery", "metrics", "evidence"});
        else
            invalid.insert(all.begin(), all.end());
    }
    Json audit = Json::object();
    for (const auto& id : all) {
        Json a = {{"predicted", invalid.contains(id) ? "invalidate" : "retain"},
                  {"actual", "unknown"},
                  {"hit", false},
                  {"source", nullptr},
                  {"changed_dependencies", changes}};
        for (const auto& record : req.at("actual_records")) {
            if (record.at("object_id") != id || !record.contains("evidence_ref") ||
                !req.contains("records"))
                continue;
            auto ref = record.at("evidence_ref").get<std::string>();
            if (!req["records"].contains(ref))
                continue;
            const auto& evidence = req["records"][ref];
            if (evidence.value("object_id", "") != id ||
                !record.contains("dependency_fingerprint") ||
                !evidence.contains("dependency_fingerprint"))
                continue;
            if (evidence["dependency_fingerprint"] != record["dependency_fingerprint"] ||
                evidence.value("source_result_id", Json(nullptr)) != record.at("source") ||
                evidence.at("action") != record.at("action"))
                continue;
            a["actual"] = record["action"];
            a["source"] = record["source"];
            a["hit"] = !invalid.contains(id) && record["action"] == "reuse" && r.contains(id) &&
                       r[id] == record["dependency_fingerprint"];
        }
        audit[id] = a;
    }
    return {{"audit", audit}, {"full_die_search_required", !changes.empty()}};
}
} // namespace chipcae::screen_compare::internal
