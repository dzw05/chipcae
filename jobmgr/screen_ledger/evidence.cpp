#include "evidence.hpp"

#include "canonical.hpp"
#include "chipcae/jobmgr/local_paths.hpp"
namespace chipcae::screen {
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
            if (!a.contains(k) || !start.contains(k) || !sync.contains(k) ||
                a.at(k) != start.at(k) || a.at(k) != sync.at(k))
                return false;
        }
        if (!start.contains("attempt_no") || !sync.contains("attempt_no") ||
            start.at("attempt_no") != a.at("attempt_no") ||
            sync.at("attempt_no") != a.at("attempt_no"))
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
