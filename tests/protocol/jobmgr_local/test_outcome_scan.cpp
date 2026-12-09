#include "test_support.hpp"

#include <cstdlib>
#include <iostream>

#if CHIPCAE_JOBMGR_LOCAL
#include "manager_support.hpp"
#include "outcome.hpp"
#include "run_dir.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <optional>
#include <spawn.h>
#include <sstream>
#include <sys/resource.h>
#include <sys/wait.h>

extern char** environ;

using namespace jobmgr_test;
namespace io = chipcae::io;
namespace detail = chipcae::jobmgr::detail;

namespace {
using Clock = std::chrono::steady_clock;

jobs::Job running(const fs::path& directory) {
    jobs::Job job;
    job.set_run_id("00000000-0000-4000-8000-000000000001");
    job.set_result_dir(directory.string());
    job.set_state(jobs::JOB_STATE_RUNNING);
    job.mutable_submitted_at()->set_seconds(1);
    job.mutable_started_at()->set_seconds(2);
    (*job.mutable_labels())["z"] = "synthetic";
    (*job.mutable_labels())["a"] = "outcome scan";
    return job;
}

struct Expected {
    jobs::JobState state;
    jobs::CompletionKind completion;
    jobs::FailureCategory category;
    std::string_view message;
};
constexpr Expected end_reached{jobs::JOB_STATE_COMPLETED,
                               jobs::COMPLETION_KIND_END_REACHED,
                               jobs::FAILURE_CATEGORY_UNSPECIFIED,
                               ""};
constexpr Expected missing_exit{jobs::JOB_STATE_FAILED,
                                jobs::COMPLETION_KIND_UNSPECIFIED,
                                jobs::FAILURE_CATEGORY_JOB_MANAGER,
                                "Missing successful KernelExit"};

void outcome(const jobs::Job& job, const Expected& expected, int code = 0) {
    require(job.state() == expected.state, "wrong state: " + jobs::JobState_Name(job.state()));
    require(job.completion() == expected.completion, "wrong completion");
    require(job.failure().category() == expected.category, "wrong failure category");
    require(job.failure().message() == expected.message, "wrong failure message");
    require(job.failure().rank() == (expected.state == jobs::JOB_STATE_FAILED ? -1 : 0),
            "wrong failure rank");
    require(job.failure().exit_code() == code, "wrong failure exit code");
    require(job.native().exit_status_raw() == code, "wrong raw exit status");
    require(job.has_ended_at() && job.ended_at().seconds() > 0, "missing end timestamp");
    require(stamp(job.ended_at()) >= stamp(job.started_at()), "end precedes start");
    require(stamp(job.ended_at()) >= stamp(job.submitted_at()), "end precedes submission");
}

void persisted_outcome(const jobs::Job& job, const Expected& expected, int code = 0) {
    outcome(job, expected, code);
    const auto disk = parse_pb<jobs::Job>(fs::path(job.result_dir()) / "job.pb");
    outcome(disk, expected, code);
    require(serialize_job(job) == serialize_job(disk), "memory and persisted Jobs differ");
}

class LogSnapshot {
public:
    explicit LogSnapshot(fs::path path) : path_(std::move(path)), existed_(fs::exists(path_)) {
        if (existed_)
            hash_ = chipcae::jobmgr::sha256_hex(read(path_));
    }
    void unchanged() const {
        require(fs::exists(path_) == existed_, "events.bin existence changed");
        if (existed_)
            require(chipcae::jobmgr::sha256_hex(read(path_)) == hash_,
                    "events.bin SHA-256 changed");
    }

private:
    fs::path path_;
    bool existed_;
    std::string hash_;
};

enum class Tail { none, missing, truncated, crc, magic };
struct Case {
    const char* name;
    std::vector<io::EventPayload> payloads;
    Tail tail;
    Expected expected;
};

void functional(Suite& suite) {
    const io::KernelExit success{0, 17, "end_reached"};
    const io::KernelExit failed{1, 17, "end_reached"};
    const io::Progress progress{17, 0.25, 0.125, 0.5, "step"};
    // Literal expectations protect the I7 mapping, final-exit selection and full-tail check.
    const std::vector<Case> cases{
        {"end_reached", {success}, Tail::none, end_reached},
        {"user_stop",
         {io::KernelExit{0, 17, "user_stop"}},
         Tail::none,
         {jobs::JOB_STATE_COMPLETED,
          jobs::COMPLETION_KIND_USER_STOP,
          jobs::FAILURE_CATEGORY_UNSPECIFIED,
          ""}},
        {"checkpoint_and_stop",
         {io::KernelExit{0, 17, "checkpoint_and_stop"}},
         Tail::none,
         {jobs::JOB_STATE_COMPLETED,
          jobs::COMPLETION_KIND_STOP_AFTER_CHECKPOINT,
          jobs::FAILURE_CATEGORY_UNSPECIFIED,
          ""}},
        {"exit zero then one", {success, failed}, Tail::none, missing_exit},
        {"exit one then zero", {failed, success}, Tail::none, end_reached},
        {"Progress only", {progress}, Tail::none, missing_exit},
        {"missing events.bin", {}, Tail::missing, missing_exit},
        {"success then five garbage bytes", {success}, Tail::truncated, missing_exit},
        {"empty events.bin", {}, Tail::none, missing_exit},
        {"success then valid Progress", {success, progress}, Tail::none, end_reached},
        {"success then CRC-corrupted Progress", {success, progress}, Tail::crc, missing_exit},
        {"success then eight invalid-magic bytes", {success}, Tail::magic, missing_exit},
        {"unknown successful reason",
         {io::KernelExit{0, 17, "future reason"}},
         Tail::none,
         end_reached},
    };
    for (const auto& test : cases)
        suite.test(test.name, [&] {
            TempDirectory temp;
            auto job = running(temp.path);
            const auto path = temp.path / "events.bin";
            if (test.tail != Tail::missing)
                events(job, test.payloads);
            if (test.tail == Tail::truncated)
                write(path, read(path) + "abcde");
            if (test.tail == Tail::magic) {
                write(path, read(path) + "BADMAGIC");
                bool saw_exit = false;
                std::uint64_t offset = 0;
                throws_message(
                    [&] {
                        io::EventLogReader(path).for_each(0, &offset, [&](const io::Event& event) {
                            saw_exit = std::holds_alternative<io::KernelExit>(event.payload);
                            return true;
                        });
                    },
                    "invalid event log magic");
                require(saw_exit && offset > 0, "hard-error fixture must deliver success first");
            }
            if (test.tail == Tail::crc) {
                auto bytes = read(path);
                require(!bytes.empty(), "empty CRC fixture");
                bytes.back() ^= 1; // Corrupt the trailing Progress body, preserving its header.
                write(path, bytes);
            }
            const LogSnapshot snapshot(path);
            try {
                detail::process_exit(job, false, {job.run_id(), 0, true});
            } catch (const std::exception& error) {
                throw std::runtime_error("process_exit leaked an exception: " +
                                         std::string(error.what()));
            }
            snapshot.unchanged();
            persisted_outcome(job, test.expected);
        });
}

void abnormal(Suite& suite) {
    for (const bool mpi : {false, true})
        for (const auto& [code, normal] : {std::pair{9, true}, std::pair{0, false}})
            suite.test(std::string(mpi ? "MPI" : "direct") +
                           " abnormal code=" + std::to_string(code),
                       [&] {
                           TempDirectory temp;
                           auto job = running(temp.path);
                           // A successful log must never override an abnormal launcher exit.
                           events(job, {io::KernelExit{0, 17, "end_reached"}});
                           const LogSnapshot snapshot(temp.path / "events.bin");
                           detail::process_exit(job, mpi, {job.run_id(), code, normal});
                           snapshot.unchanged();
                           persisted_outcome(
                               job,
                               {jobs::JOB_STATE_FAILED,
                                jobs::COMPLETION_KIND_UNSPECIFIED,
                                mpi ? jobs::FAILURE_CATEGORY_MPI : jobs::FAILURE_CATEGORY_INTERNAL,
                                "Solver/launcher exited abnormally"},
                               code);
                       });
}

void terminal_states(Suite& suite) {
    for (const auto state :
         {jobs::JOB_STATE_COMPLETED, jobs::JOB_STATE_FAILED, jobs::JOB_STATE_CANCELLED})
        suite.test("terminal sentinel " + jobs::JobState_Name(state), [&] {
            TempDirectory temp;
            auto job = running(temp.path);
            job.set_state(state);
            job.set_name("terminal sentinel");
            job.set_completion(jobs::COMPLETION_KIND_USER_STOP);
            job.mutable_native()->set_exit_status_raw(91);
            job.mutable_failure()->set_category(jobs::FAILURE_CATEGORY_MPI);
            job.mutable_failure()->set_message("sentinel failure");
            job.mutable_failure()->set_rank(7);
            job.mutable_failure()->set_exit_code(92);
            job.mutable_ended_at()->set_seconds(3);
            job.mutable_ended_at()->set_nanos(123);
            events(job, {io::KernelExit{0, 17, "end_reached"}});
            detail::persist(job);
            const auto before = serialize_job(job);
            const auto disk_before = read(temp.path / "job.pb");
            const LogSnapshot snapshot(temp.path / "events.bin");
            for (const bool mpi : {false, true})
                for (const auto& [code, normal] :
                     {std::pair{0, true}, std::pair{9, true}, std::pair{0, false}}) {
                    detail::process_exit(job, mpi, {job.run_id(), code, normal});
                    require(serialize_job(job) == before, "terminal Job changed in memory");
                    require(read(temp.path / "job.pb") == disk_before, "terminal job.pb changed");
                    require(serialize_job(parse_pb<jobs::Job>(temp.path / "job.pb")) == before,
                            "persisted terminal Job differs");
                    snapshot.unchanged();
                }
        });
}

void generate(const fs::path& directory, std::size_t n) {
    fs::create_directories(directory);
    io::EventLogWriter writer(directory / "events.bin");
    // Match #379's deterministic Progress payload and sequence/timestamp shape.
    for (std::size_t i = 0; i < n; ++i)
        writer.append({static_cast<std::uint64_t>(i + 1),
                       static_cast<std::int64_t>(i + 100),
                       io::Progress{17, 0.25, 0.125, 0.5, "step"}});
    writer.append({static_cast<std::uint64_t>(n + 1), 999, io::KernelExit{0, 17, "end_reached"}});
    writer.close();
}

std::optional<io::KernelExit> last_exit(const std::vector<io::Event>& records) {
    std::optional<io::KernelExit> result;
    for (const auto& event : records)
        if (const auto* exit = std::get_if<io::KernelExit>(&event.payload))
            result = *exit;
    return result;
}

void reference_result(std::size_t count,
                      std::size_t n,
                      std::uint64_t offset,
                      std::uintmax_t bytes,
                      const std::optional<io::KernelExit>& exit) {
    require(count == n + 1, "reference must read N+1 records");
    require(offset == bytes, "reference did not consume the full log");
    require(exit && *exit == io::KernelExit{0, 17, "end_reached"}, "wrong reference exit");
}

std::int64_t rss_kib() {
    rusage usage{};
    require(::getrusage(RUSAGE_SELF, &usage) == 0, "getrusage failed");
#if defined(__APPLE__)
    return static_cast<std::int64_t>(usage.ru_maxrss / 1024);
#else
    return static_cast<std::int64_t>(usage.ru_maxrss);
#endif
}

int rss_child(std::string_view mode, std::size_t n, const fs::path& directory) {
    require(mode == "new" || mode == "ref", "invalid RSS mode");
    auto job = running(directory); // Construct before sampling, including protobuf/map setup.
    const auto file = directory / "events.bin";
    const auto bytes = fs::file_size(file);
    io::EventLogReader reader(file);
    std::vector<io::Event> records;
    std::optional<io::KernelExit> exit;
    std::uint64_t offset = 0;
    const auto before = rss_kib();
    if (mode == "new")
        detail::process_exit(job, false, {job.run_id(), 0, true}); // Exactly one production call.
    else {
        records = reader.read_from(0, &offset);
        exit = last_exit(records);
    }
    const auto after = rss_kib(); // Reference vector and reader remain alive here.
    require(before >= 0 && after >= before, "invalid RSS high-water marks");
    if (mode == "new")
        persisted_outcome(job, end_reached); // Parsing is outside the RSS sampling interval.
    else
        reference_result(records.size(), n, offset, bytes, exit);
    std::cout << after - before << '\n';
    return EXIT_SUCCESS;
}

class Fd {
public:
    explicit Fd(int value) : value_(value) {}
    ~Fd() { close(); }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    int get() const { return value_; }
    void close() {
        if (value_ >= 0) {
            ::close(value_);
            value_ = -1;
        }
    }

private:
    int value_;
};
class SpawnActions {
public:
    SpawnActions() {
        require(posix_spawn_file_actions_init(&value) == 0, "spawn actions init failed");
    }
    ~SpawnActions() { posix_spawn_file_actions_destroy(&value); }
    SpawnActions(const SpawnActions&) = delete;
    SpawnActions& operator=(const SpawnActions&) = delete;
    posix_spawn_file_actions_t value{};
};

std::int64_t child_measure(const fs::path& executable,
                           const fs::path& root,
                           const std::string& mode,
                           std::size_t n) {
    int fds[2];
    require(::pipe(fds) == 0, "pipe failed");
    Fd input(fds[0]), output(fds[1]);
    SpawnActions actions;
    require(posix_spawn_file_actions_adddup2(&actions.value, output.get(), STDOUT_FILENO) == 0 &&
                posix_spawn_file_actions_addclose(&actions.value, input.get()) == 0 &&
                posix_spawn_file_actions_addclose(&actions.value, output.get()) == 0,
            "spawn actions setup failed");
    std::array<std::string, 5> args{
        executable.string(), "rss_child", mode, std::to_string(n), root.string()};
    std::array<char*, 6> argv{};
    for (std::size_t i = 0; i < args.size(); ++i)
        argv[i] = args[i].data();
    pid_t pid{};
    const auto error = posix_spawn(&pid, argv[0], &actions.value, nullptr, argv.data(), environ);
    require(error == 0, "posix_spawn failed: " + std::to_string(error));
    output.close();
    std::string message;
    std::array<char, 128> chunk{};
    bool read_ok = true;
    for (;;) {
        const auto count = ::read(input.get(), chunk.data(), chunk.size());
        if (count < 0 && errno == EINTR)
            continue;
        if (count < 0) {
            read_ok = false;
            break;
        }
        if (count == 0)
            break;
        message.append(chunk.data(), static_cast<std::size_t>(count));
    }
    int status{};
    pid_t waited;
    do {
        waited = ::waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);
    require(waited == pid, "waitpid failed");
    require(WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS,
            "RSS child failed: " + message);
    require(read_ok, "RSS pipe read failed");
    std::istringstream parse(message);
    std::int64_t value = -1;
    require(bool(parse >> value) && value >= 0, "invalid child measurement: " + message);
    parse >> std::ws;
    require(parse.eof(), "extra child output: " + message);
    return value;
}

fs::path self_path(const char* argv0) {
    fs::path path(argv0);
    if (path.has_parent_path())
        return fs::canonical(fs::absolute(path));
    const auto* env = std::getenv("PATH");
    require(env != nullptr, "PATH missing while resolving executable");
    std::istringstream parts(env);
    std::string part;
    while (std::getline(parts, part, ':')) {
        const auto candidate = (part.empty() ? fs::current_path() : fs::path(part)) / path;
        if (::access(candidate.c_str(), X_OK) == 0)
            return fs::canonical(fs::absolute(candidate));
    }
    throw std::runtime_error("cannot resolve absolute executable path");
}

void warm(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    require(bool(stream), "cannot warm fixture");
    std::array<char, 64 * 1024> buffer{};
    while (stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size()))) {
    }
    require(stream.eof() && !stream.bad(), "warming fixture failed");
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

