// Include the future public header first to check that it is self-contained.
#if __has_include("chipcae/io/file_sha256.hpp")
#include "chipcae/io/file_sha256.hpp"
#define IOFSHA_HAS_PRODUCTION_HEADER 1
#else
#define IOFSHA_HAS_PRODUCTION_HEADER 0
#endif

#include "../../../schema/src/sha256.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <optional>
#include <random>
#include <spawn.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>

extern char** environ;

#if !IOFSHA_HAS_PRODUCTION_HEADER
// TEST-FIRST ONLY: model the current pipeline's whole-read path. This is deliberately
// not a streaming implementation; M1 must reject it numerically. Remove on implementation.
namespace whole_read_baseline {
inline constexpr std::size_t kFileSha256Chunk = std::size_t{1} << 20;
struct FileSha256 {
    std::string hex;
    std::uint64_t bytes = 0;
};
enum class FileSha256Error { open_failed, read_failed };
std::optional<FileSha256> file_sha256(const std::filesystem::path& path,
                                      FileSha256Error* error = nullptr) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (error)
            *error = FileSha256Error::open_failed;
        return std::nullopt;
    }
    try {
        const std::string bytes{std::istreambuf_iterator<char>(in), {}};
        if (!in.bad())
            return FileSha256{chipcae::mesh::sha256(bytes), bytes.size()};
    } catch (const std::ios_base::failure&) {
    }
    if (error)
        *error = FileSha256Error::read_failed;
    return std::nullopt;
}
} // namespace whole_read_baseline
namespace subject = whole_read_baseline;
#else
namespace subject = chipcae::io;
#endif

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
constexpr std::uint64_t seed = 20261202;
constexpr std::uint64_t large_size = 67108864;
constexpr std::size_t fixture_chunk = 64 * 1024;

