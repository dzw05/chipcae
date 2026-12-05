// Preinclude system headers so substitutions affect only the private helper.
#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <utility>

namespace {
void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}
enum class ReadMode { normal, interrupted_short, failed, exception };
struct IoControl {
    ReadMode mode = ReadMode::normal;
    bool interrupt_open = false;
    int opens = 0, reads = 0, closes = 0, eof = 0;
    std::uint64_t bytes = 0;
    void* buffer = nullptr;
} io;
int intercepted_open(const char* path, int flags) {
    ++io.opens;
    require(flags == (O_RDONLY | O_CLOEXEC), "sidecar must open read-only with close-on-exec");
    if (io.interrupt_open && io.opens == 1) {
        errno = EINTR;
        return -1;
    }
    const int fd = ::open(path, flags);
    if (fd >= 0)
        require((::fcntl(fd, F_GETFD) & FD_CLOEXEC) != 0, "descriptor lacks close-on-exec");
    return fd;
}
ssize_t intercepted_read(int fd, void* buffer, std::size_t count) {
    ++io.reads;
    require(count > 0 && count <= (std::size_t{1} << 20), "read exceeds 1 MiB capacity");
    if (!io.buffer)
        io.buffer = buffer;
    require(buffer == io.buffer, "all reads must reuse one buffer");
    if (io.mode != ReadMode::normal) {
        if (io.reads == 1) {
            errno = EINTR;
            return -1;
        }
        if (io.reads == 3 && io.mode == ReadMode::failed) {
            errno = EIO;
            return -1;
        }
        if (io.reads == 3 && io.mode == ReadMode::exception)
            throw std::runtime_error("injected read exception");
        count = std::min(count, static_cast<std::size_t>(io.reads % 65 + 1));
    }
    const auto result = ::read(fd, buffer, count);
    if (result > 0)
        io.bytes += static_cast<std::uint64_t>(result);
    else if (result == 0)
        ++io.eof;
    return result;
}
int intercepted_close(int fd) {
    ++io.closes;
    return ::close(fd);
}
} // namespace

#define open intercepted_open
#define read intercepted_read
#define close intercepted_close
#include "../../../kernel/src/file_sha256.hpp"
#undef close
#undef read
#undef open

#include "../../../schema/src/sha256.hpp"

