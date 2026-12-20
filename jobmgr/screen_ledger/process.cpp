#include "process.hpp"

#include <cerrno>
#include <csignal>
#include <fstream>
#include <sstream>
#if defined(__APPLE__)
#include <libproc.h>
#elif !defined(__linux__)
#error "screen ledger process ownership requires Linux or macOS"
#endif
namespace chipcae::screen {
namespace {
struct Identity {
    long pid = -1, parent = -1;
    std::uint64_t start = 0;
};
std::optional<Identity> identity(long pid) {
#if defined(__linux__)
    std::ifstream in("/proc/" + std::to_string(pid) + "/stat");
    std::string raw;
    std::getline(in, raw);
    const auto end = raw.rfind(')');
    if (!in || end == std::string::npos)
        return std::nullopt;
    std::istringstream fields(raw.substr(end + 2));
    std::string value;
    Identity result;
    result.pid = pid;
    for (unsigned field = 3; field <= 22; ++field) {
        if (!(fields >> value))
            return std::nullopt;
        try {
            if (field == 4)
                result.parent = std::stol(value);
            if (field == 22)
                result.start = std::stoull(value);
        } catch (const std::exception&) {
            return std::nullopt;
        }
    }
    return result;
#elif defined(__APPLE__)
    struct proc_bsdinfo info{};
    if (proc_pidinfo(
            static_cast<int>(pid), PROC_PIDTBSDINFO, 0, &info, static_cast<int>(sizeof info)) !=
        static_cast<int>(sizeof info))
        return std::nullopt;
    return Identity{pid,
                    static_cast<long>(info.pbi_ppid),
                    static_cast<std::uint64_t>(info.pbi_start_tvsec) * 1000000 +
                        info.pbi_start_tvusec};
#endif
}
std::vector<long> process_ids() {
    std::vector<long> ids;
#if defined(__linux__)
    for (const auto& entry : std::filesystem::directory_iterator("/proc")) {
        const auto name = entry.path().filename().string();
        if (name.empty() || name.find_first_not_of("0123456789") != std::string::npos)
            continue;
        try {
            ids.push_back(std::stol(name));
        } catch (const std::exception&) {
        }
    }
#elif defined(__APPLE__)
    const int bytes = proc_listpids(PROC_ALL_PIDS, 0, nullptr, 0);
    if (bytes <= 0)
        throw std::runtime_error("process census unavailable");
    std::vector<pid_t> pids(static_cast<std::size_t>(bytes) / sizeof(pid_t) + 128);
    const int received =
        proc_listpids(PROC_ALL_PIDS, 0, pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
    if (received <= 0)
        throw std::runtime_error("process census failed");
    pids.resize(static_cast<std::size_t>(received) / sizeof(pid_t));
    for (const auto pid : pids)
        if (pid > 0)
            ids.push_back(pid);
#endif
    return ids;
}
} // namespace
void Process::refresh_descendants() {
    if (root_pid_ <= 0)
        return;
    const auto root = identity(root_pid_);
    if (!root)
        return;
    if (root_identity_ == 0)
        root_identity_ = root->start;
    if (root->start != root_identity_)
        return; // Never attach a reused PID to this tree.
    std::map<long, Identity> census;
    for (const auto pid : process_ids())
        if (auto record = identity(pid))
            census.emplace(pid, *record);
    bool changed;
    do {
        changed = false;
        for (const auto& [pid, record] : census) {
            if (pid == root_pid_ || descendants_.contains(pid))
                continue;
            const auto parent = census.find(record.parent);
            const auto known = descendants_.find(record.parent);
            if (record.parent == root_pid_ ||
                (parent != census.end() && known != descendants_.end() &&
                 parent->second.start == known->second)) {
                descendants_[pid] = record.start;
                changed = true;
            }
        }
    } while (changed);
}
bool Process::observed_descendants_closed() const {
    for (const auto& [pid, start] : descendants_) {
        if (auto record = identity(pid)) {
            if (record->start == start)
                return false;
        } else {
#if defined(__linux__)
            std::error_code error;
            const auto present = std::filesystem::exists("/proc/" + std::to_string(pid), error);
            if (present || error)
                return false;
#elif defined(__APPLE__)
            errno = 0;
            if (kill(static_cast<pid_t>(pid), 0) == 0 || errno != ESRCH)
                return false;
#endif
        }
    }
    return true;
}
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
        descendants_.clear();
        root_pid_ = -1;
        root_identity_ = 0;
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
    const auto pid = spawner_.start(run, command, error);
    if (pid) {
        root_pid_ = *pid;
        refresh_descendants();
    }
    return pid;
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
    refresh_descendants();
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
    if (!resource_ || !reaped_ || !observed_descendants_closed() || !proof || !proof())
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
