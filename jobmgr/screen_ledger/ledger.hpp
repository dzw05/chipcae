#pragma once
#include "store.hpp"

#include <mutex>
namespace chipcae::screen {
// Integration supplies trusted, read-only originals. Empty lookup disables execution.
struct Adapters {
    std::function<Json(const Json&)> capability;
    std::function<Json(const Json&)> plan;
    // Authenticate original start and confirmation files and their durable installation.
    std::function<Json(const Json&, const Json&)> verify_start;
    std::function<long(const Json&)> launch;
    std::function<void(const Json&)> terminate;
};
class Ledger {
public:
    Ledger(std::filesystem::path root, Adapters adapters = {}, FaultHook fault = {});
    Json handle(std::string_view raw);
    Json observe() const;
    // Polling receives original evidence, never executor counters or claimed call counts.
    Json poll(const Json& evidence);

private:
    mutable std::mutex mutex_;
    Store store_;
    Adapters adapters_;
    Json state_;
    bool blocked_ = false;
    void commit(Json next, std::string_view boundary);
    Json command(const Json& c);
    Json attempt_reply(const Json& c) const;
    Json accept(const Json& c);
    Json capability(const Json& c) const;
    Json preview(const Json& c);
};
} // namespace chipcae::screen
