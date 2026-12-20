#pragma once
#include "posix_spawner.hpp"
namespace chipcae::screen {
// Production ownership wrapper. No test executor selector exists in this adapter.
class Process {
public:
    std::optional<long>
    start(const std::string& run, const jobmgr::detail::LaunchCommand& command, std::string* error);
    void terminate(const std::string& run);
    std::vector<jobmgr::detail::ProcessExit> reap();
    // Direct-child reaping alone never establishes complete process-tree cleanup.
    bool tree_cleanup_verified() const { return false; }

private:
    jobmgr::detail::PosixSpawner spawner_;
};
} // namespace chipcae::screen
