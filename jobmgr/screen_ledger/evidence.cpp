#include "evidence.hpp"

#include "canonical.hpp"
#include "chipcae/jobmgr/local_paths.hpp"
namespace chipcae::screen {
void validate_lock_bindings(const Json& object, std::string_view expected) {
    if (expected.size() != 64 ||
        expected.find_first_not_of("0123456789abcdef") != std::string_view::npos)
        throw Rejection("UNSUPPORTED",
                        "file",
                        "checker-lock",
                        "/checker_lock_sha256",
                        "trusted lock original unavailable");
    if (object.is_object()) {
        for (const auto& field : object.object_range()) {
            if (field.key() == "checker_lock_sha256" &&
                (!field.value().is_string() || field.value().as<std::string>() != expected))
                throw Rejection("INTEGRITY_FAILED",
                                "file",
                                "checker-lock",
                                "/checker_lock_sha256",
                                "lock binding differs from method original");
            validate_lock_bindings(field.value(), expected);
        }
    } else if (object.is_array()) {
        for (const auto& value : object.array_range())
            validate_lock_bindings(value, expected);
    }
}
bool matching_start(const Json& a, const Json& e) {
    if (!e.contains("start_bytes") || !e.contains("confirmation_bytes") || !e.contains("pid"))
        return false;
    try {
        const auto start_bytes = text(e, "start_bytes"), sync_bytes = text(e, "confirmation_bytes");
        const auto start = parse_strict(start_bytes), sync = parse_strict(sync_bytes);
        if (text(sync, "start_sha256") != jobmgr::sha256_hex(start_bytes))
            return false;
        for (const auto* k : {"project_id",
                              "task_id",
                              "design_id",
                              "request_id",
                              "attempt_id",
                              "generation",
                              "run_id",
                              "input_hash",
                              "command_hash",
                              "process_instance",
                              "intent_sha256"}) {
            if (!a.contains(k) || !start.contains(k) || a.at(k) != start.at(k))
                return false;
        }
        if (!start.contains("attempt_no") || start.at("attempt_no") != a.at("attempt_no"))
            return false;
        for (const auto* k : {"attempt_id", "generation", "process_instance"})
            if (!sync.contains(k) || sync.at(k) != a.at(k))
                return false;
        if (text(start, "schema") != "screen/1" || text(sync, "schema") != "screen/1")
            return false;
        if (!a.contains("pid") || start.at("pid") != a.at("pid") || sync.at("pid") != a.at("pid") ||
            e.at("pid") != a.at("pid"))
            return false;
        return e.contains("durable_originals") && e.at("durable_originals").as<bool>();
    } catch (const std::exception&) {
        return false;
    }
}
} // namespace chipcae::screen
