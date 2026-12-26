#include "native.hpp"

#include "product_adapter.hpp"

#include <cerrno>
#include <chipcae/io/file_sha256.hpp>
#include <ctime>
#include <fcntl.h>
#include <jsoncons/json.hpp>
#include <stdexcept>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>

namespace chipcae::screen::native_v1 {
using json = jsoncons::json;
namespace {
void check(bool ok, const char* what) {
    if (!ok)
        throw std::system_error(errno, std::generic_category(), what);
}
struct Fd {
    int value;
    explicit Fd(int v) : value(v) { check(v >= 0, "open"); }
    ~Fd() {
        if (value >= 0)
            ::close(value);
    }
    void close() {
        int v = value;
        value = -1;
        check(::close(v) == 0, "close");
    }
};
std::string read_input(int dir) {
    // NONBLOCK prevents a substituted FIFO from hanging before the fstat check.
    Fd input(::openat(dir, "input.native", O_RDONLY | O_NOFOLLOW | O_NONBLOCK));
    struct stat st{};
    check(::fstat(input.value, &st) == 0, "input fstat");
    if (!S_ISREG(st.st_mode) || st.st_size < 0 ||
        static_cast<std::uintmax_t>(st.st_size) > max_input_bytes)
        throw std::invalid_argument("expected bounded regular input");
    std::string bytes(static_cast<std::size_t>(st.st_size), '\0');
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto n = ::read(input.value, bytes.data() + offset, bytes.size() - offset);
        if (n < 0 && errno == EINTR)
            continue;
        check(n > 0, "input short read");
        offset += static_cast<std::size_t>(n);
    }
    char extra;
    ssize_t n;
    do {
        n = ::read(input.value, &extra, 1);
    } while (n < 0 && errno == EINTR);
    check(n >= 0, "input read");
    if (n != 0)
        throw std::invalid_argument("input grew while reading");
    return bytes;
}
std::string hash(const std::string& s) {
    chipcae::io::file_sha256_detail::Sha256 digest;
    digest.update(s.data(), s.size());
    return digest.hex_final();
}
void install(int dir, const std::string& name, const std::string& bytes, const Preparation& p) {
    // O_EXCL also preserves temporary files from an interrupted operation.
    const auto tmp = "." + name + ".tmp";
    Fd file(::openat(dir, tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0400));
    size_t offset = 0;
    while (offset < bytes.size()) {
        auto n = ::write(file.value, bytes.data() + offset, bytes.size() - offset);
        if (n < 0 && errno == EINTR)
            continue;
        check(n > 0, "write");
        offset += static_cast<size_t>(n);
    }
    if (p.persistence_checkpoint)
        p.persistence_checkpoint(name + ":file_fsync");
    check(::fsync(file.value) == 0, "file fsync");
    file.close();
    check(::linkat(dir, tmp.c_str(), dir, name.c_str(), 0) == 0, "exclusive install");
    check(::unlinkat(dir, tmp.c_str(), 0) == 0, "unlink temporary");
    if (p.persistence_checkpoint)
        p.persistence_checkpoint(name + ":directory_fsync");
    check(::fsync(dir) == 0, "directory fsync");
}
json claim_binding(const Preparation& p) {
    auto b = json::parse(p.binding_json);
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
                            "intent_sha256"})
        if (!b.contains(key) || !b[key].is_string() || b[key].as<std::string>().empty())
            throw std::invalid_argument("missing string identity");
    if (!b.contains("attempt_no") || !b["attempt_no"].is_uint64() ||
        b["attempt_no"].as<uint64_t>() == 0)
        throw std::invalid_argument("invalid attempt_no");
    return b;
}
} // namespace
std::string capabilities() {
    return R"({"methods":[{"method":"cc_struct_tpfa/1","method_version":"1","limits":{"mesh_cells":1000000},"tensor_kinds":["scalar","diag3"],"resolution_modes":["global_structured"],"checker_lock_sha256":null}],"dispatchable":false,"error":"UNSUPPORTED"})";
}
bool execute(const std::filesystem::path&) {
    return false;
}
bool execute_preparation(const std::filesystem::path& attempt, const Preparation& p) {
    try {
        Fd dir(::open(attempt.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW));
        Fd claim(
            ::openat(dir.value, ".native-claim", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0400));
        check(::fsync(claim.value) == 0, "claim fsync");
        claim.close();
        check(::fsync(dir.value) == 0, "claim directory fsync");
        try {
            for (const char* name : {"native-start.json",
                                     "native-start.synced",
                                     "receipt.json",
                                     "failure.json",
                                     "artifacts"}) {
                struct stat st{};
                if (::fstatat(dir.value, name, &st, AT_SYMLINK_NOFOLLOW) == 0)
                    throw std::runtime_error("output already exists");
                check(errno == ENOENT, "output preflight");
            }
            auto b = claim_binding(p);
            auto input = read_input(dir.value);
            // input_hash is the typed input identity, not a digest of raw bytes.
            // The trusted handoff already carries the separate raw-byte digest.
            if (!b.contains("native_input_sha256") || !b["native_input_sha256"].is_string() ||
                hash(input) != b["native_input_sha256"].as<std::string>())
                throw std::invalid_argument("native_input_sha256 mismatch");
            auto product = parse_product(std::move(input));
            auto start = b;
            start["event"] = "native_solve_started";
            start["pid"] = static_cast<int64_t>(::getpid());
            start["solver_version"] = "struct_thermal-main-product/1";
            const auto now = std::time(nullptr);
            std::tm utc{};
            check(::gmtime_r(&now, &utc) != nullptr, "UTC");
            char time[32];
            check(std::strftime(time, sizeof(time), "%Y-%m-%dT%H:%M:%SZ", &utc) > 0, "UTC format");
            start["time_utc"] = std::string(time);
            auto bytes = start.to_string();
            install(dir.value, "native-start.json", bytes, p);
            auto synced = b;
            synced["pid"] = start["pid"];
            synced["process_instance"] = start["process_instance"];
            synced["start_sha256"] = hash(bytes);
            install(dir.value, "native-start.synced", synced.to_string(), p);
            check(::mkdirat(dir.value, "artifacts", 0700) == 0, "artifacts mkdir");
            const auto csv = product->solve(attempt / "artifacts/field.native");
            Fd artifacts(::openat(dir.value, "artifacts", O_RDONLY | O_DIRECTORY | O_NOFOLLOW));
            Fd field(::openat(artifacts.value, "field.native", O_RDONLY | O_NOFOLLOW));
            check(::fsync(field.value) == 0, "field fsync");
            field.close();
            install(artifacts.value, "dies.csv", csv, p);
            artifacts.close();
            auto receipt = b;
            receipt["native_calls"] = 1;
            receipt["start_sha256"] = hash(bytes);
            receipt["eligible"] = false;
            receipt["preparation_only"] = true;
            install(dir.value, "receipt.json", receipt.to_string(), p);
            return true;
        } catch (const std::exception& e) {
            json failure;
            failure["error"] = "EXECUTION_FAILED";
            failure["message"] = e.what();
            failure["call_state"] = "CALL_UNKNOWN";
            install(dir.value, "failure.json", failure.to_string(), {});
            return false;
        }
    } catch (...) {
        return false;
    }
}
} // namespace chipcae::screen::native_v1
