#include "../internal/types.hpp"

#include <set>
namespace chipcae::screen_compare::internal {
Value audit_reuse(const Value& req) {
    const auto& l = req.at("left");
    const auto& r = req.at("right");
    if (!l.is_object() || !r.is_object())
        fail("INPUT_INVALID", "", "dependency snapshots must be objects");
    unique(req.at("actual_records"), "object_id", "/actual_records");
    const auto present = [](const Value& record, std::string_view key) {
        return record.is_object() && record.contains(key) && record.at(key).is_string() &&
               !record.at(key).as_string_view().empty();
    };
    std::set<std::string> changes;
    for (auto it = l.object_range().begin(); it != l.object_range().end(); ++it)
        if (!r.contains(it->key()) || it->value() != r[it->key()])
            changes.insert(it->key());
    for (auto it = r.object_range().begin(); it != r.object_range().end(); ++it)
        if (!l.contains(it->key()))
            changes.insert(it->key());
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
    Value audit = Value{};
    for (const auto& id : all) {
        Value a = object({{"predicted", invalid.contains(id) ? "invalidate" : "retain"},
                          {"actual", "unknown"},
                          {"hit", false},
                          {"source", null_type{}},
                          {"changed_dependencies", changes}});
        for (const auto& record : req.at("actual_records").array_range()) {
            if (record.at("object_id") != id || !present(record, "evidence_ref") ||
                !present(record, "dependency_fingerprint") || !present(record, "source") ||
                !present(record, "action") ||
                (record["action"] != "reuse" && record["action"] != "rebuild") ||
                !req.contains("records"))
                continue;
            auto ref = record.at("evidence_ref").as<std::string>();
            if (!req["records"].contains(ref))
                continue;
            const auto& evidence = req["records"][ref];
            if (evidence.get_value_or<std::string>("object_id", "") != id ||
                !present(evidence, "dependency_fingerprint") ||
                !present(evidence, "source_result_id") || !present(evidence, "action"))
                continue;
            if (evidence["dependency_fingerprint"] != record["dependency_fingerprint"] ||
                evidence.get_value_or<Value>("source_result_id", Value::null()) !=
                    record.at("source") ||
                evidence.at("action") != record.at("action"))
                continue;
            a["actual"] = record["action"];
            a["source"] = record["source"];
            a["hit"] = !invalid.contains(id) && record["action"] == "reuse" && r.contains(id) &&
                       r[id] == record["dependency_fingerprint"];
        }
        audit[id] = a;
    }
    return object({{"audit", audit}, {"full_die_search_required", !changes.empty()}});
}
} // namespace chipcae::screen_compare::internal
