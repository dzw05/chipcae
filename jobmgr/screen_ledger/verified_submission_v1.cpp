#include "verified_submission_v1.hpp"

#include "canonical.hpp"
#include "chipcae/jobmgr/local_paths.hpp"
#include "process_identity.hpp"

#include <cerrno>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
namespace chipcae::screen::verified_submission_v1 {
namespace {
std::string read_fd(int fd) {
    std::string out;
    char block[4096];
    for (;;) {
        const auto n = read(fd, block, sizeof(block));
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 || out.size() > 8 * 1048576)
            throw std::runtime_error("handoff read");
        if (!n)
            return out;
        out.append(block, static_cast<std::size_t>(n));
    }
}
void require(bool ok) {
    if (!ok)
        throw Rejection("INTEGRITY_FAILED", "file", "handoff", "/handoff", "untrusted submission");
}
Json read_state(int trusted_store_fd) {
    Json state = Json::object();
    std::string previous;
    for (std::uint64_t n = 1;; ++n) {
        const auto name = "transactions/" + std::to_string(n) + ".json";
        const int fd = openat(trusted_store_fd, name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) {
            require(errno == ENOENT);
            break;
        }
        std::string bytes;
        try {
            bytes = read_fd(fd);
        } catch (...) {
            close(fd);
            throw;
        }
        close(fd);
        const auto record = parse_strict(bytes);
        require(text(record, "previous") == previous);
        state = record.at("state");
        require(state.at("sequence").as<std::uint64_t>() == n);
        require(text(record, "state_sha256") == jobmgr::sha256_hex(canonical(state)));
        previous = jobmgr::sha256_hex(bytes);
    }
    return state;
}
} // namespace
VerifiedSubmission receive(int material_fd, int trusted_store_fd) {
    const auto raw = read_fd(material_fd);
    const auto m = parse_strict(raw);
    const auto state = read_state(trusted_store_fd);
    require(state.contains("attempt"));
    const auto& a = state.at("attempt");
    require(a.contains("handoff_authorized") && a.at("handoff_authorized").as<bool>());
    require(text(a, "verified_submission_sha256") == jobmgr::sha256_hex(raw));
    for (const auto* key : {"schema",
                            "project_id",
                            "task_id",
                            "design_id",
                            "request_id",
                            "attempt_id",
                            "generation",
                            "run_id",
                            "input_hash",
                            "command_hash",
                            "process_instance",
                            "intent_sha256",
                            "attempt_no",
                            "native_input_kind",
                            "native_input_sha256",
                            "request_sha256"})
        require(m.at(key) == a.at(key));
    require(text(m, "schema") == "screen/1");
    require(jobmgr::sha256_hex(text(m, "intent_bytes")) == text(m, "intent_sha256"));
    require(jobmgr::sha256_hex(text(m, "request_bytes")) == text(m, "request_sha256"));
    std::string native;
    const auto kind = text(m, "native_input_kind");
    require(kind == "input.native" || kind == "canonical_case_json_legacy");
    if (kind == "input.native") {
        Json command = Json::object();
        command["input.native"] = m.at("native_entry");
        native = native_entry_bytes(command);
    } else {
        native = text(m, "native_bytes");
    }
    if (jobmgr::sha256_hex(native) != text(m, "native_input_sha256"))
        throw Rejection("INTEGRITY_FAILED",
                        "file",
                        "handoff",
                        "/native_input_sha256",
                        "native input digest mismatch");
    return VerifiedSubmission(m, std::move(native));
}
const std::string& require_native_input(const VerifiedSubmission& submission) {
    require(text(submission.fields(), "native_input_kind") == "input.native");
    require(jobmgr::sha256_hex(submission.native_bytes()) ==
            text(submission.fields(), "native_input_sha256"));
    return submission.native_bytes();
}
static void validate_start(const VerifiedSubmission& submission, int trusted_store_fd) {
    const auto state = read_state(trusted_store_fd);
    require(state.contains("attempt"));
    const auto& a = state.at("attempt");
    require(a.contains("handoff_authorized") && a.at("handoff_authorized").as<bool>());
    require(a.contains("pid") && a.at("pid").as<long>() == static_cast<long>(getpid()));
    const auto identity = process_identity(static_cast<long>(getpid()));
    require(a.contains("pid_starttime") && text(a, "pid_starttime") == identity.starttime);
    require(a.contains("pid_boot_id") && text(a, "pid_boot_id") == identity.boot_id);
    for (const auto* key : {"attempt_id",
                            "attempt_no",
                            "process_instance",
                            "native_input_kind",
                            "native_input_sha256"})
        require(a.at(key) == submission.fields().at(key));
}
void authorize_start(const VerifiedSubmission& submission, int trusted_store_fd) {
    const auto state = read_state(trusted_store_fd);
    const auto& a = state.at("attempt");
    require(!a.contains("start_channel_required") || !a.at("start_channel_required").as<bool>());
    validate_start(submission, trusted_store_fd);
}
void authorize_start(const VerifiedSubmission& submission, int trusted_store_fd, int start_fd) {
    require(start_fd >= 0);
    validate_start(submission, trusted_store_fd);
    const char request = 'S';
    require(send(start_fd, &request, 1, MSG_NOSIGNAL) == 1);
    char response = 0;
    require(recv(start_fd, &response, 1, 0) == 1 && response == 'Y');
    validate_start(submission, trusted_store_fd);
    const auto state = read_state(trusted_store_fd);
    require(state.at("attempt").contains("start_authorized") &&
            state.at("attempt").at("start_authorized").as<bool>());
}
} // namespace chipcae::screen::verified_submission_v1
