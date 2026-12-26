#include "screen_adapters.hpp"

#include "chipcae/jobmgr/local_paths.hpp"
#include "native.hpp"
#include "verified_submission_v1.hpp"

#include <chipcae/io/screen_receipt/codec.hpp>
#include <chrono>
#include <fcntl.h>
#include <fstream>
#include <memory>
#include <spawn.h>
#include <sstream>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <system_error>
#include <thread>
#include <unistd.h>

extern char** environ;

namespace chipcae::screen {
namespace {
std::string original(const std::filesystem::path& root, const std::string& ref) {
    int dir = open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dir < 0)
        throw std::runtime_error("original root unavailable");
    std::filesystem::path path(ref);
    for (const auto& part : path) {
        if (part == ".." || part == "." || part == "/" || part.empty()) {
            close(dir);
            throw std::runtime_error("invalid original reference");
        }
        int next = openat(dir, part.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        close(dir);
        if (next < 0)
            throw std::runtime_error("original unavailable");
        dir = next;
    }
    std::string bytes;
    char buf[8192];
    ssize_t n;
    while ((n = read(dir, buf, sizeof buf)) > 0)
        bytes.append(buf, static_cast<std::size_t>(n));
    close(dir);
    if (n < 0)
        throw std::runtime_error("original read failed");
    return bytes;
}
struct ParentObservation {
    pid_t pid = -1;
    bool reaped = false;
    int status = 0;
    std::chrono::steady_clock::time_point start;
    Json final_observation = Json::object();
    Json observe(const std::filesystem::path& root, const Json& a) {
        if (!final_observation.empty())
            return final_observation;
        Json out = Json::object();
        if (pid <= 0 || !a.contains("pid") || a.at("pid").as<long>() != pid)
            return out;
        if (!reaped) {
            const auto rc = waitpid(pid, &status, WNOHANG);
            if (rc == pid)
                reaped = true;
        }
        bool clean = reaped;
        // Every worker has a private process group. Also reject any adopted child:
        // a descendant may have escaped that group before its parent exited.
        for (const auto& entry : std::filesystem::directory_iterator("/proc")) {
            std::ifstream stat(entry.path() / "stat");
            std::string line;
            std::getline(stat, line);
            const auto end = line.rfind(')');
            if (end == std::string::npos)
                continue;
            std::istringstream fields(line.substr(end + 2));
            char state;
            long parent = -1, group = -1;
            if (fields >> state >> parent >> group)
                if (group == pid || parent == getpid())
                    clean = false;
        }
        bool released = false;
        // Native currently uses an O_EXCL claim file, not a held advisory lock.
        // No approved lock path exists to probe; absence cannot prove release.
        (void)root;
        rusage usage{};
        if (getrusage(RUSAGE_CHILDREN, &usage) != 0)
            throw std::runtime_error("child cost unavailable");
        out["exited"] = reaped;
        out["normal_exit"] = reaped && WIFEXITED(status) && WEXITSTATUS(status) == 0;
        out["tree_clean"] = clean;
        out["lock_released"] = released;
        out["wall_s"] =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        out["children_peak_rss_bytes"] = static_cast<long long>(usage.ru_maxrss) * 1024;
        out["user_cpu_s"] = usage.ru_utime.tv_sec + usage.ru_utime.tv_usec / 1000000.0;
        out["system_cpu_s"] = usage.ru_stime.tv_sec + usage.ru_stime.tv_usec / 1000000.0;
        if (reaped && clean) {
            const auto run = text(a, "run_id");
            if (run.empty() || run == "." || run == ".." || run.find('/') != std::string::npos)
                throw std::runtime_error("invalid cost attempt path");
            const auto path = root / "objects" / run / "process-cost.json";
            const auto bytes = out.to_string();
            const int fd =
                open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0400);
            if (fd < 0)
                throw std::runtime_error("cost record installation failed");
            std::size_t offset = 0;
            while (offset < bytes.size()) {
                const auto n = write(fd, bytes.data() + offset, bytes.size() - offset);
                if (n <= 0) {
                    close(fd);
                    throw std::runtime_error("cost record write failed");
                }
                offset += static_cast<std::size_t>(n);
            }
            const int rc = fsync(fd);
            close(fd);
            if (rc != 0)
                throw std::runtime_error("cost record sync failed");
            final_observation = out;
        }
        return out;
    }
};
} // namespace
Adapters production_adapters(const std::filesystem::path& root) {
    Adapters adapters;
    auto parent = std::make_shared<ParentObservation>();
    adapters.verify_exit = [root, parent](const Json& a, const Json&) {
        return parent->observe(root, a);
    };
    adapters.observations = [root, parent](const Json& state) {
        return state.contains("attempt") ? parent->observe(root, state.at("attempt"))
                                         : Json::object();
    };
    adapters.verify_result = [root, parent](const Json& a, const Json&) -> Json {
        namespace receipt = chipcae::io::screen_receipt;
        const auto prefix = "objects/" + text(a, "run_id");
        Json context = Json::object(), origin = a;
        for (const auto* name : {"case", "request", "intent", "start", "synced"}) {
            std::string ref = prefix + "/" + name + ".json";
            if (std::string(name) == "request")
                ref = text(a, "execution_request");
            if (std::string(name) == "start")
                ref = prefix + "-start.json";
            if (std::string(name) == "synced")
                ref = prefix + "-confirmation.json";
            const auto bytes = original(root, ref);
            if (jobmgr::sha256_hex(bytes) != text(a, std::string(name) + "_sha256"))
                throw std::runtime_error("original digest differs");
            origin[name] = bytes;
        }
        const auto native = original(root, text(a, "native_input_ref"));
        if (jobmgr::sha256_hex(native) != text(a, "native_input_sha256"))
            throw std::runtime_error("native digest differs");
        // Ledger installs exactly one verified start original per attempt (settle).
        const auto start_record = parse_strict(text(origin, "start"));
        if (text(start_record, "event") != "native_solve_started")
            throw std::runtime_error("verified native start missing");
        origin["native_calls"] = 1;
        const auto model = receipt::parse_json(original(root, prefix + "/artifacts/model.json"));
        const auto model_hash = receipt::typed_hash("model", model.at("definition"));
        if (model.at("binding").at("model_hash").as<std::string>() != model_hash)
            throw std::runtime_error("model definition digest differs");
        // model_id is an attachment identity, never a trusted input to the hash.
        origin["model_id"] = model.at("binding").at("model_id").as<std::string>();
        std::ifstream executable("/proc/self/exe", std::ios::binary);
        if (!executable)
            throw std::runtime_error("solver executable unavailable");
        std::ostringstream executable_bytes;
        executable_bytes << executable.rdbuf();
        if (executable.bad())
            throw std::runtime_error("solver executable read failed");
        const auto executable_hash = jobmgr::sha256_hex(executable_bytes.str());
        // The current start producer only supplies a string, not full provenance.
        if (!start_record.contains("solver_version") ||
            !start_record.at("solver_version").is_object() ||
            text(start_record.at("solver_version"), "exe_sha256") != executable_hash)
            throw std::runtime_error("independent solver provenance unavailable or differs");
        // Do not manufacture kernel/commit/method metadata from worker assertions.
        context["origin"] = origin;
        const auto request = parse_strict(text(origin, "request"));
        context["preview_snapshot"] = request.at("preview_snapshot");
        // No external lock authority exists. Never substitute receipt assertions.
        context["external_locks"] = Json(jsoncons::json_array_arg);
        const auto checked = receipt::read_receipt(root / prefix,
                                                   receipt::parse_json(text(origin, "case")),
                                                   receipt::parse_json(context.to_string()));
        (void)checked;
        (void)parent;
        throw Rejection("UNSUPPORTED",
                        "attempt",
                        text(a, "attempt_id"),
                        "/binding",
                        "external locks and complete trusted context unavailable");
    };
    adapters.capability = [](const Json&) -> Json {
        // Report the product declaration verbatim. Ledger still requires a complete,
        // independently verified capability lock before admitting a submission.
        return parse_strict(native_v1::capabilities());
    };
    adapters.source = [](const Json&) -> Json {
        throw Rejection("UNSUPPORTED",
                        "file",
                        "source",
                        "/source_hash",
                        "trusted upstream original lookup unavailable");
    };
    // Validator, planner, preview authority and result/exit observers are absent.
    // Ledger's existing missing-adapter gates reject rather than trust wire data.
#ifdef __linux__
    adapters.launch_start = [root, parent](int material, int authority, int start) -> long {
        if (prctl(PR_SET_CHILD_SUBREAPER, 1) != 0)
            throw std::runtime_error("subreaper unavailable");
        // Move sources above the child descriptor range before any dup actions.
        int copies[3] = {-1, -1, -1};
        posix_spawn_file_actions_t actions;
        int error = posix_spawn_file_actions_init(&actions);
        if (error)
            throw std::system_error(error, std::generic_category(), "spawn actions");
        try {
            const int sources[] = {material, authority, start};
            for (int i = 0; i < 3; ++i) {
                copies[i] = fcntl(sources[i], F_DUPFD_CLOEXEC, 200);
                if (copies[i] < 0)
                    throw std::system_error(errno, std::generic_category(), "duplicate handoff");
                error = posix_spawn_file_actions_adddup2(&actions, copies[i], i + 3);
                if (error)
                    throw std::system_error(error, std::generic_category(), "inherit handoff");
            }
            // The worker receives only material, authority and the start endpoint.
            error = posix_spawn_file_actions_addclosefrom_np(&actions, 6);
            if (!error)
                error = posix_spawn_file_actions_adddup2(&actions, STDERR_FILENO, STDOUT_FILENO);
            if (error)
                throw std::system_error(error, std::generic_category(), "isolate worker");
            std::string executable = "/proc/self/exe";
            std::string mode = "--screen-native-worker";
            std::string directory = root.string();
            char* argv[] = {executable.data(), mode.data(), directory.data(), nullptr};
            pid_t pid = -1;
            posix_spawnattr_t attributes;
            error = posix_spawnattr_init(&attributes);
            if (error)
                throw std::system_error(error, std::generic_category(), "spawn attributes");
            error = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
            if (!error)
                error = posix_spawnattr_setpgroup(&attributes, 0);
            if (!error)
                error = posix_spawn(&pid, executable.c_str(), &actions, &attributes, argv, environ);
            posix_spawnattr_destroy(&attributes);
            if (error)
                throw std::system_error(error, std::generic_category(), "spawn native worker");
            for (int fd : copies)
                close(fd);
            posix_spawn_file_actions_destroy(&actions);
            parent->pid = pid;
            parent->reaped = false;
            parent->final_observation = Json::object();
            parent->start = std::chrono::steady_clock::now();
            return pid;
        } catch (...) {
            for (int fd : copies)
                if (fd >= 0)
                    close(fd);
            posix_spawn_file_actions_destroy(&actions);
            throw;
        }
    };
#endif
    return adapters;
}

int native_worker(const std::filesystem::path& root) {
    namespace verified = verified_submission_v1;
    try {
        const auto submission = verified::receive(3, 4);
        (void)verified::require_native_input(submission);
        // Parent commits PID identity after spawn returns. Authorization always
        // rechecks the Store and the credentialled start channel before writing.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        for (;;) {
            try {
                verified::authorize_start(submission, 4, 5);
                break;
            } catch (const Rejection&) {
                if (std::chrono::steady_clock::now() >= deadline)
                    throw;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
        const auto run = text(submission.fields(), "run_id");
        if (run.empty() || run == "." || run == ".." || run.find('/') != std::string::npos)
            throw std::runtime_error("invalid native attempt path");
        native_v1::Preparation preparation{submission.fields().to_string(), {}};
        // Ledger durably installed this directory and input before handoff.
        // Native exclusively claims it and installs failure.json on solve failure.
        return native_v1::execute_preparation(root / "objects" / run, preparation) ? 0 : 1;
    } catch (...) {
        // No writes before authorization; native owns failure installation once entered.
        return 1;
    }
}
} // namespace chipcae::screen
