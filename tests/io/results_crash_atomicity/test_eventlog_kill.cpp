#include "chipcae/io/event_log.hpp"
#include "chipcae/io/file_sha256.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <poll.h>
#include <spawn.h>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

extern char** environ;

namespace {
namespace fs = std::filesystem;
using namespace chipcae::io;
using Clock = std::chrono::steady_clock;
using Micros = std::chrono::microseconds;

void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}
void system_error(const std::string& operation, int code = errno) {
    throw std::runtime_error(operation + ": " + std::strerror(code));
}
struct TempDir {
    fs::path path;
    TempDir() {
        const auto stamp = Clock::now().time_since_epoch().count();
        for (unsigned i = 0; i < 1000; ++i) {
            auto candidate =
                fs::temp_directory_path() / ("iorca-" + std::to_string(::getpid()) + "-" +
                                             std::to_string(stamp) + "-" + std::to_string(i));
            if (fs::create_directory(candidate)) {
                path = std::move(candidate);
                return;
            }
        }
        throw std::runtime_error("cannot create temporary directory");
    }
    ~TempDir() {
        std::error_code error;
        fs::remove_all(path, error);
        if (error)
            std::cerr << "fixture cleanup: " << error.message() << '\n';
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};
struct Descriptor {
    int fd = -1;
    ~Descriptor() { reset(); }
    void reset() noexcept {
        if (fd >= 0) {
            // Do not retry close: EINTR may already have released the descriptor.
            ::close(fd);
            fd = -1;
        }
    }
    Descriptor() = default;
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
};
struct SpawnActions {
    posix_spawn_file_actions_t value;
    SpawnActions() {
        const int error = posix_spawn_file_actions_init(&value);
        if (error)
            system_error("spawn actions init", error);
    }
    ~SpawnActions() { posix_spawn_file_actions_destroy(&value); }
    SpawnActions(const SpawnActions&) = delete;
    SpawnActions& operator=(const SpawnActions&) = delete;
};
void milestone(int fd, unsigned char value) {
    for (;;) {
        const auto count = ::write(fd, &value, 1);
        if (count == 1)
            return;
        if (count < 0 && errno == EINTR)
            continue;
        if (count < 0)
            system_error("milestone write");
        throw std::runtime_error("milestone short write");
    }
}
struct Child {
    Descriptor input, output;
    pid_t pid = -1;
    int status = -1;
    bool eof = false;
    std::vector<unsigned char> observed;
    Child(const char* executable, const fs::path& run) {
        int pipefd[2];
        if (::pipe(pipefd) != 0)
            system_error("pipe");
        input.fd = pipefd[0];
        output.fd = pipefd[1];
        SpawnActions actions;
        const int action_error = posix_spawn_file_actions_addclose(&actions.value, input.fd);
        if (action_error)
            system_error("spawn close action", action_error);
        std::string directory = run.string(), descriptor = std::to_string(output.fd);
        std::array<char*, 5> args{const_cast<char*>(executable),
                                  const_cast<char*>("--child"),
                                  directory.data(),
                                  descriptor.data(),
                                  nullptr};
        const int error =
            ::posix_spawn(&pid, executable, &actions.value, nullptr, args.data(), environ);
        if (error) {
            pid = -1;
            system_error("posix_spawn", error);
        }
        output.reset();
    }
    // This owner is destroyed before its enclosing TempDir, including on exceptions.
    ~Child() {
        if (pid > 0) {
            if (::kill(pid, SIGKILL) != 0 && errno != ESRCH)
                std::cerr << "cleanup kill: " << std::strerror(errno) << '\n';
            pid_t result;
            do {
                result = ::waitpid(pid, &status, 0);
            } while (result < 0 && errno == EINTR);
            if (result < 0)
                std::cerr << "cleanup waitpid: " << std::strerror(errno) << '\n';
        }
    }
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;
    bool poll_once(int timeout_ms) {
        pollfd descriptor{eof ? -1 : input.fd, POLLIN, 0};
        const int result = ::poll(&descriptor, 1, timeout_ms);
        if (result < 0) {
            if (errno == EINTR)
                return false;
            system_error("poll");
        }
        if (result == 0)
            return false;
        require(!(descriptor.revents & (POLLERR | POLLNVAL)), "pipe poll error");
        if (descriptor.revents & (POLLIN | POLLHUP)) {
            std::array<unsigned char, 64> buffer{};
            ssize_t count;
            do {
                count = ::read(input.fd, buffer.data(), buffer.size());
            } while (count < 0 && errno == EINTR);
            if (count < 0)
                system_error("milestone read");
            if (count == 0) {
                eof = true;
                return false;
            }
            observed.insert(observed.end(), buffer.begin(), buffer.begin() + count);
            return true;
        }
        throw std::runtime_error("unexpected pipe poll state");
    }
    void stop(int requested, Micros delay) {
        const auto synchronization_deadline = Clock::now() + std::chrono::seconds(30);
        while (requested >= 0 && observed.size() <= static_cast<std::size_t>(requested)) {
            require(!eof, "pipe EOF before requested milestone");
            require(Clock::now() < synchronization_deadline, "milestone deadline exceeded");
            poll_once(50);
        }
        const auto deadline = Clock::now() + delay;
        while (Clock::now() < deadline) {
            const auto remaining =
                std::chrono::duration_cast<Micros>(deadline - Clock::now()).count();
            if (remaining >= 1000)
                poll_once(static_cast<int>(remaining / 1000));
            else {
                // poll has millisecond granularity; preserve the requested microsecond delay.
                poll_once(0);
                std::this_thread::sleep_until(deadline);
            }
        }
        while (!eof && poll_once(0)) {
        }
        if (::kill(pid, SIGKILL) != 0 && errno != ESRCH)
            system_error("kill");
        pid_t result;
        do {
            result = ::waitpid(pid, &status, 0);
        } while (result < 0 && errno == EINTR);
        if (result < 0)
            system_error("waitpid");
        pid = -1;
        // Include bytes written between the last poll and process termination.
        while (!eof)
            poll_once(50);
    }
    void validate() const {
        require((WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL) ||
                    (WIFEXITED(status) && WEXITSTATUS(status) == 0),
                "unexpected child wait status " + std::to_string(status));
        for (std::size_t i = 0; i < observed.size(); ++i)
            require(observed[i] == i, "missing, duplicate or unordered milestone");
    }
    bool killed() const {
        return status >= 0 && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL;
    }
};
std::vector<std::string> entries(const fs::path& run) {
    std::vector<std::string> names;
    if (fs::exists(run))
        for (const auto& entry : fs::recursive_directory_iterator(run))
            names.push_back(entry.path().lexically_relative(run).generic_string());
    std::sort(names.begin(), names.end());
    return names;
}
void describe(int index,
              int requested,
              unsigned delay,
              std::uint32_t seed,
              const Child* child,
              const fs::path& run) {
    std::cout << "case=" << index << " seed=" << seed << " delay_us=" << delay
              << " requested=" << requested << " observed=[";
    if (child)
        for (auto m : child->observed)
            std::cout << static_cast<unsigned>(m) << ',';
    std::cout << "] wait_status=" << (child ? child->status : -1) << " residual=[";
    for (const auto& name : entries(run))
        std::cout << name << ',';
    std::cout << "]\n" << std::flush;
}
std::string load(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    require(bool(in), "open fixture " + path.string());
    std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    require(!in.bad(), "read fixture " + path.string());
    return bytes;
}
void save(const fs::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    require(bool(out), "write fixture " + path.string());
}
FileSha256 hash(const fs::path& path) {
    const auto result = file_sha256(path);
    require(result.has_value(), "hash fixture " + path.string());
    return *result;
}
struct Random {
    std::uint32_t state;
    unsigned delay() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state % 400001u;
    }
};

