#include "package.hpp"

#include <chipcae/io/file_sha256.hpp>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>
namespace chipcae::io::screen_receipt {
namespace {
void io(bool good, const char* action) {
    if (!good)
        throw std::system_error(errno, std::generic_category(), action);
}
void sync_path(const fs::path& p, bool directory) {
    int fd = open(p.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | (directory ? O_DIRECTORY : 0));
    io(fd >= 0, "open for sync");
    int rc = fsync(fd), err = errno;
    io(close(fd) == 0, "close");
    if (rc) {
        errno = err;
        io(false, "fsync");
    }
}
void regular(const fs::path& p) {
    struct stat st{};
    require(lstat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_nlink == 1 && st.st_size > 0,
            "expected unique regular file");
}
struct Descriptor {
    int fd;
    explicit Descriptor(int file) : fd(file) { io(fd >= 0, "open controlled file"); }
    ~Descriptor() {
        if (fd >= 0)
            close(fd);
    }
    void finish() {
        int current = fd;
        fd = -1;
        io(close(current) == 0, "close controlled file");
    }
};
void snapshot_file(int parent, const char* name, const fs::path& destination) {
    Descriptor file(openat(parent, name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC));
    struct stat st{};
    require(fstat(file.fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_nlink == 1 && st.st_size > 0,
            "file identity");
    Descriptor out(open(destination.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0400));
    std::array<char, 65536> block;
    for (off_t remain = st.st_size; remain > 0;) {
        auto n = read(file.fd, block.data(), std::min<std::size_t>(remain, block.size()));
        io(n > 0, "short controlled read");
        for (ssize_t offset = 0; offset < n;) {
            auto written = write(out.fd, block.data() + offset, n - offset);
            io(written > 0, "snapshot write");
            offset += written;
        }
        remain -= n;
    }
    struct stat after{};
    require(fstatat(parent, name, &after, AT_SYMLINK_NOFOLLOW) == 0 && st.st_dev == after.st_dev &&
                st.st_ino == after.st_ino && st.st_size == after.st_size && after.st_nlink == 1 &&
                read(file.fd, block.data(), 1) == 0,
            "file changed during read");
    out.finish();
    file.finish();
}
} // namespace
Snapshot::Snapshot(const fs::path& root) {
    std::string pattern = (root.parent_path() / ".read-XXXXXX").string();
    io(mkdtemp(pattern.data()) != nullptr, "private snapshot");
    path = pattern;
    try {
        Descriptor dir(open(root.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        snapshot_file(dir.fd, "receipt.json", path / "receipt.json");
        Descriptor files(
            openat(dir.fd, "artifacts", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        require(fs::create_directory(path / "artifacts"), "private artifacts");
        for (int i = 0; i < 3; ++i) {
            try {
                auto name = fs::path(attachments[i]);
                snapshot_file(files.fd, name.filename().c_str(), path / name);
            } catch (const std::exception& e) {
                throw CodecError(
                    {"INTEGRITY_FAILED", attachments[i], "/files/" + std::to_string(i), e.what()});
            }
        }
        files.finish();
        dir.finish();
        require(std::distance(fs::directory_iterator(root / "artifacts"),
                              fs::directory_iterator{}) == 3,
                "extra artifacts");
    } catch (...) {
        std::error_code ec;
        fs::remove_all(path, ec);
        throw;
    }
}
Snapshot::~Snapshot() {
    std::error_code ec;
    fs::remove_all(path, ec);
}
Publication::Publication(const fs::path& p, std::string id, FaultHook f)
    : root(p), attempt(std::move(id)), hook(std::move(f)) {
    require(is_directory(symlink_status(root)), "attempt directory");
    std::string name = (root / ".screen-XXXXXX").string();
    io(mkdtemp(name.data()) != nullptr, "mkdtemp");
    stage = name;
}
Publication::~Publication() {
    std::error_code ec;
    if (installed && !committed) {
        for (auto name : attachments)
            fs::remove(root / name, ec);
        fs::remove(root / "artifacts", ec);
    }
    fs::remove_all(stage, ec);
}
void Publication::checkpoint(std::string_view point) const {
    if (hook)
        hook(point);
}
void Publication::sync_file(const fs::path& p) const {
    checkpoint("file-sync");
    sync_path(p, false);
}
void Publication::put(const fs::path& p, const std::string& text) const {
    checkpoint("exclusive-create");
    auto fp = fopen(p.c_str(), "wbx");
    io(fp, "exclusive create");
    auto cleanup = [](FILE* f) { fclose(f); };
    std::unique_ptr<FILE, decltype(cleanup)> owner(fp, cleanup);
    checkpoint("write");
    io(fwrite(text.data(), 1, text.size(), fp) == text.size(), "write");
    checkpoint("flush");
    io(fflush(fp) == 0, "flush");
    checkpoint("close");
    io(fclose(owner.release()) == 0, "close");
    sync_file(p);
}
void Publication::stage_case(const Json& input) const {
    auto tmp = stage / "case.tmp";
    auto p = stage / "case.json";
    put(tmp, input.to_string());
    checkpoint("install-no-replace");
    io(link(tmp.c_str(), p.c_str()) == 0, "stage input");
    io(unlink(tmp.c_str()) == 0, "remove temporary");
    checkpoint("directory-sync");
    sync_path(stage, true);
    require(read_document(p) == input, "case snapshot changed");
}
void Publication::install() {
    checkpoint("install-no-replace");
    io(mkdir((root / "artifacts").c_str(), 0700) == 0, "exclusive artifacts");
    installed = true;
    for (auto name : attachments) {
        io(link((stage / name).c_str(), (root / name).c_str()) == 0, "install attachment");
        io(unlink((stage / name).c_str()) == 0, "unlink staged attachment");
    }
    checkpoint("directory-sync");
    sync_path(root / "artifacts", true);
    sync_path(root, true);
}
void Publication::finish(const Json& receipt) {
    auto tmp = stage / "receipt.json";
    put(tmp, receipt.to_string() + "\n");
    auto target = root / "receipt.json";
    checkpoint("install-no-replace");
    io(link(tmp.c_str(), target.c_str()) == 0, "install receipt");
    try {
        io(unlink(tmp.c_str()) == 0, "unlink staged receipt");
        checkpoint("directory-sync");
        sync_path(root, true);
        committed = true;
    } catch (...) {
        unlink(target.c_str());
        throw;
    }
}
Json file_record(const fs::path& root, const std::string& name) {
    auto path = root / name;
    require(is_directory(symlink_status(path.parent_path())), "invalid artifacts directory");
    regular(path);
    auto hash = file_sha256(path);
    require(hash.has_value(), "file hash read failed");
    return Json{jsoncons::json_object_arg,
                {{"name", name}, {"path", name}, {"bytes", hash->bytes}, {"sha256", hash->hex}}};
}
Json read_document(const fs::path& path) {
    regular(path);
    auto size = file_size(path);
    Limits limits;
    limits.json_bytes = 64u << 20;
    require(size <= limits.json_bytes, "document exceeds limit");
    std::ifstream in(path, std::ios::binary);
    std::string bytes(size, '\0');
    require(bool(in.read(bytes.data(), size)) && in.peek() == EOF, "short or changed document");
    return parse_json(bytes, limits);
}
} // namespace chipcae::io::screen_receipt