void performance(Suite& suite, const fs::path& executable) {
    TempDirectory temp;
    constexpr std::size_t small = 50000, large = 200000;
    const auto small_dir = temp.path / std::to_string(small);
    const auto large_dir = temp.path / std::to_string(large);
    generate(small_dir, small);
    generate(large_dir, large);
    const LogSnapshot small_snapshot(small_dir / "events.bin");
    const LogSnapshot large_snapshot(large_dir / "events.bin");
    std::array<std::int64_t, 3> new_small{}, new_large{}, ref_small{}, ref_large{};
    for (std::size_t i = 0; i < 3; ++i) {
        new_small[i] = child_measure(executable, temp.path, "new", small);
        ref_small[i] = child_measure(executable, temp.path, "ref", small);
        new_large[i] = child_measure(executable, temp.path, "new", large);
        ref_large[i] = child_measure(executable, temp.path, "ref", large);
    }
    const auto minimum = [](const auto& values) {
        return *std::min_element(values.begin(), values.end());
    };
    const std::int64_t m1 = minimum(new_large) - minimum(new_small);
    const std::int64_t m2 = minimum(ref_large) - minimum(ref_small);
    const auto file = large_dir / "events.bin";
    const auto bytes = fs::file_size(file);
    warm(file);
    std::array<double, 3> ref_times{}, new_times{};
    for (std::size_t i = 0; i < 3; ++i) {
        auto start = Clock::now();
        {
            io::EventLogReader reader(file);
            std::uint64_t offset = 0;
            const auto records = reader.read_from(0, &offset);
            reference_result(records.size(), large, offset, bytes, last_exit(records));
        } // Include vector and reader destruction.
        ref_times[i] = std::chrono::duration<double>(Clock::now() - start).count();
        start = Clock::now();
        {
            auto job = running(large_dir);
            detail::process_exit(job, false, {job.run_id(), 0, true});
            outcome(job, end_reached);
        } // Include persistence/fsync and Job destruction, with a fresh Job every time.
        new_times[i] = std::chrono::duration<double>(Clock::now() - start).count();
    }
    small_snapshot.unchanged();
    large_snapshot.unchanged();
    const double t_ref = median(ref_times), t_new = median(new_times);
    // Emit all samples and the required summary before any performance gate fails.
    std::cout << std::setprecision(9) << "{\"m1_slope_kib\":" << m1 << ",\"m2_slope_kib\":" << m2
              << ",\"t_ref_s\":" << t_ref << ",\"t_new_s\":" << t_new << ",\"new50k_kib\":";
    json_array(new_small);
    std::cout << ",\"new200k_kib\":";
    json_array(new_large);
    std::cout << ",\"ref50k_kib\":";
    json_array(ref_small);
    std::cout << ",\"ref200k_kib\":";
    json_array(ref_large);
    std::cout << ",\"ref_samples_s\":";
    json_array(ref_times);
    std::cout << ",\"new_samples_s\":";
    json_array(new_times);
    std::cout << "}" << std::endl;
    suite.test("M2 reference measurement validity", [&] {
        require(m2 >= 32768, "M2: reference slope below 32768 KiB; invalid measurement");
    });
    suite.test("M1 production RSS slope limit", [&] {
        require(m1 <= 16384,
                "M1: production slope " + std::to_string(m1) +
                    " KiB exceeds 16384 KiB; process_exit still accumulates the event vector");
    });
    suite.test("M1 production/reference RSS slope ratio", [&] {
        require(m2 >= 32768, "M1 ratio requires a valid reference measurement");
        require(static_cast<double>(m1) <= 0.25 * static_cast<double>(m2),
                "M1: production slope exceeds 0.25 * reference slope");
    });
    suite.test("T1 production/reference median time", [&] {
        for (const auto& times : {ref_times, new_times})
            for (const double time : times)
                require(std::isfinite(time) && time > 0, "invalid timing measurement");
        require(t_new <= t_ref, "T1: median(process_exit) exceeds median(reference)");
    });
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 5 && std::string_view(argv[1]) == "rss_child") {
            std::size_t consumed = 0;
            const auto n = std::stoull(argv[3], &consumed);
            require(consumed == std::string_view(argv[3]).size() && (n == 50000 || n == 200000),
                    "invalid RSS fixture size");
            return rss_child(
                argv[2], static_cast<std::size_t>(n), fs::path(argv[4]) / std::to_string(n));
        }
        require(argc == 1, "invalid arguments");
        Suite suite;
        functional(suite);
        abnormal(suite);
        terminal_states(suite);
        suite.test("Release memory and time measurements",
                   [&] { performance(suite, self_path(argv[0])); });
        return suite.result();
    } catch (const std::exception& error) {
        std::cerr << "FAIL harness: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
#else
int main() {
    std::cerr << "FAIL: LocalJobManager not built\n";
    return EXIT_FAILURE;
}
#endif
