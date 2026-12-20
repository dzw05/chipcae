#pragma once
#include "posix_spawner.hpp"
#include "store.hpp"

#include <chrono>
#include <map>
#include <memory>
namespace chipcae::screen {
// Production ownership wrapper. No test executor selector exists in this adapter.
// A resource claim survives its owner: reopening an active claim never grants a lease.
class Process {
public:
    bool
    acquire_resource(const std::filesystem::path& root, std::string instance, std::string* error);
    std::optional<long>
    start(const std::string& run, const jobmgr::detail::LaunchCommand& command, std::string* error);
    void terminate(const std::string& run);
    std::vector<jobmgr::detail::ProcessExit> reap();
    // The integration must independently attest containment and lock closure. Neither
    // a PID disappearing nor PosixSpawner's direct-child exit supplies this proof.
    bool close_resource(const std::function<bool()>& independent_tree_and_lock_proof);
    bool resource_window_expired() const;
    bool tree_cleanup_verified() const { return false; }

private:
    void refresh_descendants();
    bool observed_descendants_closed() const;
    std::map<long, std::uint64_t> descendants_;
    long root_pid_ = -1;
    std::uint64_t root_identity_ = 0;
    jobmgr::detail::PosixSpawner spawner_;
    std::unique_ptr<Store> resource_;
    Json claim_ = Json::object();
    std::string run_;
    std::chrono::steady_clock::time_point acquired_;
    bool reaped_ = false, stopping_ = false;
};
} // namespace chipcae::screen
