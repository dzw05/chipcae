#include "../../../kernel/src/file_sha256.hpp"

#include <vector>

namespace kswh_calls {
bool recording = false;
std::vector<std::filesystem::path> files;
std::vector<std::uint64_t> bytes;
struct Record {
    Record() {
        files.clear();
        bytes.clear();
        recording = true;
    }
    ~Record() { recording = false; }
};
} // namespace kswh_calls
namespace chipcae::importer::detail {
std::optional<FileDigest> recorded_file_sha256(const std::filesystem::path& path,
                                               FileDigestError* error) {
    const auto result = file_sha256(path, error);
    if (kswh_calls::recording) {
        kswh_calls::files.push_back(path);
        kswh_calls::bytes.push_back(result ? result->bytes : 0);
    }
    return result;
}
} // namespace chipcae::importer::detail
// Substitute only the writer call, delegating to the real private helper above.
// Recording stays disabled in every RSS child and timed parent operation.
#define file_sha256 recorded_file_sha256
#include "../../../kernel/src/stack_writer.cpp"
#undef file_sha256
#include "../../../schema/src/sha256.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <random>
#include <spawn.h>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace {
namespace fs = std::filesystem;
namespace mesh = chipcae::mesh;
using chipcae::importer::write_stack;
using Clock = std::chrono::steady_clock;
constexpr std::uint64_t kSeed = 20261127;
constexpr std::uint64_t kLargeSize = 128ULL * 1024 * 1024;
// Measured with the unchanged main writer; includes the final newline.
constexpr std::string_view kMainStackJsonSha256 =
    "a3d8244d40c63c39e40dbd1564ccd6c11d1e805a7a742caffd541806decd57d4";

