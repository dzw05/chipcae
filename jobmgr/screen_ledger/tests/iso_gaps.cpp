#include "adapter.hpp"
#include "verified_submission_v1.hpp"

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <sys/mman.h>
#include <sys/stat.h>
using namespace chipcae::screen;
namespace {
// Count descriptors in /proc/<pid>/fd that refer to the same inode as `lock`. Unreadable /proc is
// an error, never an implicit pass.
std::size_t writer_lock_fds(pid_t pid, const std::filesystem::path& lock) {
    struct stat want{};
    if (stat(lock.c_str(), &want) != 0)
        throw std::runtime_error("stat writer.lock: " + std::string(std::strerror(errno)));
    std::error_code ec;
    std::filesystem::directory_iterator it("/proc/" + std::to_string(pid) + "/fd", ec);
    if (ec)
        throw std::runtime_error("read /proc fd table: " + ec.message());
    std::size_t held = 0;
    for (const auto& entry : it) {
        struct stat got{};
        if (stat(entry.path().c_str(), &got) != 0) {
            // ENOENT: the descriptor was closed between readdir and stat, so it holds nothing.
            // Any other error means the entry cannot be verified; never count it as absent.
            if (errno == ENOENT)
                continue;
            throw std::runtime_error("stat " + entry.path().string() + ": " +
                                     std::string(std::strerror(errno)));
        }
        if (got.st_dev == want.st_dev && got.st_ino == want.st_ino)
            ++held;
    }
    return held;
}
} // namespace
int main(int argc, char** argv) try {
    if (argc == 6 && std::string_view(argv[1]) == "child") {
        const std::string mode = argv[4];
        char token;
        if (read(std::stoi(argv[5]), &token, 1) != 1)
            return 3;
        try {
            auto handle = verified_submission_v1::receive(std::stoi(argv[2]), std::stoi(argv[3]));
            if (mode.starts_with("pid_")) {
                verified_submission_v1::authorize_start(handle, std::stoi(argv[3]));
            }
            return (mode == "pid_barrier_ok" || mode == "reopen_ok") ? 0 : 1;
        } catch (const std::exception& e) {
            std::cout << "rejection: " << e.what() << std::endl;
            if (mode == "native_digest_inner")
                return std::string(e.what()) == "native input digest mismatch" ? 0 : 1;
            return (mode == "pid_barrier_early" || mode == "pid_mismatch" ||
                    mode == "reopen_replay" || mode == "reopen_superseded")
                       ? 0
                       : 1;
        }
    }
    if (argc != 2)
        return 2;
    const std::string mode = argv[1];
    auto root =
        std::filesystem::temp_directory_path() / ("ledger-iso-" + chipcae::jobmgr::make_run_id());
    test::Factory factory;
    factory.root = root;
    factory.controls["signed_fixture"] = "independent-test-double";
    auto adapters = factory.adapters();
    bool launched = false;
    int material = -1, authority_fd = -1;
    int barrier[2];
    if (pipe(barrier))
        throw std::runtime_error("pipe");
    pid_t child = -1;
    auto wait_child = [&] {
        int status = 0;
        if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status))
            throw std::runtime_error("exec verifier expectation failed");
    };
    adapters.launch_verified = [&](int fd, int authority) -> long {
        material = dup(fd);
        authority_fd = dup(authority);
        // fork() shares every open file description, including the Store writer lock, until the
        // child execs (the lock fd is O_CLOEXEC). Do not return to the ledger, and therefore do not
        // let the parent reopen the Store, until exec has succeeded: the write end is O_CLOEXEC, so
        // EOF means exec happened; on exec failure the child sends errno instead.
        int exec_done[2];
        if (pipe2(exec_done, O_CLOEXEC))
            throw std::runtime_error("exec pipe");
        child = fork();
        if (child < 0) {
            const int fork_errno = errno;
            close(exec_done[0]);
            close(exec_done[1]);
            throw std::runtime_error("fork: " + std::string(std::strerror(fork_errno)));
        }
        if (!child) {
            close(exec_done[0]);
            close(barrier[1]);
            const auto a = std::to_string(material), b = std::to_string(authority_fd);
            const auto gate = std::to_string(barrier[0]);
            execl(argv[0],
                  argv[0],
                  "child",
                  a.c_str(),
                  b.c_str(),
                  mode.c_str(),
                  gate.c_str(),
                  nullptr);
            const int exec_errno = errno;
            const char* out = reinterpret_cast<const char*>(&exec_errno);
            std::size_t sent = 0;
            while (sent < sizeof exec_errno) {
                const ssize_t n = write(exec_done[1], out + sent, sizeof exec_errno - sent);
                if (n > 0)
                    sent += static_cast<std::size_t>(n);
                else if (n < 0 && errno == EINTR)
                    continue;
                else
                    break;
            }
            _exit(127);
        }
        close(exec_done[1]);
        int exec_errno = 0;
        char* in = reinterpret_cast<char*>(&exec_errno);
        std::size_t got = 0;
        int read_errno = 0;
        while (got < sizeof exec_errno) {
            const ssize_t n = read(exec_done[0], in + got, sizeof exec_errno - got);
            if (n > 0)
                got += static_cast<std::size_t>(n);
            else if (n == 0)
                break;
            else if (errno != EINTR) {
                read_errno = errno;
                break;
            }
        }
        close(exec_done[0]);
        if (got != 0 || read_errno != 0) {
            // Never block on a child that may have exec'd and now waits for the barrier token.
            kill(child, SIGKILL);
            while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {
            }
            if (read_errno != 0)
                throw std::runtime_error("exec pipe read: " +
                                         std::string(std::strerror(read_errno)));
            if (got != sizeof exec_errno)
                throw std::runtime_error("exec pipe: truncated exec errno");
            throw std::runtime_error("exec verifier failed: " +
                                     std::string(std::strerror(exec_errno)));
        }
        // Event proof at EOF: exec completed, so the inherited writer-lock descriptor must be gone
        // from the child. Checked against the live /proc fd table, not inferred from timing.
        if (const auto held = writer_lock_fds(child, root / "writer.lock"); held != 0) {
            kill(child, SIGKILL);
            while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {
            }
            throw std::runtime_error(
                "child still holds writer.lock after exec: " + std::to_string(held) + " fd(s)");
        }
        std::cout << "exec_done_eof child=" << child << " child_writer_lock_fds=0" << std::endl;
        launched = true;
        if (mode == "pid_barrier_early") {
            if (write(barrier[1], "x", 1) != 1)
                throw std::runtime_error("signal");
            wait_child(); // Parent cannot commit process-identity until callback returns.
        }
        return child;
    };
    {
        Ledger ledger(root, adapters);
        auto c = factory.vectors.at("submit_without_case");
        c["case"] =
            parse_strict(test::bytes(std::filesystem::path(SCREEN_FIXTURE_DIR) / "case-v3.json"));
        auto preview = c;
        preview["op"] = "preview";
        preview["request_id"] = "iso-preview";
        preview.erase("preview_sha256");
        const auto plan = ledger.handle(factory.prepare(preview.to_string(), ledger));
        if (!plan.contains("preview_sha256"))
            throw std::runtime_error(plan.to_string());
        c["preview_sha256"] = plan.at("preview_sha256");
        const auto reply = ledger.handle(factory.prepare(c.to_string(), ledger));
        if (!launched || text(reply, "status") != "accepted")
            throw std::runtime_error("real ledger did not launch: " + reply.to_string());
    }
    if (mode != "pid_barrier_early") {
        // Use the production Store recovery/commit path, never hand-write transaction JSON.
        Store recovered(root);
        std::cout << "store_reopen_nonblocking_flock=ok" << std::endl;
        auto state = recovered.reopen();
        bool changed = false;
        if (mode == "pid_mismatch") {
            state["attempt"]["pid"] = static_cast<long>(getpid()); // Real, distinct parent PID.
            changed = true;
        }
        if (mode == "reopen_replay") {
            state["attempt"]["handoff_authorized"] = false;
            changed = true;
        }
        if (mode == "reopen_superseded") {
            state["attempt"]["attempt_no"] = state["attempt"]["attempt_no"].as<int>() + 1;
            state["attempt"]["attempt_id"] = "replacement-fixture";
            changed = true;
        }
        if (mode == "native_digest_inner") {
            std::string raw;
            char buf[4096];
            for (ssize_t n; (n = read(material, buf, sizeof(buf))) > 0;)
                raw.append(buf, static_cast<std::size_t>(n));
            auto m = parse_strict(raw);
            m["native_input_sha256"] = chipcae::jobmgr::sha256_hex("wrong");
            raw = canonical(m);
            state["attempt"]["native_input_sha256"] = m.at("native_input_sha256");
            state["attempt"]["verified_submission_sha256"] = chipcae::jobmgr::sha256_hex(raw);
            if (ftruncate(material, 0) || lseek(material, 0, SEEK_SET) < 0 ||
                write(material, raw.data(), raw.size()) != static_cast<ssize_t>(raw.size()))
                throw std::runtime_error("material fixture");
            changed = true;
        }
        if (changed) {
            state["sequence"] = state["sequence"].as<std::uint64_t>() + 1;
            recovered.commit(state, "iso-authority-fixture");
        }
        if (lseek(material, 0, SEEK_SET) < 0)
            throw std::runtime_error("rewind");
        if (write(barrier[1], "x", 1) != 1)
            throw std::runtime_error("signal");
        wait_child();
    }
    close(material);
    close(authority_fd);
    close(barrier[0]);
    close(barrier[1]);
    std::filesystem::remove_all(root);
    std::cout << mode << ": exec verifier expectation passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
