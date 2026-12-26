#include "screen_adapters.hpp"
#include "native.hpp"
#include "verified_submission_v1.hpp"
#include <spawn.h>
#include <fcntl.h>
#include <unistd.h>
#include <chrono>
#include <thread>
#include <system_error>

extern char** environ;

namespace chipcae::screen {
Adapters production_adapters(const std::filesystem::path& root) {
    Adapters adapters;
    adapters.capability = [](const Json& command) -> Json {
        // Native preparation currently declares dispatchable=false and has no
        // independently verified dual signatures. Do not promote it to a lock.
        const auto native = parse_strict(native_v1::capabilities());
        throw Rejection("UNSUPPORTED", "envelope", text(command, "request_id"),
                        "/method", "native preparation is not dispatchable: " + native.to_string());
    };
    adapters.source = [](const Json&) -> Json {
        throw Rejection("UNSUPPORTED", "file", "source", "/source_hash",
                        "trusted upstream original lookup unavailable");
    };
    // Validator, planner, preview authority and result/exit observers are absent.
    // Ledger's existing missing-adapter gates reject rather than trust wire data.
#ifdef __linux__
    adapters.launch_start = [root](int material, int authority, int start) -> long {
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
            error = posix_spawn(&pid, executable.c_str(), &actions, nullptr, argv, environ);
            if (error)
                throw std::system_error(error, std::generic_category(), "spawn native worker");
            for (int fd : copies)
                close(fd);
            posix_spawn_file_actions_destroy(&actions);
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
}
