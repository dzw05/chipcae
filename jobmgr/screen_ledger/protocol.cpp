#include "protocol.hpp"

#include <algorithm>
#include <cmath>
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
        if (bytes.starts_with("\xef\xbb\xbf"))
            throw Rejection("INPUT_INVALID", "envelope", "", "", "UTF-8 BOM is forbidden");
        const std::string owned(bytes);
        jsoncons::json_string_cursor cursor{owned};
        struct Frame {
            bool array;
            std::string path, key;
            std::size_t index = 0;
            std::set<std::string> keys;
        };
        std::vector<Frame> frames;
        std::string duplicate, addressing;
        auto escape = [](std::string_view key) {
            std::string out;
            for (char c : key)
                out += c == '~' ? "~0" : c == '/' ? "~1" : std::string(1, c);
            return out;
        };
        auto value_path = [&]() {
            if (frames.empty())
                return std::string{};
            auto& p = frames.back();
            return p.path + "/" + (p.array ? std::to_string(p.index++) : escape(p.key));
        };
        for (; !cursor.done(); cursor.next()) {
            const auto& e = cursor.current();
            switch (e.event_type()) {
            case jsoncons::staj_event_type::begin_object:
            case jsoncons::staj_event_type::begin_array: {
                const auto path = value_path();
                frames.push_back(
                    {e.event_type() == jsoncons::staj_event_type::begin_array, path, {}, 0, {}});
                break;
            }
            case jsoncons::staj_event_type::end_object:
            case jsoncons::staj_event_type::end_array:
                frames.pop_back();
                break;
            case jsoncons::staj_event_type::key: {
                const auto k = e.get<std::string>();
                auto& p = frames.back();
                if (!p.keys.insert(k).second && duplicate.empty())
                    duplicate = p.path + "/" + escape(k);
                p.key = k;
                break;
            }
            default:
                if (e.event_type() == jsoncons::staj_event_type::string_value &&
                    frames.size() == 1 && !frames.back().array && frames.back().key == "request_id")
                    addressing = e.get<std::string>();
                value_path();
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
    try {
        validate_error_code(e.code);
    } catch (const Rejection& unknown) {
        return reject(c, unknown);
    }
    auto item = [](const Rejection& error) {
        Json value = Json::object();
        value["code"] = error.code;
        value["affected_object"] = Json::object();
        value["affected_object"]["type"] = error.kind;
        value["affected_object"]["id"] = error.id.empty() ? Json::null() : Json(error.id);
        value["field"] = error.field;
        value["reason"] = error.what();
        value["next_action"] = "inspect original evidence and correct the addressed field";
        const std::map<std::string, std::string> scopes{{"BUDGET_EXCEEDED", "dispatch"},
                                                        {"BUSY", "dispatch"},
                                                        {"STALE_FIELD", "query"},
                                                        {"POINT_MISSING", "point"},
                                                        {"IDENTITY_AMBIGUOUS", "mapping"},
                                                        {"REFERENCE_MISSING", "temperature"},
                                                        {"RESULT_UNAVAILABLE", "read"},
                                                        {"INTEGRITY_FAILED", "publication"},
                                                        {"PERSISTENCE_FAILED", "publication"},
                                                        {"EXECUTION_FAILED", "execution"},
                                                        {"CANCELLED", "publication"},
                                                        {"VERIFICATION_FAILED", "publication"}};
        value["scope"] = scopes.contains(error.code) ? scopes.at(error.code) : "request";
        return value;
    };
    const auto primary = item(e);
    Json r = envelope(c, "rejected");
    for (const auto& p : primary.object_range())
        r[p.key()] = p.value();
    r["errors"] = Json::array();
    r["errors"].push_back(primary);
    for (const auto& error : e.related)
        r["errors"].push_back(item(error));
    return r;
}
void validate_error_code(std::string_view code) {
    const std::set<std::string> codes{"UNSUPPORTED",
                                      "INPUT_INVALID",
                                      "BUDGET_EXCEEDED",
                                      "REQUEST_CONFLICT",
                                      "BUSY",
                                      "STALE_FIELD",
                                      "POINT_MISSING",
                                      "IDENTITY_AMBIGUOUS",
                                      "REFERENCE_MISSING",
                                      "RESULT_UNAVAILABLE",
                                      "INTEGRITY_FAILED",
                                      "PERSISTENCE_FAILED",
                                      "EXECUTION_FAILED",
                                      "CANCELLED",
                                      "VERIFICATION_FAILED"};
    if (!codes.contains(std::string(code)))
        throw Rejection("UNSUPPORTED",
                        "envelope",
                        "",
                        "/code",
                        "unknown screen/1 error code: " + std::string(code));
}
void validate_envelope(const Json& c) {
    const auto id = text(c, "request_id");
    std::vector<Rejection> errors;
    auto fail = [&](std::string code, std::string field, std::string reason) {
        if (std::none_of(
                errors.begin(), errors.end(), [&](const auto& e) { return e.field == field; }))
            errors.emplace_back(code, "envelope", id, field, reason);
    };
    auto finish = [&] {
        if (errors.empty())
            return;
        std::sort(errors.begin(), errors.end(), [](const auto& a, const auto& b) {
            return std::tie(a.field, a.code) < std::tie(b.field, b.code);
        });
        auto primary = errors.front();
        primary.related.assign(errors.begin() + 1, errors.end());
        throw primary;
    };
    if (!c.is_object()) {
        fail("INPUT_INVALID", "", "expected object");
        finish();
    }
    for (const auto* key : {"schema", "project_id", "request_id", "op"})
        if (text(c, key).empty())
            fail("INPUT_INVALID", std::string("/") + key, "required nonempty string");
    finish();
    if (text(c, "schema") != "screen/1") {
        fail("UNSUPPORTED",
             "/schema",
             "received " + text(c, "schema") + "; supported schema: screen/1");
        finish();
    }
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
             "checker_lock_sha256",
             "input.native"});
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
    else if (op != "reopen") {
        fail("UNSUPPORTED", "/op", "unsupported operation: " + op);
        finish();
    }
    if ((op == "preview" || op == "submit") && c.contains("case") && c.at("case").is_object()) {
        const auto version = text(c.at("case"), "schema");
        if (version.empty())
            errors.emplace_back(
                "INPUT_INVALID", "case", "", "/case/schema", "required case schema absent");
        else if (version != "chipcae.screen-case/1")
            errors.emplace_back(
                "UNSUPPORTED", "case", version, "/case/schema", "supported chipcae.screen-case/1");
        finish();
    }
    for (const auto& p : c.object_range())
        if (!allowed.contains(std::string(p.key())))
            fail("INPUT_INVALID", "/" + std::string(p.key()), "unknown key");
    for (const auto& k : allowed)
        if (k != "input.native" && k != "field" && !(op == "capabilities" && k == "generation") &&
            !c.contains(k))
            fail("INPUT_INVALID", "/" + k, "required key absent");
    for (const auto* k : {"task_id",
                          "attempt_id",
                          "generation",
                          "result_id",
                          "die_id",
                          "rule_version",
                          "design_id",
                          "source_hash",
                          "input_hash",
                          "physics_hash",
                          "purpose",
                          "capability_version",
                          "object_map_version",
                          "method",
                          "checker_lock_sha256",
                          "preview_sha256"})
        if (c.contains(k) && text(c, k).empty())
            fail("INPUT_INVALID", std::string("/") + k, "required nonempty string");
    if (op == "preview" || op == "submit") {
        if (c.contains("design_parent_id") && !c.at("design_parent_id").is_null() &&
            text(c, "design_parent_id").empty())
            fail("INPUT_INVALID", "/design_parent_id", "parent must be null or a nonempty string");
        if (c.contains("case") && !c.at("case").is_object())
            fail("INPUT_INVALID", "/case", "expected object");
        if (c.contains("budget") && !c.at("budget").is_object())
            fail("INPUT_INVALID", "/budget", "expected object");
        if (c.contains("probes") && !c.at("probes").is_array())
            fail("INPUT_INVALID", "/probes", "expected list");
        if (c.contains("budget") && c.at("budget").is_object()) {
            const std::set<std::string> keys{"heat_solves", "mesh_cells", "total_heat_cells"};
            for (const auto& p : c.at("budget").object_range())
                if (!keys.contains(std::string(p.key())))
                    fail("INPUT_INVALID", "/budget/" + std::string(p.key()), "unknown budget key");
            for (const auto& k : keys) {
                if (!c.at("budget").contains(k) || !c.at("budget").at(k).is_number()) {
                    fail("INPUT_INVALID", "/budget/" + k, "safe nonnegative integer required");
                    continue;
                }
                const auto v = c.at("budget").at(k).as<double>();
                if (!std::isfinite(v) || v < 0 || v > 9007199254740991.0 || std::floor(v) != v)
                    fail("INPUT_INVALID", "/budget/" + k, "safe nonnegative integer required");
            }
        }
        for (const auto* k : {"source_hash",
                              "input_hash",
                              "physics_hash",
                              "checker_lock_sha256",
                              "preview_sha256"}) {
            if (!c.contains(k))
                continue;
            const auto hash = text(c, k);
            if (hash.size() != 64 ||
                hash.find_first_not_of("0123456789abcdef") != std::string::npos)
                fail("INPUT_INVALID", std::string("/") + k, "lowercase SHA-256 required");
        }
    }
    if (op == "read" && c.contains("field") && !c.at("field").is_object())
        fail("INPUT_INVALID", "/field", "expected active field binding object");
    if (op == "evaluate") {
        if (c.contains("limit_C") && !c.at("limit_C").is_null() &&
            (!c.at("limit_C").is_number() || !std::isfinite(c.at("limit_C").as<double>())))
            fail("INPUT_INVALID", "/limit_C", "finite limit or explicit null required");
        if (c.contains("baseline_result_id") && !c.at("baseline_result_id").is_null() &&
            text(c, "baseline_result_id").empty())
            fail("INPUT_INVALID", "/baseline_result_id", "result ID or explicit null required");
    }
    finish();
}
} // namespace chipcae::screen
