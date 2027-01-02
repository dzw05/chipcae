#include "store.hpp"

#include "canonical.hpp"
#include "chipcae/jobmgr/local_paths.hpp"
#include "sha256_stream.hpp"

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <fstream>
#include <sys/file.h>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
namespace chipcae::screen {
namespace {
void check(bool ok, std::string_view operation) {
    if (!ok)
        throw std::system_error(
            errno ? errno : EIO, std::generic_category(), std::string(operation));
}
void sync_directory(const std::filesystem::path& p) {
    const int fd = open(p.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    check(fd >= 0, "open directory");
    const int synced = fsync(fd);
    const int closed = close(fd);
    check(synced == 0 && closed == 0, "sync/close directory");
}
void durable_directory(const std::filesystem::path& p) {
    if (p.empty())
        return;
    struct stat st{};
    if (lstat(p.c_str(), &st) == 0) {
        check(S_ISDIR(st.st_mode), "directory type");
        return;
    }
    check(errno == ENOENT, "stat directory");
    durable_directory(p.parent_path());
    check(mkdir(p.c_str(), 0700) == 0, "mkdir");
    sync_directory(p);
    sync_directory(p.parent_path().empty() ? "." : p.parent_path());
}
} // namespace
Store::Store(std::filesystem::path root, FaultHook fault)
    : root_(std::filesystem::absolute(root)), fault_(std::move(fault)) {
    durable_directory(root_);
    lock_ = open((root_ / "writer.lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    check(lock_ >= 0, "writer lock open");
    if (flock(lock_, LOCK_EX | LOCK_NB) != 0) {
        const int saved = errno;
        close(lock_);
        lock_ = -1;
        errno = saved;
        check(false, "writer already held");
    }
    try {
        sync_directory(root_);
        durable_directory(root_ / "transactions");
        durable_directory(root_ / "objects");
        // A dead writer can leave the temporary hard link after installing an object.
        // Recover only our staging entries, under the exclusive writer lock.
        for (const auto* directory : {"transactions", "objects"}) {
            for (const auto& entry :
                 std::filesystem::recursive_directory_iterator(root_ / directory)) {
                if (entry.path().filename().string().starts_with(".stage-") &&
                    entry.symlink_status().type() == std::filesystem::file_type::regular) {
                    check(unlink(entry.path().c_str()) == 0, "recover staging link");
                    sync_directory(entry.path().parent_path());
                }
            }
        }
    } catch (...) {
        close(lock_);
        lock_ = -1;
        throw;
    }
}
Store::~Store() {
    if (lock_ >= 0)
        close(lock_);
}
void Store::point(std::string_view b, std::string_view op) const {
    if (fault_)
        fault_(b, op);
}
void Store::install(std::string_view relative, std::string_view bytes, std::string_view boundary) {
    if (uncertain_)
        throw std::runtime_error("store requires reopen after uncertain installation");
    install_stream(relative, [&](const Sink& sink) { sink(bytes); }, boundary);
}
void Store::install_stream(std::string_view relative,
                           const Producer& produce,
                           std::string_view boundary) {
    if (uncertain_)
        throw std::runtime_error("store requires reopen after uncertain installation");
    jobmgr::check_snapshot_ref(relative);
    if (relative.empty() || std::filesystem::path(relative).filename().empty())
        throw std::runtime_error("empty object reference");
    const auto destination = root_ / relative;
    durable_directory(destination.parent_path());
    const auto temp = destination.parent_path() / (".stage-" + jobmgr::make_run_id());
    int fd = open(temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0400);
    check(fd >= 0, "exclusive temporary open");
    bool installed = false;
    try {
        produce([&](std::string_view bytes) {
            while (!bytes.empty()) {
                point(boundary, "short-write");
                const auto n =
                    write(fd, bytes.data(), std::min<std::size_t>(bytes.size(), 1U << 20));
                if (n < 0 && errno == EINTR)
                    continue;
                check(n > 0, "write");
                bytes.remove_prefix(static_cast<std::size_t>(n));
            }
        });
        point(boundary, "file-sync");
        check(fsync(fd) == 0, "file sync");
        point(boundary, "close");
        const int rc = close(fd);
        fd = -1;
        check(rc == 0, "file close");
        point(boundary, "exclusive-install");
        check(link(temp.c_str(), destination.c_str()) == 0, "non-overwriting installation");
        installed = true;
        check(unlink(temp.c_str()) == 0, "remove temporary link");
        point(boundary, "directory-sync");
        sync_directory(destination.parent_path());
        point(boundary, "process-death");
    } catch (...) {
        if (fd >= 0)
            close(fd);
        unlink(temp.c_str());
        if (installed)
            uncertain_ = true;
        throw;
    }
}
std::string Store::read(std::string_view relative) const {
    jobmgr::check_snapshot_ref(relative);
    const int fd = open((root_ / relative).c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    check(fd >= 0, "read open");
    struct stat st{};
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1) {
        close(fd);
        throw std::runtime_error("nonexclusive regular object required");
    }
    std::string out;
    char b[65536];
    for (;;) {
        const auto n = ::read(fd, b, sizeof b);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0) {
            close(fd);
            check(false, "read");
        }
        if (n == 0)
            break;
        out.append(b, static_cast<std::size_t>(n));
    }
    check(close(fd) == 0, "read close");
    return out;
}
bool Store::verify(std::string_view relative,
                   std::uintmax_t expected_bytes,
                   std::string_view expected_hash) const {
    jobmgr::check_snapshot_ref(relative);
    const int fd = open((root_ / relative).c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return false;
    struct stat before{};
    bool valid = fstat(fd, &before) == 0 && S_ISREG(before.st_mode) && before.st_nlink == 1 &&
                 before.st_size >= 0 &&
                 static_cast<std::uintmax_t>(before.st_size) == expected_bytes;
    jobmgr::detail::Sha256 hash;
    std::uintmax_t bytes = 0;
    char block[65536];
    while (valid) {
        const auto n = ::read(fd, block, sizeof block);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0) {
            valid = false;
            break;
        }
        if (n == 0)
            break;
        const auto count = static_cast<std::size_t>(n);
        if (bytes > expected_bytes || count > expected_bytes - bytes) {
            valid = false;
            break;
        }
        bytes += count;
        hash.update(block, count);
    }
    struct stat after{};
    const bool unchanged = fstat(fd, &after) == 0 && before.st_dev == after.st_dev &&
                           before.st_ino == after.st_ino && before.st_size == after.st_size &&
                           before.st_mtime == after.st_mtime && before.st_ctime == after.st_ctime;
    const auto closed = close(fd);
    return valid && unchanged && closed == 0 && bytes == expected_bytes &&
           hash.hex_final() == expected_hash;
}
Json Store::reopen() const {
    std::vector<std::pair<std::uint64_t, std::string>> records;
    for (const auto& e : std::filesystem::directory_iterator(root_ / "transactions")) {
        const auto name = e.path().filename().string();
        if (name.starts_with('.'))
            continue;
        if (!name.ends_with(".json"))
            throw std::runtime_error("unknown transaction record");
        const auto index = std::stoull(name.substr(0, name.size() - 5));
        if (std::to_string(index) + ".json" != name)
            throw std::runtime_error("noncanonical transaction name");
        records.emplace_back(index, name);
    }
    std::sort(records.begin(), records.end());
    Json state = Json::object();
    std::string previous;
    std::uint64_t sequence = 0;
    for (const auto& [index, name] : records) {
        if (index != ++sequence)
            throw std::runtime_error("transaction sequence gap");
        const auto raw = read("transactions/" + name);
        const auto record = parse_strict(raw);
        if (text(record, "previous") != previous ||
            text(record, "state_sha256") != jobmgr::sha256_hex(canonical(record.at("state"))))
            throw std::runtime_error("transaction integrity failure");
        state = record.at("state");
        if (state.at("sequence").as<std::uint64_t>() != sequence)
            throw std::runtime_error("transaction sequence mismatch");
        previous = jobmgr::sha256_hex(raw);
    }
    return state;
}
void Store::commit(const Json& state, std::string_view boundary) {
    const auto n = state.at("sequence").as<std::uint64_t>();
    Json record = Json::object();
    record["previous"] =
        n > 1 ? jobmgr::sha256_hex(read("transactions/" + std::to_string(n - 1) + ".json")) : "";
    record["state"] = state;
    record["state_sha256"] = jobmgr::sha256_hex(canonical(state));
    install("transactions/" + std::to_string(n) + ".json", canonical(record), boundary);
}
} // namespace chipcae::screen
