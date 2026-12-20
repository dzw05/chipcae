#include "process.hpp"
namespace chipcae::screen {
bool Process::acquire_resource(const std::filesystem::path& root,
                               std::string instance,
                               std::string* error) {
    try {
        if (resource_ || instance.empty())
            throw std::runtime_error("resource lease already held or instance missing");
        auto resource = std::make_unique<Store>(root);
        auto claim = resource->reopen();
        if (claim.contains("active") && claim.at("active").as<bool>())
            throw std::runtime_error(
                "uncertain previous resource owner; independent closure required");
        const auto sequence =
            claim.contains("sequence") ? claim.at("sequence").as<std::uint64_t>() : 0;
        claim["sequence"] = sequence + 1;
        claim["active"] = true;
        claim["process_instance"] = instance;
        resource->commit(claim, "resource-acquisition");
        claim_ = std::move(claim);
        resource_ = std::move(resource);
        acquired_ = std::chrono::steady_clock::now();
        run_.clear();
        reaped_ = false;
        stopping_ = false;
        return true;
    } catch (const std::exception& ex) {
        if (error)
            *error = ex.what();
        return false;
    }
}
std::optional<long> Process::start(const std::string& run,
                                   const jobmgr::detail::LaunchCommand& command,
                                   std::string* error) {
    if (!resource_ || !run_.empty() || resource_window_expired()) {
        if (error)
            *error = "exclusive resource claim required before start";
        return std::nullopt;
    }
    // Record ownership before the fallible spawner call: a failed start does not
    // turn an intent/handoff into proof that the function was never entered.
    run_ = run;
    return spawner_.start(run, command, error);
}
void Process::terminate(const std::string& run) {
    if (run != run_ || stopping_)
        return;
    stopping_ = true;
    spawner_.terminate(run, std::chrono::milliseconds(100));
}
std::vector<jobmgr::detail::ProcessExit> Process::reap() {
    if (resource_window_expired() && !run_.empty() && !reaped_)
        terminate(run_);
    auto exits = spawner_.reap();
    for (const auto& exit : exits)
        if (exit.run_id == run_)
            reaped_ = true;
    return exits;
}
bool Process::resource_window_expired() const {
    return resource_ && std::chrono::steady_clock::now() - acquired_ >= std::chrono::seconds(900);
}
bool Process::close_resource(const std::function<bool()>& proof) {
    if (!resource_ || !reaped_ || !proof || !proof())
        return false;
    auto closed = claim_;
    closed["sequence"] = closed.at("sequence").as<std::uint64_t>() + 1;
    closed["active"] = false;
    resource_->commit(closed, "resource-closure");
    resource_.reset();
    claim_ = Json::object();
    run_.clear();
    return true;
}
} // namespace chipcae::screen
