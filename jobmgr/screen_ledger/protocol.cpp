#include "protocol.hpp"

#include <jsoncons/json_cursor.hpp>
#include <map>
#include <set>
#include <vector>
namespace chipcae::screen {
Rejection::Rejection(std::string c, std::string k, std::string i, std::string f, std::string r)
    : std::runtime_error(std::move(r)), code(std::move(c)), kind(std::move(k)), id(std::move(i)),
      field(std::move(f)) {}
std::string text(const Json& j, std::string_view key, std::string fallback) {
    return j.is_object() && j.contains(key) && j.at(key).is_string() ? j.at(key).as<std::string>()
                                                                     : fallback;
}
Json parse_strict(std::string_view bytes) {
    try {
        const std::string owned(bytes);
        jsoncons::json_string_cursor cursor{owned};
        std::vector<std::set<std::string>> keys;
        std::string duplicate, addressing, current_key;
        for (; !cursor.done(); cursor.next()) {
            const auto& e = cursor.current();
            switch (e.event_type()) {
            case jsoncons::staj_event_type::begin_object:
                keys.emplace_back();
                break;
            case jsoncons::staj_event_type::end_object:
                keys.pop_back();
                break;
            case jsoncons::staj_event_type::key: {
                const auto k = e.get<std::string>();
                if (!keys.back().insert(k).second && duplicate.empty())
                    duplicate = "/" + k;
                current_key = k;
                break;
            }
            case jsoncons::staj_event_type::string_value:
                if (keys.size() == 1 && current_key == "request_id")
                    addressing = e.get<std::string>();
                current_key.clear();
                break;
            default:
                break;
            }
        }
        if (!duplicate.empty())
            throw Rejection(
                "INPUT_INVALID", "envelope", addressing, duplicate, "duplicate JSON key");
        return Json::parse(bytes);
    } catch (const Rejection&) {
        throw;
    } catch (const std::exception& e) {
        throw Rejection("INPUT_INVALID", "envelope", "", "", e.what());
    }
}
Json envelope(const Json& c, std::string_view status) {
    Json r = Json::object();
    for (const auto* k : {"schema", "project_id", "request_id", "op"})
        r[k] = c.is_object() && c.contains(k) ? c.at(k) : Json::null();
    r["status"] = status;
    return r;
}
Json reject(const Json& c, const Rejection& e) {
    Json item = Json::object();
    item["code"] = e.code;
    item["affected_object"] = Json::object();
    item["affected_object"]["type"] = e.kind;
    item["affected_object"]["id"] = e.id.empty() ? Json::null() : Json(e.id);
    item["field"] = e.field;
    item["reason"] = e.what();
    item["next_action"] = "inspect original evidence and correct the addressed field";
    item["scope"] = "request";
    Json r = envelope(c, "rejected");
    for (const auto& p : item.object_range())
        r[p.key()] = p.value();
    r["errors"] = Json::array();
    r["errors"].push_back(item);
    return r;
}
void validate_envelope(const Json& c) {
    const auto id = text(c, "request_id");
    auto fail = [&](std::string code, std::string field, std::string reason) {
        throw Rejection(code, "envelope", id, field, reason);
    };
    if (!c.is_object())
        fail("INPUT_INVALID", "", "expected object");
    for (const auto* key : {"schema", "project_id", "request_id", "op"})
        if (text(c, key).empty())
            fail("INPUT_INVALID", std::string("/") + key, "required nonempty string");
    if (text(c, "schema") != "screen/1")
        fail("UNSUPPORTED", "/schema", "supported schema: screen/1");
    const auto op = text(c, "op");
    std::set<std::string> allowed{"schema", "project_id", "request_id", "op"};
    auto add = [&](std::initializer_list<const char*> names) {
        for (auto n : names)
            allowed.insert(n);
    };
    if (op == "submit" || op == "preview") {
        add({"task_id",
             "design_id",
             "design_parent_id",
             "source_hash",
             "input_hash",
             "physics_hash",
             "case",
             "budget",
             "probes",
             "purpose",
             "capability_version",
             "object_map_version",
             "method",
             "checker_lock_sha256"});
        if (op == "submit")
            add({"preview_sha256"});
    } else if (op == "cancel" || op == "status")
        add({"task_id", "attempt_id", "generation"});
    else if (op == "read")
        add({"result_id", "field"});
    else if (op == "capabilities")
        add({"generation", "method"});
    else if (op == "evaluate")
        add({"result_id", "die_id", "limit_C", "baseline_result_id", "rule_version"});
    else if (op != "reopen")
        fail("UNSUPPORTED", "/op", "unsupported operation");
    for (const auto& p : c.object_range())
        if (!allowed.contains(std::string(p.key())))
            fail("INPUT_INVALID", "/" + std::string(p.key()), "unknown key");
    for (const auto& k : allowed)
        if (k != "field" && !c.contains(k))
            fail("INPUT_INVALID", "/" + k, "required key absent");
}
} // namespace chipcae::screen
