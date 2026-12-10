#include "chipcae/io/file_sha256.hpp"
#include "chipcae/io/vtkhdf_results_reader.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <jsoncons/json.hpp>
#include <map>
#include <memory>
#include <poll.h>
#include <regex>
#include <set>
#include <spawn.h>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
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

constexpr std::size_t cells = 2048, points = 8 * cells;
ResultsStep payload(int n) {
    ResultsStep step;
    auto& p = step.hex;
    p.points.resize(3 * points);
    p.T.resize(points);
    p.U.assign(3 * points, 1e-6 * (n + 1));
    p.hex.resize(points);
    p.layer_id.assign(cells, n % 3);
    p.material_id.assign(cells, n % 5);
    p.cell_kind.assign(cells, 0);
    p.elem_gid.resize(cells);
    p.volume.assign(cells, 1e-12);
    for (std::size_t i = 0; i < p.points.size(); ++i)
        p.points[i] = 0.001 * static_cast<double>(i) + n;
    for (std::size_t i = 0; i < points; ++i) {
        p.T[i] = 300 + n + 0.01 * static_cast<double>(i % 97);
        p.hex[i] = static_cast<chipcae::Index>(i);
    }
    for (std::size_t i = 0; i < cells; ++i)
        p.elem_gid[i] = static_cast<chipcae::Index>(i);
    return step;
}
void summaries(ResultsWriter& writer, int n) {
    writer.add_summary("warpage_pv", 1.0 * (n + 1), "m", n);
    writer.add_summary("T_max", 1.0 * (n + 1), "K", n);
    writer.add_summary("U_mag_max", 1.0 * (n + 1), "m", n);
}
void near(double actual, double expected) {
    require(std::isfinite(actual) && std::abs(actual - expected) <= 1e-12,
            "floating value differs from formula");
}
void complete(const fs::path& path, int n) {
    const auto p = ResultsReader(path).read_hex(
        {"T", "U", "layer_id", "material_id", "cell_kind", "elem_gid", "volume"});
    require(p.points.size() == 49152 && p.T.size() == 16384 && p.U.size() == 49152 &&
                p.hex.size() == 16384 && p.layer_id.size() == 2048 &&
                p.material_id.size() == 2048 && p.cell_kind.size() == 2048 &&
                p.elem_gid.size() == 2048 && p.volume.size() == 2048,
            "incorrect result array lengths: " + path.string());
    // Expectations use the specification directly, independently of payload().
    for (std::size_t i = 0; i < 49152; ++i) {
        near(p.points[i], 0.001 * static_cast<double>(i) + n);
        near(p.U[i], 1e-6 * (n + 1));
    }
    for (std::size_t i = 0; i < 16384; ++i) {
        near(p.T[i], 300 + n + 0.01 * static_cast<double>(i % 97));
        require(p.hex[i] == static_cast<chipcae::Index>(i), "connectivity differs");
    }
    for (std::size_t i = 0; i < 2048; ++i) {
        require(p.layer_id[i] == n % 3 && p.material_id[i] == n % 5 && p.cell_kind[i] == 0 &&
                    p.elem_gid[i] == static_cast<chipcae::Index>(i),
                "integer cell fields differ");
        near(p.volume[i], 1e-12);
    }
}
std::string filename(int n) {
    return "out/step-" + std::to_string(n) + ".vtkhdf";
}
std::set<int> manifest(const fs::path& run) {
    if (!fs::exists(run / "manifest.json"))
        return {};
    // Consume the chipcae.results/1.0 step subset documented in io/README.md.
    // JSON spelling and additive members are not part of that compatibility contract.
    const auto document = jsoncons::json::parse(load(run / "manifest.json"));
    require(document.is_object() && document.at("schema_version").is_string() &&
                document.at("schema_version").as<std::string>() == "chipcae.results/1.0",
            "manifest schema marker missing or unsupported");
    const auto& steps = document.at("steps");
    // The count/range, times, ordering and canonical paths below belong to this four-step
    // fixture, rather than imposing representation limits on the manifest format.
    require(steps.is_array() && !steps.empty() && steps.size() <= 4,
            "manifest steps array missing, empty or exceeds fixture step count");
    std::set<int> listed;
    int previous = -1;
    for (const auto& step : steps.array_range()) {
        require(step.is_object(), "manifest step must be an object");
        const auto& number = step.at("n");
        require(number.is_uint64() && number.as<std::uint64_t>() <= 3,
                "manifest step number must be a fixture integer");
        const int n = number.as<int>();
        const auto& time = step.at("time");
        require(time.is_number(), "manifest time must be numeric");
        require(n > previous, "manifest steps not strictly increasing");
        near(time.as<double>(), 0.1 * n);
        const auto& file = step.at("file");
        require(file.is_string() && file.as<std::string>() == filename(n),
                "manifest references noncanonical or temporary file");
        complete(run / file.as<std::string>(), n);
        listed.insert(n);
        previous = n;
    }
    return listed;
}
void manifest_compatibility() {
    TempDir temporary;
    const auto run = temporary.path / "run";
    save(temporary.path / "source-stackup.json",
         "{\"schema_version\":\"chipcae.stack/0.2\",\"layers\":[]}\n");
    {
        ResultsWriter writer(run, temporary.path / "source-stackup.json");
        writer.write_step(0, 0.0, payload(0));
        summaries(writer, 0);
        writer.finalize();
    }
    require(manifest(run) == std::set<int>{0}, "writer manifest must list the complete step");
    // Same versioned subset, with compatible JSON representation changes: reordered keys,
    // whitespace, escaped path, nested additive members, >4096 bytes and no final newline.
    const std::string compatible = " \n{\"steps\":[{\"extra\":[\"]\",{\"note\":\"" +
                                   std::string(5000, 'x') +
                                   "\"}],\"file\":\"out\\/step-0.vtkhdf\",\"time\":0e0,\"n\":0}],"
                                   "\"schema_version\" : \"chipcae.results/1.0\",\"extra\":true} ";
    save(run / "manifest.json", compatible);
    require(manifest(run) == std::set<int>{0},
            "compatible manifest representation must retain complete-step validation");
    auto rejects = [&](const std::string& text, const std::string& reason) {
        save(run / "manifest.json", text);
        bool rejected = false;
        try {
            (void)manifest(run);
        } catch (const std::exception&) {
            rejected = true;
        }
        require(rejected, "manifest validation accepted " + reason);
    };
    const std::string prefix = "{\"schema_version\":\"chipcae.results/1.0\",\"steps\":[";
    const std::string step = "{\"n\":0,\"time\":0,\"file\":\"out/step-0.vtkhdf\"}";
    rejects(prefix + step + "]", "truncated JSON after a complete steps array");
    rejects(prefix + step + "]} trailing", "trailing garbage");
    rejects("{\"schema_version\":\"chipcae.results/2.0\",\"steps\":[" + step + "]}",
            "an unsupported schema version");
    rejects(prefix + "]}", "an empty fixture steps array");
    rejects(prefix + step + "," + step + "]}", "duplicate step numbers");
    for (const auto& n : {"-1", "4", "0.5", "true", "\"0\""})
        rejects(prefix + "{\"n\":" + n + ",\"time\":0,\"file\":\"out/step-0.vtkhdf\"}]}",
                "an invalid fixture step number " + std::string(n));
    rejects(prefix + "{\"n\":0,\"time\":1,\"file\":\"out/step-0.vtkhdf\"}]}",
            "an incorrect fixture time");
    rejects(prefix + "{\"n\":0,\"time\":\"0\",\"file\":\"out/step-0.vtkhdf\"}]}",
            "a nonnumeric time");
    fs::rename(run / filename(0), run / (filename(0) + ".tmp"));
    rejects(prefix + "{\"n\":0,\"time\":0,\"file\":\"out/step-0.vtkhdf.tmp\"}]}",
            "a temporary path even when it contains a complete step");
    rejects(compatible, "a missing referenced final step");
    save(run / filename(0), "incomplete HDF5");
    rejects(compatible, "an incomplete referenced final step");
}
struct Metrics {
    int attempts = 0, kills = 0, mid_tmp = 0, mid_manifest = 0, behind = 0, unlisted = 0;
    int adoption_samples = 0, adopted = 0;
    int restart_cases_no_manifest = 0, restart_cases_published = 0;
};
void check_case(const char* executable,
                int index,
                int requested,
                unsigned delay,
                std::uint32_t seed,
                Metrics& metrics) {
    TempDir temporary;
    const auto run = temporary.path / "run";
    // Keep the source outside run: construction copies to run/stackup.json on restart.
    save(temporary.path / "source-stackup.json",
         "{\"schema_version\":\"chipcae.stack/0.2\",\"layers\":[]}\n");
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
        const auto names = entries(run);
        metrics.mid_tmp +=
            std::any_of(names.begin(),
                        names.end(),
                        [](const auto& name) {
                            return name.starts_with("out/step-") && name.ends_with(".vtkhdf.tmp");
                        })
                ? 1
                : 0;
        metrics.mid_manifest += fs::exists(run / "manifest.json.tmp") ? 1 : 0;
        std::set<int> finished;
        const std::regex final_name(R"(out/step-([0-9]+)\.vtkhdf)");
        for (const auto& name : names) {
            if (!name.starts_with("out/step-") || !name.ends_with(".vtkhdf"))
                continue;
            std::smatch match;
            require(std::regex_match(name, match, final_name), "malformed final step name");
            const int n = std::stoi(match[1]);
            require(n >= 0 && n <= 3 && name == filename(n), "unexpected final step number");
            complete(run / name, n);
            finished.insert(n);
        }
        const auto listed = manifest(run);
        int extra = 0;
        for (int n : finished)
            extra += listed.count(n) == 0 ? 1 : 0;
        metrics.behind += extra > 0 ? 1 : 0;
        metrics.unlisted += extra;
        int rewrite = 0;
        for (auto m : child->observed)
            if (m % 3 == 0)
                rewrite = m / 3;
        if (fs::exists(run / "manifest.json")) {
            ++metrics.restart_cases_published;
            std::map<std::string, FileSha256> before;
            for (const auto& name : names)
                if (fs::is_regular_file(run / name))
                    before.emplace(name, hash(run / name));
            bool rejected = false;
            try {
                ResultsWriter writer(run, temporary.path / "source-stackup.json");
            } catch (const std::exception&) {
                rejected = true;
            }
            require(rejected, "boundary 5b: published run must reject writer construction");
            require(entries(run) == names,
                    "boundary 5b: rejected restart changed directory entries");
            for (const auto& [name, digest] : before) {
                const auto after = hash(run / name);
                require(after.hex == digest.hex && after.bytes == digest.bytes,
                        "boundary 5b: rejected restart changed file " + name);
            }
            return;
        }
        ++metrics.restart_cases_no_manifest;
        std::map<int, FileSha256> before;
        for (int n : finished)
            if (n != rewrite)
                before.emplace(n, hash(run / filename(n)));
        try {
            ResultsWriter writer(run, temporary.path / "source-stackup.json");
            writer.write_step(rewrite, 0.1 * rewrite, payload(rewrite));
            summaries(writer, rewrite);
            writer.finalize();
        } catch (const std::exception& error) {
            throw std::runtime_error(
                "boundary 5a: same-directory restart/rewrite step=" + std::to_string(rewrite) +
                " must succeed (manifest_present=false): " + error.what());
        }
        complete(run / filename(rewrite), rewrite);
        const auto replacement = manifest(run);
        for (const auto& [n, digest] : before) {
            const auto after = hash(run / filename(n));
            require(after.hex == digest.hex && after.bytes == digest.bytes,
                    "restart changed another complete step");
        }
        if (!before.empty()) {
            ++metrics.adoption_samples;
            const bool adopted = std::all_of(before.begin(), before.end(), [&](const auto& item) {
                return replacement.count(item.first) != 0;
            });
            metrics.adopted += adopted ? 1 : 0;
            std::cout << "case=" << index << " resume_manifest_adopts_old_steps=" << std::boolalpha
                      << adopted << '\n';
        }
    } catch (...) {
        if (!described)
            describe(index, requested, delay, seed, child.get(), run);
        throw;
    }
}
int child_main(const fs::path& run, int fd) {
    ResultsWriter writer(run, run.parent_path() / "source-stackup.json");
    for (int n = 0; n < 4; ++n) {
        const auto step = payload(n);
        milestone(fd, static_cast<unsigned char>(3 * n));
        writer.write_step(n, 0.1 * n, step);
        milestone(fd, static_cast<unsigned char>(3 * n + 1));
        summaries(writer, n);
        if (n < 3)
            milestone(fd, static_cast<unsigned char>(3 * n + 2));
    }
    // Leave completed steps unpublished until the entire run is ready, so a killed
    // child can exercise preservation of other complete steps during restart.
    writer.finalize();
    milestone(fd, 11);
    return 0;
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 4 && std::string(argv[1]) == "--child")
            return child_main(argv[2], std::stoi(argv[3]));
        require(argc == 1, "unexpected arguments");
        manifest_compatibility();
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
        for (int m = 0; m < 12; ++m)
            for (unsigned k = 0; k < 20; ++k)
                run(m, k * 250, 0);
        constexpr std::uint32_t seed = 0xCA3E2026u;
        Random random{seed};
        for (int i = 0; i < 60; ++i)
            run(-1, random.delay(), seed);
        require(metrics.adoption_samples > 0,
                "boundary 5a: no restart verified preservation of another complete step");
        std::cout << "{\"scheduled_results\":300,\"attempts_results\":" << metrics.attempts
                  << ",\"kills_results\":" << metrics.kills
                  << ",\"kills_eventlog\":0,\"killed_mid_tmp\":" << metrics.mid_tmp
                  << ",\"killed_mid_manifest\":" << metrics.mid_manifest
                  << ",\"manifest_behind_steps\":" << metrics.behind
                  << ",\"complete_unlisted_steps\":" << metrics.unlisted
                  << ",\"torn_tails\":0,\"resume_manifest_adopts_old_steps\":"
                  << (metrics.adoption_samples ? (metrics.adopted ? "true" : "false") : "null")
                  << ",\"adoption_samples\":" << metrics.adoption_samples
                  << ",\"restart_cases_no_manifest\":" << metrics.restart_cases_no_manifest
                  << ",\"restart_cases_published\":" << metrics.restart_cases_published
                  << ",\"failures\":" << failures << ",\"wall_seconds\":"
                  << std::chrono::duration<double>(Clock::now() - start).count() << "}\n";
        return failures == 0 ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