void require(bool ok, const std::string& why) {
    if (!ok)
        throw std::runtime_error(why);
}
struct TempDir {
    fs::path path;
    TempDir() {
        auto pattern = (fs::temp_directory_path() / "iofsha-XXXXXX").string();
        require(::mkdtemp(pattern.data()) != nullptr, "mkdtemp failed");
        path = pattern;
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};
char next_byte(std::mt19937_64& rng) {
    // Exactly the low eight bits of each output, including bytes above 0x7f.
    return std::bit_cast<char>(static_cast<unsigned char>(rng() & 0xffu));
}
bool lowercase_digest(const std::string& hex) {
    return hex.size() == 64 && std::all_of(hex.begin(), hex.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}
void check_digest(const subject::FileSha256& result,
                  std::uint64_t size,
                  const std::string& expected) {
    require(result.bytes == size, "hashed byte count differs: " + std::to_string(size));
    require(lowercase_digest(result.hex), "digest must contain 64 lowercase hexadecimal digits");
    require(result.hex == expected, "SHA-256 differs at size " + std::to_string(size));
}
void write_bytes(const fs::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    require(bool(out), "fixture write failed");
}
void correctness() {
    TempDir tmp;
    const auto path = tmp.path / "bytes.bin";
    for (std::size_t size :
         {0u, 1u, 55u, 56u, 63u, 64u, 65u, 119u, 120u, 1048575u, 1048576u, 1048577u, 3145745u}) {
        std::mt19937_64 rng(seed);
        std::string bytes(size, '\0');
        for (auto& byte : bytes)
            byte = next_byte(rng);
        write_bytes(path, bytes);
        auto error = subject::FileSha256Error::read_failed;
        const auto result = subject::file_sha256(path, &error);
        require(result.has_value(), "valid file hash failed at size " + std::to_string(size));
        check_digest(*result, size, chipcae::mesh::sha256(bytes));
        require(error == subject::FileSha256Error::read_failed,
                "success must leave optional error output unchanged");
    }
    const std::array<std::pair<std::string, std::string>, 3> vectors{{
        {"", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
        {"abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
        {std::string(1000000, 'a'),
         "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"},
    }};
    for (const auto& [bytes, expected] : vectors) {
        write_bytes(path, bytes);
        const auto result = subject::file_sha256(path);
        require(result.has_value(), "NIST vector hash failed");
        check_digest(*result, bytes.size(), expected);
    }
    const auto missing = tmp.path / "missing.bin";
    auto error = subject::FileSha256Error::read_failed;
    require(!subject::file_sha256(missing, &error), "missing path must fail");
    require(error == subject::FileSha256Error::open_failed, "missing path must set open_failed");
    require(!subject::file_sha256(missing), "missing path with default error pointer must fail");
    error = subject::FileSha256Error::open_failed;
    require(!subject::file_sha256(tmp.path, &error), "directory must fail");
    require(error == subject::FileSha256Error::open_failed ||
                error == subject::FileSha256Error::read_failed,
            "directory must set open_failed or read_failed");
    require(!subject::file_sha256(tmp.path), "directory with default error pointer must fail");
    std::cout << "correctness: all boundary lengths, NIST vectors and file failures passed\n";
}

// Keep the reference read identical to pipeline.cpp's file_bytes implementation.
std::string file_bytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
subject::FileSha256 reference(const fs::path& path) {
    const auto bytes = file_bytes(path);
    return {chipcae::mesh::sha256(bytes), bytes.size()};
}
void generate(const fs::path& path) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    std::array<char, fixture_chunk> buffer{};
    std::mt19937_64 rng(seed);
    for (std::uint64_t written = 0; written < large_size; written += buffer.size()) {
        for (auto& byte : buffer)
            byte = next_byte(rng);
        out.write(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    }
    out.close();
    require(bool(out), "large fixture write failed");
    require(fs::file_size(path) == large_size, "large fixture size differs");
}
void warm(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    require(bool(in), "cannot warm fixture");
    std::array<char, fixture_chunk> buffer{};
    std::uint64_t count = 0;
    do {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        count += static_cast<std::uint64_t>(in.gcount());
    } while (in);
    require(in.eof() && !in.bad() && count == large_size, "fixture warm read failed");
}
long rss_kib() {
    rusage usage{};
    require(::getrusage(RUSAGE_SELF, &usage) == 0, "getrusage failed");
#if defined(__APPLE__)
    return usage.ru_maxrss / 1024;
#else
    return usage.ru_maxrss;
#endif
}
int rss_worker(std::string_view mode, const fs::path& path) {
    require(mode == "stream" || mode == "reference", "invalid worker mode");
    const auto before = rss_kib();
    // Workers generate no fixture and perform exactly one selected hash operation.
    const auto result =
        mode == "stream" ? subject::file_sha256(path) : std::optional{reference(path)};
    const auto after = rss_kib();
    require(result.has_value(), "RSS worker hash failed");
    require(after >= before, "RSS high-water mark decreased");
    std::cout << before << ' ' << after << ' ' << result->bytes << ' ' << result->hex << '\n';
    return 0;
}
class Fd {
public:
    explicit Fd(int fd) : fd_(fd) {}
    ~Fd() { close(); }
    int get() const { return fd_; }
    void close() {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;

private:
    int fd_;
};
struct SpawnActions {
    posix_spawn_file_actions_t value{};
    SpawnActions() {
        require(posix_spawn_file_actions_init(&value) == 0, "spawn actions init failed");
    }
    ~SpawnActions() { posix_spawn_file_actions_destroy(&value); }
    SpawnActions(const SpawnActions&) = delete;
    SpawnActions& operator=(const SpawnActions&) = delete;
};
struct Rss {
    long before = -1;
    long after = -1;
    subject::FileSha256 result;
    long delta() const { return after - before; }
};
Rss child_measure(const fs::path& executable, const fs::path& path, const std::string& mode) {
    int fds[2];
    require(::pipe(fds) == 0, "pipe failed");
    Fd input(fds[0]), output(fds[1]);
    SpawnActions actions;
    require(posix_spawn_file_actions_adddup2(&actions.value, output.get(), STDOUT_FILENO) == 0 &&
                posix_spawn_file_actions_addclose(&actions.value, input.get()) == 0 &&
                posix_spawn_file_actions_addclose(&actions.value, output.get()) == 0,
            "spawn actions setup failed");
    std::array<std::string, 4> args{executable.string(), "rss_worker", mode, path.string()};
    std::array<char*, 5> argv{};
    for (std::size_t i = 0; i < args.size(); ++i)
        argv[i] = args[i].data();
    pid_t pid{};
    const int error = posix_spawn(&pid, argv[0], &actions.value, nullptr, argv.data(), environ);
    require(error == 0, "posix_spawn failed: " + std::to_string(error));
    output.close();
    std::string message;
    std::array<char, 256> buffer{};
    bool read_ok = true;
    for (;;) {
        const auto count = ::read(input.get(), buffer.data(), buffer.size());
        if (count < 0 && errno == EINTR)
            continue;
        if (count < 0) {
            read_ok = false;
            break;
        }
        if (count == 0)
            break;
        message.append(buffer.data(), static_cast<std::size_t>(count));
    }
    int status{};
    pid_t waited;
    do {
        waited = ::waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);
    require(waited == pid, "waitpid failed");
    require(WIFEXITED(status) && WEXITSTATUS(status) == 0, "RSS worker failed: " + message);
    require(read_ok, "RSS pipe read failed");
    Rss measurement;
    std::istringstream parse(message);
    require(bool(parse >> measurement.before >> measurement.after >> measurement.result.bytes >>
                 measurement.result.hex) &&
                measurement.before >= 0 && measurement.after >= measurement.before,
            "invalid worker measurement: " + message);
    parse >> std::ws;
    require(parse.eof(), "extra worker output: " + message);
    return measurement;
}
fs::path self_path(const char* argv0) {
    const fs::path path(argv0);
    if (path.has_parent_path())
        return fs::canonical(fs::absolute(path));
    const char* env = std::getenv("PATH");
    require(env != nullptr, "PATH missing while resolving executable");
    std::istringstream parts(env);
    std::string part;
    while (std::getline(parts, part, ':')) {
        const auto candidate = (part.empty() ? fs::current_path() : fs::path(part)) / path;
        if (::access(candidate.c_str(), X_OK) == 0)
            return fs::canonical(fs::absolute(candidate));
    }
    throw std::runtime_error("cannot resolve executable path");
}
template <class T>
T median(std::array<T, 3> values) {
    std::sort(values.begin(), values.end());
    return values[1];
}
template <class T>
void json_array(const std::array<T, 3>& values) {
    std::cout << '[' << values[0] << ',' << values[1] << ',' << values[2] << ']';
}
void json_rss(const std::array<Rss, 3>& values) {
    std::cout << '[';
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i)
            std::cout << ',';
        std::cout << "{\"before_kib\":" << values[i].before << ",\"after_kib\":" << values[i].after
                  << ",\"delta_kib\":" << values[i].delta() << '}';
    }
    std::cout << ']';
}
struct Gates {
    bool m1;
    bool m2;
    bool t1;
};
Gates performance(const fs::path& executable) {
    TempDir tmp;
    const auto path = tmp.path / "seeded-64m.bin";
    generate(path);
    warm(path);
    // Spawn every RSS worker before any whole-file allocation in this process:
    // resident parent allocations can contaminate a spawned worker's starting peak.
    std::array<Rss, 3> stream_rss{}, reference_rss{};
    for (auto& measurement : stream_rss)
        measurement = child_measure(executable, path, "stream");
    const auto min_delta = [](const auto& values) {
        return std::min({values[0].delta(), values[1].delta(), values[2].delta()});
    };
    const long stream_min = min_delta(stream_rss);
    // Evaluate and report M1 before any other gate. Continue collecting diagnostics
    // so even the expected red baseline emits the complete JSON and checks correctness.
    const bool m1 = stream_min <= 8192;
    std::cout << "M1: minimum streaming RSS delta = " << stream_min << " KiB; limit = 8192 KiB; "
              << (m1 ? "PASS" : "FAIL") << std::endl;
    for (auto& measurement : reference_rss)
        measurement = child_measure(executable, path, "reference");
    const long reference_min = min_delta(reference_rss);
    const bool m2 = reference_min >= 131072;
    const auto expected = reference(path);
    require(expected.bytes == large_size && lowercase_digest(expected.hex),
            "invalid large-file reference");
    for (const auto& measurement : stream_rss)
        check_digest(measurement.result, large_size, expected.hex);
    for (const auto& measurement : reference_rss)
        check_digest(measurement.result, large_size, expected.hex);
    std::array<double, 3> stream_times{}, reference_times{};
    for (std::size_t i = 0; i < stream_times.size(); ++i) {
        const auto ref_start = Clock::now();
        const auto ref = reference(path);
        reference_times[i] = std::chrono::duration<double>(Clock::now() - ref_start).count();
        check_digest(ref, large_size, expected.hex);
        const auto stream_start = Clock::now();
        const auto result = subject::file_sha256(path);
        stream_times[i] = std::chrono::duration<double>(Clock::now() - stream_start).count();
        require(result.has_value(), "timed streaming hash failed");
        check_digest(*result, large_size, expected.hex);
    }
    const double stream_median = median(stream_times);
    const double reference_median = median(reference_times);
    require(reference_median > 0, "invalid reference timing");
    const bool t1 = stream_median <= 0.75 * reference_median;
    std::cout << std::boolalpha << std::setprecision(10) << "{\"size_bytes\":" << large_size
              << ",\"seed\":" << seed
              << ",\"production_header\":" << bool(IOFSHA_HAS_PRODUCTION_HEADER)
              << ",\"stream_rss\":";
    json_rss(stream_rss);
    std::cout << ",\"reference_rss\":";
    json_rss(reference_rss);
    std::cout << ",\"stream_min_kib\":" << stream_min << ",\"reference_min_kib\":" << reference_min
              << ",\"stream_seconds\":";
    json_array(stream_times);
    std::cout << ",\"reference_seconds\":";
    json_array(reference_times);
    std::cout << ",\"stream_median_seconds\":" << stream_median
              << ",\"reference_median_seconds\":" << reference_median
              << ",\"ratio\":" << stream_median / reference_median << ",\"digest\":\""
              << expected.hex << "\",\"M1\":" << m1 << ",\"M2\":" << m2 << ",\"T1\":" << t1
              << "}\n";
    return {m1, m2, t1};
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 4 && std::string_view(argv[1]) == "rss_worker")
            return rss_worker(argv[2], argv[3]);
        require(argc == 1, "unexpected test arguments");
        std::cout << "__has_include(file_sha256.hpp): " << IOFSHA_HAS_PRODUCTION_HEADER
                  << (IOFSHA_HAS_PRODUCTION_HEADER ? "; production API\n"
                                                   : "; TEST-LOCAL WHOLE-READ BASELINE ADAPTER\n");
        const auto gates = performance(self_path(argv[0]));
        correctness();
        require(gates.m1, "M1: minimum streaming RSS delta exceeds 8192 KiB");
        require(gates.m2, "M2: reference RSS minimum below 131072 KiB; measurement invalid");
        require(gates.t1, "T1: streaming median exceeds 0.75 * reference median");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
