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
    int fd = open(source.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        throw std::runtime_error("sealed source open failed");
    struct stat before{};
    if (fstat(fd, &before) != 0 || !S_ISREG(before.st_mode) || before.st_nlink != 1 ||
        before.st_size < 0) {
        close(fd);
        throw std::runtime_error("source not an exclusive regular file");
    }
    jobmgr::detail::Sha256 hash;
    std::uintmax_t bytes = 0;
    try {
        store.install_stream(
            destination,
            [&](const Store::Sink& sink) {
                char block[65536];
                for (;;) {
                    const auto n = read(fd, block, sizeof block);
                    if (n < 0 && errno == EINTR)
                        continue;
                    if (n < 0)
                        throw std::runtime_error("sealed source read failed");
                    if (n == 0)
                        break;
                    const auto count = static_cast<std::size_t>(n);
                    if (bytes > static_cast<std::uintmax_t>(before.st_size) ||
                        count > static_cast<std::uintmax_t>(before.st_size) - bytes)
                        throw std::runtime_error("sealed source grew while reading");
                    bytes += count;
                    hash.update(block, count);
                    sink(std::string_view(block, count));
                }
                struct stat after{};
                const int rc = fstat(fd, &after);
                const int closing = fd;
                fd = -1;
                const int closed = close(closing);
                if (rc != 0 || closed != 0 || before.st_dev != after.st_dev ||
                    before.st_ino != after.st_ino || before.st_size != after.st_size ||
                    before.st_mtime != after.st_mtime || before.st_ctime != after.st_ctime ||
                    bytes != static_cast<std::uintmax_t>(before.st_size))
                    throw std::runtime_error("sealed source changed while reading");
                if (hash.hex_final() != expected)
                    throw std::runtime_error("sealed source digest mismatch");
            },
            "sealed-copy");
    } catch (...) {
        if (fd >= 0)
            close(fd);
        throw;
    }
    SealedFile result{std::string(destination), std::string(expected), bytes};
    if (!verify_sealed(store, result))
        throw std::runtime_error("sealed readback failed");
    return result;
}
bool verify_sealed(const Store& store, const SealedFile& file) {
    try {
        return store.verify(file.name, file.bytes, file.sha256);
    } catch (const std::exception&) {
        return false;
    }
}
} // namespace chipcae::screen