Event event(std::uint64_t seq) {
    Event value;
    value.seq = seq;
    value.wall_time_unix_ns = static_cast<std::int64_t>(1000 * seq);
    value.payload = Progress{seq,
                             0.5 * static_cast<double>(seq),
                             0.5,
                             static_cast<double>(seq) / 20000.0,
                             "w" + std::to_string(seq)};
    return value;
}
void validate(const std::vector<Event>& values, std::size_t expected) {
    require(values.size() == expected, "wrong recovered event count");
    for (std::size_t i = 0; i < values.size(); ++i) {
        const auto seq = static_cast<std::uint64_t>(i + 1);
        const auto& value = values[i];
        require(value.seq == seq, "event sequence is not exactly 1..L");
        require(value.wall_time_unix_ns == static_cast<std::int64_t>(1000 * seq),
                "event timestamp differs");
        const auto* progress = std::get_if<Progress>(&value.payload);
        require(progress != nullptr, "event payload is not Progress");
        // The brief requires exact floating equality for these serialization formulas.
        // Expectations do not call event(), the fixture generator.
        require(progress->window == seq && progress->time == 0.5 * static_cast<double>(seq) &&
                    progress->dt == 0.5 &&
                    progress->fraction == static_cast<double>(seq) / 20000.0 &&
                    progress->message == "w" + std::to_string(seq),
                "Progress fields differ from formula");
    }
}
std::size_t prefix_bytes(std::size_t count) {
    std::size_t offset = 0;
    for (std::size_t seq = 1; seq <= count; ++seq)
        offset += 69 + ("w" + std::to_string(seq)).size();
    return offset;
}
struct Metrics {
    int attempts = 0, kills = 0, torn = 0, deterministic = 0, boundaries = 0;
};
void recover(const fs::path& run, Metrics& metrics, std::optional<std::size_t> expected = {}) {
    const auto path = run / "events.log";
    const bool existed = fs::exists(path);
    const auto original = existed ? load(path) : std::string{};
    const auto original_hash = existed ? std::optional<FileSha256>(hash(path)) : std::nullopt;
    const auto original_entries = entries(run);
    // read_from must neither throw nor repair the file or create a backup.
    const auto values = EventLogReader(path).read_from(0);
    require(values.size() <= 20000, "more events than child appended");
    validate(values, expected.value_or(values.size()));
    require(entries(run) == original_entries && fs::exists(path) == existed,
            "reader changed directory entries");
    if (existed) {
        const auto after = hash(path);
        require(load(path) == original && after.hex == original_hash->hex &&
                    after.bytes == original_hash->bytes,
                "reader modified original log bytes/hash");
    }
    const auto offset = prefix_bytes(values.size());
    require(offset <= original.size(), "formula prefix exceeds original bytes");
    const auto prefix = original.substr(0, offset);
    const auto tail = original.substr(offset);
    metrics.torn += tail.empty() ? 0 : 1;
    {
        EventLogWriter writer(path);
        require(fs::file_size(path) == offset && load(path) == prefix,
                "writer recovery changed prefix or retained trailing bytes before append");
        std::vector<std::string> backups;
        for (const auto& name : entries(run))
            if (name.starts_with("events.log.corrupt-"))
                backups.push_back(name);
        if (tail.empty()) {
            require(backups.empty(), "boundary control created a corrupt backup");
        } else {
            const auto name = "events.log.corrupt-" + std::to_string(offset);
            require(backups == std::vector<std::string>{name},
                    "torn tail did not create exactly the offset backup");
            require(load(run / name) == tail, "backup bytes differ from original torn tail");
        }
        writer.append(event(static_cast<std::uint64_t>(values.size() + 1)));
        writer.close();
    }
    validate(EventLogReader(path).read_from(0), values.size() + 1);
    require(load(path).starts_with(prefix), "append changed recovered prefix bytes");
    require(fs::file_size(path) == prefix_bytes(values.size() + 1),
            "appended record length differs from formula");
}
void check_case(const char* executable,
                int index,
                int requested,
                unsigned delay,
                std::uint32_t seed,
                Metrics& metrics) {
    TempDir temporary;
    const auto run = temporary.path / "run";
    fs::create_directory(run);
    std::unique_ptr<Child> child;
    bool described = false;
    try {
        child = std::make_unique<Child>(executable, run);
        ++metrics.attempts;
        child->stop(requested, Micros(delay));
        describe(index, requested, delay, seed, child.get(), run);
        described = true;
        metrics.kills += child->killed() ? 1 : 0;
        child->validate();
        recover(run, metrics);
    } catch (...) {
        if (!described)
            describe(index, requested, delay, seed, child.get(), run);
        throw;
    }
}
void deterministic(Metrics& metrics) {
    TempDir source;
    const auto complete_path = source.path / "events.log";
    {
        EventLogWriter writer(complete_path);
        for (std::uint64_t seq = 1; seq <= 20000; ++seq)
            writer.append(event(seq));
        writer.close();
    }
    validate(EventLogReader(complete_path).read_from(0), 20000);
    const auto bytes = load(complete_path);
    require(bytes.size() == prefix_bytes(20000),
            "complete source length differs from independent framing formula");
    // 17 distinct within-record offsets across three records, then three additional
    // cuts at repeated offsets. Includes partial magic, length, CRC and body.
    constexpr std::array<std::pair<std::size_t, std::size_t>, 20> cuts{
        {{1, 1},      {1, 8},      {1, 9},      {1, 12},    {1, 13},     {1, 16},    {1, 24},
         {5000, 2},   {5000, 7},   {5000, 10},  {5000, 14}, {5000, 17},  {5000, 32}, {5000, 40},
         {19999, 11}, {19999, 15}, {19999, 68}, {19999, 1}, {19999, 24}, {19999, 40}}};
    int failures = 0;
    for (std::size_t i = 0; i < cuts.size(); ++i) {
        TempDir sample;
        const auto [seq, within] = cuts[i];
        const auto offset = prefix_bytes(seq - 1) + within;
        require(offset < prefix_bytes(seq), "truncation offset is not inside record");
        save(sample.path / "events.log", bytes.substr(0, offset));
        ++metrics.deterministic;
        std::cout << "truncation=" << i << " record=" << seq << " within=" << within
                  << " absolute=" << offset << '\n';
        try {
            recover(sample.path, metrics, seq - 1);
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL truncation=" << i << " record=" << seq << " within=" << within
                      << ": " << error.what() << '\n';
            describe(static_cast<int>(i), -1, 0, 0, nullptr, sample.path);
        }
    }
    for (const std::size_t count : {0u, 1u, 5000u, 19999u, 20000u}) {
        TempDir sample;
        save(sample.path / "events.log", bytes.substr(0, prefix_bytes(count)));
        ++metrics.boundaries;
        std::cout << "complete_boundary=" << count << " absolute=" << prefix_bytes(count) << '\n';
        try {
            recover(sample.path, metrics, count);
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL complete_boundary=" << count << ": " << error.what() << '\n';
            describe(static_cast<int>(count), -1, 0, 0, nullptr, sample.path);
        }
    }
    require(failures == 0,
            "deterministic truncations/boundary controls failed: " + std::to_string(failures));
}
int child_main(const fs::path& run, int fd) {
    EventLogWriter writer(run / "events.log");
    milestone(fd, 0); // j=0 is synchronized before the first append.
    for (std::uint64_t seq = 1; seq <= 20000; ++seq) {
        writer.append(event(seq));
        if (seq % 1000 == 0)
            milestone(fd, static_cast<unsigned char>(seq / 1000));
    }
    writer.close();
    return 0;
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 4 && std::string(argv[1]) == "--child")
            return child_main(argv[2], std::stoi(argv[3]));
        require(argc == 1, "unexpected arguments");
        const auto start = Clock::now();
        Metrics metrics;
        int failures = 0, index = 0;
        auto run = [&](int requested, unsigned delay, std::uint32_t seed) {
            const int current = index++;
            try {
                check_case(argv[0], current, requested, delay, seed, metrics);
            } catch (const std::exception& error) {
                ++failures;
                std::cerr << "FAIL case=" << current << ": " << error.what() << '\n';
            }
        };
        for (int j = 0; j < 20; ++j)
            for (unsigned k = 0; k < 10; ++k)
                run(j, k * 100, 0);
        constexpr std::uint32_t seed = 0xE73A2026u;
        Random random{seed};
        for (int i = 0; i < 100; ++i)
            run(-1, random.delay(), seed);
        try {
            deterministic(metrics);
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL: " << error.what() << '\n';
        }
        std::cout << "{\"scheduled_eventlog\":300,\"attempts_eventlog\":" << metrics.attempts
                  << ",\"kills_results\":0,\"kills_eventlog\":" << metrics.kills
                  << ",\"killed_mid_tmp\":0,\"killed_mid_manifest\":0,\"manifest_behind_steps\":0,"
                     "\"torn_tails\":"
                  << metrics.torn
                  << ",\"resume_manifest_adopts_old_steps\":null,\"deterministic_truncations\":"
                  << metrics.deterministic << ",\"boundary_controls\":" << metrics.boundaries
                  << ",\"failures\":" << failures << ",\"wall_seconds\":"
                  << std::chrono::duration<double>(Clock::now() - start).count() << "}\n";
        return failures == 0 ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
