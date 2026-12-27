#include "screen_adapters.hpp"

#include "native.hpp"
#include "power_rules.hpp"
#include "sha256_stream.hpp"
#include "verified_submission_v1.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <system_error>
#include <thread>
#include <unistd.h>

extern char** environ;

namespace chipcae::screen {
namespace {
constexpr std::size_t source_budget = 1048576;

bool lower_hex64(const std::string& value) {
    return value.size() == 64 && std::all_of(value.begin(), value.end(), [](char ch) {
               return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
           });
}

[[noreturn]] void original_unreadable() {
    throw Rejection("INTEGRITY_FAILED",
                    "file",
                    "source",
                    "/source_hash",
                    "upstream original missing or unreadable");
}

struct Fd {
    int fd = -1;
    ~Fd() {
        if (fd >= 0)
            ::close(fd);
    }
};

// Read-only lookup of an upstream original by content hash (request 36f2479e §2/§5).
// No writes, no Store, no writer.lock; the path is the configured root plus a
// format-checked digest only.
Json read_original(const std::filesystem::path& original_root, const Json& c) {
    if (original_root.empty())
        throw Rejection("UNSUPPORTED",
                        "file",
                        "source",
                        "/source_hash",
                        "trusted upstream original lookup unavailable");
    const auto hash = c.contains("source_hash") && c.at("source_hash").is_string()
                          ? c.at("source_hash").as<std::string>()
                          : std::string{};
    if (!lower_hex64(hash))
        throw Rejection(
            "INPUT_INVALID", "file", "source", "/source_hash", "source_hash is not 64 lower hex");
    Fd base, area, file;
    base.fd = ::open(original_root.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (base.fd < 0)
        original_unreadable();
    area.fd = ::openat(base.fd, "sha256", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (area.fd < 0)
        original_unreadable();
    // O_NONBLOCK: a FIFO or device planted at the path must not block open(); fstat below
    // then rejects anything that is not a regular file (regular-file reads ignore the flag).
    file.fd = ::openat(area.fd, hash.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (file.fd < 0)
        original_unreadable();
    struct stat info {};
    if (::fstat(file.fd, &info) != 0 || !S_ISREG(info.st_mode))
        original_unreadable();
    jobmgr::detail::Sha256 digest;
    std::size_t total = 0;
    char block[65536];
    for (;;) {
        const auto got = ::read(file.fd, block, sizeof block);
        if (got < 0) {
            if (errno == EINTR)
                continue;
            original_unreadable();
        }
        if (got == 0)
            break;
        total += static_cast<std::size_t>(got);
        if (total > source_budget)
            throw Rejection("BUDGET_EXCEEDED",
                            "file",
                            "source",
                            "/source_hash",
                            "upstream original exceeds 1 MiB input budget");
        digest.update(block, static_cast<std::size_t>(got));
    }
    if (digest.hex_final() != hash)
        throw Rejection("INTEGRITY_FAILED",
                        "file",
                        "source",
                        "/source_hash",
                        "upstream original digest differs");
    Json out = Json::object();
    out["source_hash"] = hash;
    out["input_bytes"] = total;
    return out;
}
} // namespace

Adapters production_adapters(const std::filesystem::path& root,
                             const std::filesystem::path& original_root) {
    Adapters adapters;
    adapters.capability = [](const Json& c) -> Json {
        // Gate 1: only the structured Cartesian method may be described; every other
        // method stays closed here. The declaration is reported verbatim (unsigned),
        // so Ledger still rejects it until a real dual-signed lock exists.
        const auto method = c.contains("method") && c.at("method").is_string()
                                ? c.at("method").as<std::string>()
                                : std::string{};
        if (method != "cc_struct_tpfa/1")
            throw Rejection("UNSUPPORTED",
                            "method",
                            method,
                            "/method",
                            "only cc_struct_tpfa/1 is admitted to production preview");
        return parse_strict(native_v1::capabilities());
    };
    adapters.validate = [](const Json& c) -> Json {
        // Gate 2: the separate small screen-power/1 library, validate operation only.
        if (!c.contains("checker_lock_sha256") || !c.contains("case"))
            throw Rejection("INPUT_INVALID",
                            "case",
                            "validate",
                            c.contains("checker_lock_sha256") ? "/case" : "/checker_lock_sha256",
                            "validate request lacks checker_lock_sha256 or case");
        Json request = Json::object();
        request["schema"] = "screen-power/1";
        request["checker_lock_sha256"] = c.at("checker_lock_sha256");
        request["case"] = c.at("case");
        Json edit = Json::object();
        edit["op"] = "validate";
        request["edit"] = std::move(edit);
        std::string wire;
        request.dump(wire);
        return parse_strict(power_rules_v1(wire));
    };
    adapters.source = [original_root](const Json& c) -> Json {
        // Gate 3: content-checked read-only upstream original.
        return read_original(original_root, c);
    };
    // Planner, preview authority and result/exit observers stay absent (planner waits
    // for #566); Ledger's existing missing-adapter gates reject rather than trust wire data.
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
} // namespace chipcae::screen
