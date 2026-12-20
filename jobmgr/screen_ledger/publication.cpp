#include "publication.hpp"

#include "chipcae/jobmgr/local_paths.hpp"
#include "sha256_stream.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
namespace chipcae::screen {
SealedFile seal_file(Store& store,
                     const std::filesystem::path& source,
                     std::string_view destination,
                     std::string_view expected) {
    // Bounded buffering here is intentional until the streaming exclusive sink is implemented.
    // Fail closed rather than allocate arbitrary attachment sizes.
    constexpr std::size_t bound = 1U << 20;
    int fd = open(source.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        throw std::runtime_error("sealed source open failed");
    struct stat before{};
    if (fstat(fd, &before) != 0 || !S_ISREG(before.st_mode) || before.st_nlink != 1 ||
        before.st_size < 0 || static_cast<std::uintmax_t>(before.st_size) > bound) {
        close(fd);
        throw std::runtime_error("source not an exclusive bounded regular file");
    }
    jobmgr::detail::Sha256 hash;
    std::string bytes;
    char block[65536];
    for (;;) {
        const auto n = read(fd, block, sizeof block);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0) {
            close(fd);
            throw std::runtime_error("sealed source read failed");
        }
        if (n == 0)
            break;
        if (bytes.size() + static_cast<std::size_t>(n) > bound) {
            close(fd);
            throw std::runtime_error("sealed source grew beyond bound");
        }
        hash.update(block, static_cast<std::size_t>(n));
        bytes.append(block, static_cast<std::size_t>(n));
    }
    struct stat after{};
    const int rc = fstat(fd, &after);
    const int closed = close(fd);
    if (rc != 0 || closed != 0 || before.st_dev != after.st_dev || before.st_ino != after.st_ino ||
        before.st_size != after.st_size || before.st_mtime != after.st_mtime ||
        before.st_ctime != after.st_ctime)
        throw std::runtime_error("sealed source changed while reading");
    const auto digest = hash.hex_final();
    if (digest != expected)
        throw std::runtime_error("sealed source digest mismatch");
    store.install(destination, bytes, "sealed-copy");
    SealedFile result{std::string(destination), digest, bytes.size()};
    if (!verify_sealed(store, result))
        throw std::runtime_error("sealed readback failed");
    return result;
}
bool verify_sealed(const Store& store, const SealedFile& file) {
    try {
        const auto bytes = store.read(file.name);
        return bytes.size() == file.bytes && jobmgr::sha256_hex(bytes) == file.sha256;
    } catch (const std::exception&) {
        return false;
    }
}
} // namespace chipcae::screen
