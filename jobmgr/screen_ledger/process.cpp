#include "process.hpp"
namespace chipcae::screen {
std::optional<long> Process::start(const std::string& run,
                                   const jobmgr::detail::LaunchCommand& command,
                                   std::string* error) {
    return spawner_.start(run, command, error);
}
void Process::terminate(const std::string& run) {
    spawner_.terminate(run, std::chrono::milliseconds(100));
}
std::vector<jobmgr::detail::ProcessExit> Process::reap() {
    return spawner_.reap();
}
} // namespace chipcae::screen