void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}
struct Checks {
    std::vector<std::string> failures;
    void check(bool ok, const std::string& message) {
        std::cout << (ok ? "PASS: " : "FAIL: ") << message << '\n';
        if (!ok)
            failures.push_back(message);
    }
};
struct TempDir {
    fs::path path;
    TempDir() {
        auto pattern = (fs::temp_directory_path() / "kswh-writer-XXXXXX").string();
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
void generate(const fs::path& path, std::uint64_t size) {
    std::mt19937_64 rng(kSeed);
    std::array<char, 64 * 1024> buffer{};
    std::ofstream out(path, std::ios::binary);
    for (std::uint64_t written = 0; written < size;) {
        const auto count =
            static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), size - written));
        for (std::size_t i = 0; i < count; ++i)
            buffer[i] = std::bit_cast<char>(static_cast<unsigned char>(rng() & 0xffu));
        out.write(buffer.data(), static_cast<std::streamsize>(count));
        written += count;
    }
    out.close();
    require(bool(out) && fs::file_size(path) == size, "seeded fixture write failed");
}
std::string bytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    require(bool(in), "cannot read " + path.string());
    std::string result{std::istreambuf_iterator<char>(in), {}};
    require(!in.bad(), "read failed: " + path.string());
    return result;
}
struct Digest {
    std::string hex;
    std::uint64_t bytes;
};
// Exact old whole-read/hash block, without JSON construction.
Digest reference(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    require(bool(in), "cannot open reference sidecar");
    std::string data{std::istreambuf_iterator<char>(in), {}};
    return {mesh::sha256(data), data.size()};
}
mesh::CopperSpec copper(const std::string& file, const std::string& layer) {
    // Freeze every added copper field before measuring the golden output.
    return {"Cu", std::nullopt, mesh::CopperPolygons{file, layer}, "planar", "metal"};
}
mesh::StackModel one_layer() {
    mesh::StackModel model;
    model.id = "kswh-rss";
    model.symmetry = "none";
    model.package_type = "FCBGA";
    model.outline.box = {0, 0, 0.02, 0.02};
    mesh::Layer layer;
    layer.name = "copper";
    layer.kind = "Patterned";
    layer.material = "organic_eq";
    layer.thickness = 0.001;
    layer.copper = copper("large.polyset", "top");
    model.layers.push_back(layer);
    return model;
}
std::string output_digest(const fs::path& path) {
    const auto json = jsoncons::json::parse(bytes(path));
    require(json.at("external_refs").size() == 1, "performance writer reference count");
    require(json.at("external_refs").at(0).at("path").as<std::string>() == "large.polyset",
            "performance writer reference path");
    return json.at("external_refs").at(0).at("sha256").as<std::string>();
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
int rss_child(std::string_view mode, const fs::path& dir) {
    require(mode == "new" || mode == "ref", "unknown RSS child mode");
    const auto model = one_layer();
    const auto input = dir / "large.polyset";
    const auto output = dir / "child.json";
    // Dispatch before all parent tests. No fixture generation or prehashing here.
    const auto before = rss_kib();
    Digest digest;
    if (mode == "new") {
        const auto result = write_stack(model, output);
        const auto after = rss_kib();
        require(bool(result) && result.value(), "RSS writer failed");
        digest = {output_digest(output), fs::file_size(input)};
        std::cout << before << ' ' << after << ' ' << digest.bytes << ' ' << digest.hex << '\n';
    } else {
        digest = reference(input);
        const auto after = rss_kib();
        std::cout << before << ' ' << after << ' ' << digest.bytes << ' ' << digest.hex << '\n';
    }
    return 0;
}
class Fd {
public:
    explicit Fd(int value) : value_(value) {}
    ~Fd() { close(); }
    int get() const { return value_; }
    void close() {
        if (value_ >= 0) {
            ::close(value_);
            value_ = -1;
        }
    }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;

private:
    int value_;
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
struct Child {
    pid_t pid = -1;
    ~Child() {
        if (pid > 0) {
            int status{};
            while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
            }
        }
    }
};
struct Sample {
    long before = -1, after = -1;
    Digest digest;
    long delta() const { return after - before; }
};
bool lowercase_digest(const std::string& hex) {
    return hex.size() == 64 && std::all_of(hex.begin(), hex.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}
Sample measure_child(const char* executable, const fs::path& dir, const std::string& mode) {
    int fds[2];
    require(::pipe(fds) == 0, "pipe failed");
    Fd input(fds[0]), output(fds[1]);
    SpawnActions actions;
    require(posix_spawn_file_actions_adddup2(&actions.value, output.get(), STDOUT_FILENO) == 0 &&
                posix_spawn_file_actions_addclose(&actions.value, input.get()) == 0 &&
                posix_spawn_file_actions_addclose(&actions.value, output.get()) == 0,
            "spawn actions setup failed");
    std::array<std::string, 4> args{executable, "rss_child", mode, dir.string()};
    std::array<char*, 5> argv{};
    for (std::size_t i = 0; i < args.size(); ++i)
        argv[i] = args[i].data();
    Child child;
    const auto error =
        posix_spawn(&child.pid, argv[0], &actions.value, nullptr, argv.data(), environ);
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
        waited = ::waitpid(child.pid, &status, 0);
    } while (waited < 0 && errno == EINTR);
    require(waited == child.pid, "waitpid failed");
    child.pid = -1;
    require(WIFEXITED(status) && WEXITSTATUS(status) == 0, "RSS child failed: " + message);
    require(read_ok, "RSS pipe read failed");
    Sample sample;
    std::istringstream parse(message);
    require(
        bool(parse >> sample.before >> sample.after >> sample.digest.bytes >> sample.digest.hex) &&
            sample.before >= 0 && sample.after >= sample.before &&
            sample.digest.bytes == kLargeSize && lowercase_digest(sample.digest.hex),
        "invalid RSS sample: " + message);
    parse >> std::ws;
    require(parse.eof(), "trailing RSS child output: " + message);
    return sample;
}
void warm(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::array<char, 64 * 1024> buffer{};
    std::uint64_t count = 0;
    do {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        count += static_cast<std::uint64_t>(in.gcount());
    } while (in);
    require(in.eof() && !in.bad() && count == kLargeSize, "page-cache warm read failed");
}
double median(std::array<double, 3> values) {
    std::sort(values.begin(), values.end());
    return values[1];
}
void performance(const char* executable, Checks& checks) {
    TempDir tmp;
    const auto input = tmp.path / "large.polyset";
    generate(input, kLargeSize);
    warm(input);
    std::array<Sample, 3> new_samples{}, ref_samples{};
    // All fresh children precede memory-heavy parent reference operations.
    for (std::size_t i = 0; i < new_samples.size(); ++i) {
        new_samples[i] = measure_child(executable, tmp.path, "new");
        ref_samples[i] = measure_child(executable, tmp.path, "ref");
    }
    const auto minimum = [](const auto& samples) {
        return std::min({samples[0].delta(), samples[1].delta(), samples[2].delta()});
    };
    const auto m1 = minimum(new_samples), m2 = minimum(ref_samples);
    const auto expected = reference(input);
    require(expected.bytes == kLargeSize, "reference byte count differs");
    for (std::size_t i = 0; i < new_samples.size(); ++i)
        require(new_samples[i].digest.hex == expected.hex &&
                    ref_samples[i].digest.hex == expected.hex,
                "RSS operation digests differ");
    const auto model = one_layer();
    std::array<double, 3> ref_times{}, new_times{};
    warm(input);
    for (std::size_t i = 0; i < ref_times.size(); ++i) {
        const auto ref_start = Clock::now();
        const auto ref = reference(input);
        ref_times[i] = std::chrono::duration<double>(Clock::now() - ref_start).count();
        require(ref.bytes == kLargeSize && ref.hex == expected.hex, "timed reference differs");
        const auto new_start = Clock::now();
        const auto result = write_stack(model, tmp.path / "timed.json");
        new_times[i] = std::chrono::duration<double>(Clock::now() - new_start).count();
        require(bool(result) && result.value(), "timed writer failed");
        require(output_digest(tmp.path / "timed.json") == expected.hex,
                "timed writer digest differs");
    }
    const auto t_ref = median(ref_times), t_new = median(new_times);
    require(t_ref > 0 && t_new > 0, "invalid timing sample");
    std::cout << std::setprecision(10) << "{\"m1_kib\":" << m1 << ",\"m2_kib\":" << m2
              << ",\"t_ref_s\":" << t_ref << ",\"t_new_s\":" << t_new
              << ",\"ratio\":" << t_new / t_ref << "}\n";
    checks.check(m1 <= 8192, "M1: min(new) <= 8192 KiB");
    checks.check(m2 >= 262144, "M2: min(ref) >= 262144 KiB");
    checks.check(t_new <= 0.75 * t_ref, "T1: median(new) <= 0.75 * median(ref)");
}
void equivalence(Checks& checks) {
    TempDir tmp;
    const auto source = fs::path(CHIPCAE_SOURCE_DIR);
    auto loaded = mesh::load_stack(source / "schema/examples/fcbga_demo.stack.json",
                                   source / "schema/stack-0.2.schema.json");
    require(bool(loaded), loaded ? "" : loaded.error().reason);
    auto model = loaded.value();
    require(model.layers.size() >= 3, "fixture must contain at least three layers");
    model.layers[0].copper = copper("a.polyset", "top");
    model.layers[1].copper = copper("a.polyset", "bottom");
    model.layers[2].copper = copper("b.polyset", "empty");
    generate(tmp.path / "a.polyset", 3145745);
    generate(tmp.path / "b.polyset", 0);
    const auto output = tmp.path / "stack.json";
    const auto result = [&] {
        kswh_calls::Record record;
        return write_stack(model, output);
    }();
    require(bool(result) && result.value(), "equivalence writer failed");
    require(kswh_calls::files ==
                    std::vector<fs::path>{tmp.path / "a.polyset", tmp.path / "b.polyset"} &&
                kswh_calls::bytes == std::vector<std::uint64_t>{3145745, 0},
            "hash exactly a then b once each, with actual byte counts 3145745 and 0");
    checks.check(true, "deduplicated helper calls and byte counts");
    const auto text = bytes(output);
    const auto digest = mesh::sha256(text);
    std::cout << "stack_json_sha256=" << digest << "; bytes=" << text.size() << '\n';
    checks.check(!text.empty() && text.back() == '\n' && digest == kMainStackJsonSha256,
                 "main stack.json byte equivalence including trailing newline");
    // Attachment bytes are deliberately synthetic, not valid polysets: parse only JSON.
    const auto json = jsoncons::json::parse(text);
    const auto& refs = json.at("external_refs");
    require(refs.size() == 2, "exactly two external refs");
    require(refs.at(0).at("path").as<std::string>() == "a.polyset" &&
                refs.at(1).at("path").as<std::string>() == "b.polyset",
            "external refs retain first-use order");
    require(refs.at(0).at("sha256").as<std::string>() ==
                    mesh::sha256(bytes(tmp.path / "a.polyset")) &&
                refs.at(1).at("sha256").as<std::string>() == mesh::sha256(""),
            "external refs contain correct hashes");
    for (std::size_t i = 0; i < 3; ++i) {
        const auto& polygon = json.at("layers").at(i).at("copper").at("polygons");
        require(polygon.at("file").as<std::string>() == model.layers[i].copper->polygons->file &&
                    polygon.at("layer").as<std::string>() ==
                        model.layers[i].copper->polygons->layer,
                "all three layer polygon references retained");
    }
    checks.check(true, "external ref hashes, order and all layer references");
}
void errors(Checks& checks) {
    TempDir tmp;
    auto model = one_layer();
    for (const auto& file : {std::string("missing.polyset"), std::string("directory.polyset")}) {
        if (file == "directory.polyset")
            fs::create_directory(tmp.path / file);
        model.layers[0].copper->polygons->file = file;
        const auto output = tmp.path / (file + ".json");
        const auto result = write_stack(model, output);
        const auto reason = (file == "missing.polyset" ? "INPUT_INVALID: missing sidecar "
                                                       : "INPUT_INVALID: cannot read sidecar ") +
                            file;
        checks.check(!result && result.error().path == "$/external_refs" &&
                         result.error().reason == reason,
                     "exact error for " + file);
        checks.check(!fs::exists(output), "no output for " + file);
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 4 && std::string_view(argv[1]) == "rss_child")
            return rss_child(argv[2], argv[3]);
        require(argc == 1, "unexpected arguments");
        Checks checks;
        performance(argv[0], checks);
        equivalence(checks);
        errors(checks);
        if (!checks.failures.empty()) {
            std::cerr << checks.failures.size() << " acceptance checks failed\n";
            return 1;
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
