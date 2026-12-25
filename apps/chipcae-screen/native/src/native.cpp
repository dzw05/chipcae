#include "native.hpp"

#include <cerrno>
#include <ctime>
#include <fcntl.h>
#include <iomanip>
#include <jsoncons/json.hpp>
#include <openssl/evp.h>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>

namespace chipcae::screen::native_v1 {
using json = jsoncons::json;
std::string solve_product(const std::filesystem::path&, const std::filesystem::path&);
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
std::string hash(const std::string& s) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int size = 0;
    if (EVP_Digest(s.data(), s.size(), digest, &size, EVP_sha256(), nullptr) != 1)
        throw std::runtime_error("SHA256 failed");
    std::ostringstream out;
    for (unsigned int i = 0; i < size; ++i)
        out << std::hex << std::setw(2) << std::setfill('0') << unsigned(digest[i]);
    return out.str();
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
                            "command_hash"})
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
            auto start = b;
            start["event"] = "native_solve_started";
            start["pid"] = static_cast<int64_t>(::getpid());
            timespec ts{};
            check(::clock_gettime(CLOCK_MONOTONIC, &ts) == 0, "process clock");
            start["process_instance"] = std::to_string(::getpid()) + ":" +
                                        std::to_string(ts.tv_sec) + ":" +
                                        std::to_string(ts.tv_nsec);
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
            // 待裁：位置需移进 struct_thermal 内部钩子，白名单外；不计正式通过。
            check(::mkdirat(dir.value, "artifacts", 0700) == 0, "artifacts mkdir");
            const auto csv =
                solve_product(attempt / "input.native", attempt / "artifacts/field.native");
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