namespace {
namespace fs = std::filesystem;
namespace subject = chipcae::importer::detail;
struct TempDir {
    fs::path path;
    TempDir() {
        auto pattern = (fs::temp_directory_path() / "kswh-hash-XXXXXX").string();
        require(::mkdtemp(pattern.data()) != nullptr, "mkdtemp failed");
        path = pattern;
    }
    ~TempDir() {
        std::error_code error;
        fs::remove_all(path, error);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};
void write_bytes(const fs::path& path, const std::string& data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    out.close();
    require(bool(out), "fixture write failed");
}
void check_hex(const std::string& hex, const std::string& expected) {
    require(hex == expected, "SHA-256 mismatch");
    require(
        hex.size() == 64 &&
            std::all_of(hex.begin(),
                        hex.end(),
                        [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }),
        "digest must contain 64 lowercase hex characters");
}
void streaming(const std::string& data, const std::string& expected) {
    subject::Sha256Stream once;
    once.update(nullptr, 0);
    once.update(data.data(), data.size());
    check_hex(once.hex_final(), expected);
    for (const std::size_t chunk : {1u, 63u, 64u, 65u, 4096u}) {
        subject::Sha256Stream stream;
        stream.update(nullptr, 0);
        for (std::size_t offset = 0; offset < data.size();) {
            const auto count = std::min(chunk, data.size() - offset);
            stream.update(data.data() + offset, count);
            stream.update(nullptr, 0);
            offset += count;
        }
        check_hex(stream.hex_final(), expected);
    }
}
void file_digest(const fs::path& path, const std::string& data, const std::string& expected) {
    write_bytes(path, data);
    io = {};
    subject::FileDigestError error{};
    const auto digest = subject::file_sha256(path, &error);
    require(digest.has_value(), "regular file must hash successfully");
    require(digest->bytes == data.size() && digest->bytes == fs::file_size(path),
            "digest byte count must equal input length and file size");
    require(io.bytes == digest->bytes && io.eof == 1 && io.closes == 1,
            "read once through EOF and close the descriptor");
    check_hex(digest->sha256, expected);
}
void correctness(const fs::path& path) {
    for (const std::size_t size :
         {0u, 1u, 55u, 56u, 63u, 64u, 65u, 119u, 120u, 1048575u, 1048576u, 1048577u, 3145745u}) {
        std::mt19937_64 rng(20261127);
        std::string data(size, '\0');
        for (auto& byte : data)
            byte = std::bit_cast<char>(static_cast<unsigned char>(rng() & 0xffu));
        const auto expected = chipcae::mesh::sha256(data);
        file_digest(path, data, expected);
        streaming(data, expected);
    }
    const std::array<std::pair<std::string, std::string>, 3> vectors{{
        {"", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
        {"abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
        {std::string(1000000, 'a'),
         "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"},
    }};
    for (const auto& [data, expected] : vectors) {
        file_digest(path, data, expected);
        streaming(data, expected);
    }
    std::cout << "PASS: boundary lengths, byte counts, NIST vectors and streaming partitions\n";
}
void errors_and_interruption(const fs::path& dir) {
    auto error = subject::FileDigestError::read_failed;
    io = {};
    require(!subject::file_sha256(dir / "missing", &error), "missing path must fail");
    require(error == subject::FileDigestError::open_failed && io.closes == 0,
            "missing path must set open_failed");
    require(!subject::file_sha256(dir / "missing", nullptr), "null error pointer on open failure");
    io = {};
    error = subject::FileDigestError::open_failed;
    require(!subject::file_sha256(dir, &error), "directory must fail");
    require(error == subject::FileDigestError::read_failed && io.closes == 1,
            "directory must set read_failed and close the descriptor");
    io = {};
    require(!subject::file_sha256(dir, nullptr), "null error pointer on directory read failure");

    const auto path = dir / "short-reads.bin";
    const std::string data(65537, 'x');
    write_bytes(path, data);
    io = {};
    io.interrupt_open = true;
    io.mode = ReadMode::interrupted_short;
    const auto digest = subject::file_sha256(path, nullptr);
    require(digest.has_value(), "EINTR and short reads must succeed");
    check_hex(digest->sha256, chipcae::mesh::sha256(data));
    require(digest->bytes == data.size() && digest->bytes == fs::file_size(path) &&
                io.bytes == data.size() && io.opens == 2 && io.reads > 3 && io.eof == 1 &&
                io.closes == 1,
            "retry interrupted open/read and consume every positive short read until EOF");
    for (const bool null_error : {false, true}) {
        io = {};
        io.mode = ReadMode::failed;
        error = subject::FileDigestError::open_failed;
        require(!subject::file_sha256(path, null_error ? nullptr : &error), "EIO must fail");
        require((null_error || error == subject::FileDigestError::read_failed) && io.bytes > 0 &&
                    io.eof == 0 && io.closes == 1,
                "partial read followed by EIO must fail and close");
    }
    io = {};
    io.mode = ReadMode::exception;
    bool threw = false;
    try {
        (void)subject::file_sha256(path, nullptr);
    } catch (const std::runtime_error& e) {
        threw = std::string(e.what()) == "injected read exception";
    }
    require(threw && io.closes == 1, "exception must release the descriptor");
    std::cout
        << "PASS: open/read errors, EINTR, short reads, reusable buffer and descriptor cleanup\n";
}
} // namespace

int main() {
    try {
        TempDir tmp;
        correctness(tmp.path / "fixture.bin");
        errors_and_interruption(tmp.path);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
