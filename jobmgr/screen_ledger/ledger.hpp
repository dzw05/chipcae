#pragma once
#include "store.hpp"

#include <mutex>
#include <thread>
#include <vector>
namespace chipcae::screen {
// All adapters are trusted internal integrations, never selected by a wire key.
// Missing authority or independent evidence is always a closed execution gate.
struct Adapters {
    std::function<Json(const Json&)> capability;
    std::function<Json(const Json&)> plan;
    std::function<Json(const Json&)> preview_lookup;
    // Read-only upstream original binding and actual delivered input byte count.
    std::function<Json(const Json&)> source;
    // Bind the sole screen-power/1 validate implementation; absence disables input admission.
    std::function<Json(const Json&)> validate;
    std::function<Json(const Json&, const Json&)> verify_start;
    std::function<Json(const Json&, const Json&)> verify_result;
    std::function<Json(const Json&, const Json&)> verify_exit;
    std::function<std::string()> utc_now;
    std::function<long(const Json&)> launch;
    // Borrowed descriptors valid during callback; launcher inherits them across exec.
    std::function<long(int, int)> launch_verified;
    std::function<long(int, int, int)> launch_start;
    std::function<void(const Json&)> terminate;
    std::function<Json(const Json&)> limits;
    std::function<std::string(const Json&)> original_task;
    // Exclusive closure is consulted before intent or execution rights exist.
    std::function<bool(const Json&)> close_dispatch;
    std::function<Json(const Json&)> observations;
};
class Ledger {
public:
    Ledger(std::filesystem::path root, Adapters adapters = {}, FaultHook fault = {});
    ~Ledger();
    Json handle(std::string_view raw);
    Json observe() const;
    Json poll(const Json& evidence);

private:
    mutable std::mutex mutex_;
    Store store_;
    Adapters adapters_;
    Json state_;
    bool blocked_ = false;
    std::vector<std::pair<int, std::thread>> start_workers_;
    void serve_start(int fd, const std::string& attempt);
    void commit(Json next, std::string_view boundary);
    Json command(const Json& c);
    Json attempt_reply(const Json& c, const Json& attempt) const;
    Json accept(const Json& c);
    Json capability(const Json& c) const;
    void validate_input(const Json& c) const;
    Json preview(const Json& c);
    Json read_result(const Json& c);
    Json evaluate(const Json& c);
    Json publish(const Json& evidence);
    void settle(const Json& evidence);
    void archive(Json& next) const;
};
} // namespace chipcae::screen
