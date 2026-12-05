// Measure only build_tensor_grid in fresh exec children: one idle and two
// builds per size, sequentially. The parent never owns a mesh. Sample ru_maxrss
// immediately after each build, before validation allocations; Linux reports
// KiB and macOS reports bytes. Subtract the idle high-water mark using signed
// arithmetic. Budget exactly the 14 output-vector capacities: output storage
// (1x), up to two transient buffers (2x), plus 32 MiB allocator/startup
// headroom. Counts follow six uniform eight-cell layers analytically. Use the
// faster of two builds per size and allow 5x time for 4x cells (25% jitter); no
// absolute duration assertion. Every build must satisfy the memory budget;
// summary ratios use the worse repetition. Reports/maps/axes are intentionally
// excluded from array_bytes. No MPI or optional I/O initialization is used.
#include "chipcae/mesh/background/tensor_grid.hpp"

#ifdef CHIPCAE_ENABLE_KOKKOS
#include <Kokkos_Core.hpp>
#endif

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {
using namespace chipcae::mesh;
using Clock = std::chrono::steady_clock;

void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}

template <class A, class B>
void check_equal(const A& actual, const B& expected, std::string_view field) {
    if (actual != expected) {
        std::ostringstream message;
        message << field << " actual=" << actual << " expected=" << expected;
        throw std::runtime_error(message.str());
    }
}

class Fd {
public:
    explicit Fd(int fd) : fd_(fd) {}
    ~Fd() {
        if (fd_ >= 0)
            close(fd_);
    }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    int get() const { return fd_; }
    void reset() {
        if (fd_ >= 0)
            close(fd_);
        fd_ = -1;
    }

private:
    int fd_;
};

int duplicate_to(int from, int to) {
    int result;
    do {
        result = dup2(from, to);
    } while (result < 0 && errno == EINTR);
    return result;
}

std::uint64_t add(std::uint64_t a, std::uint64_t b) {
    require(b <= std::numeric_limits<std::uint64_t>::max() - a, "byte sum overflow");
    return a + b;
}

std::uint64_t multiply(std::uint64_t a, std::uint64_t b) {
    require(a == 0 || b <= std::numeric_limits<std::uint64_t>::max() / a, "byte product overflow");
    return a * b;
}

std::uint64_t array_bytes(const HexMeshArrays& mesh) {
    std::uint64_t bytes = 0;
    const auto count = [&bytes]<class T>(const std::vector<T>& array) {
        bytes = add(bytes, multiply(static_cast<std::uint64_t>(array.capacity()), sizeof(T)));
    };
    count(mesh.vertices);
    count(mesh.hex);
    count(mesh.attribute);
    count(mesh.bdr_quad);
    count(mesh.bdr_attribute);
    count(mesh.elem_gid);
    count(mesh.node_gid);
    count(mesh.partitioning);
    count(mesh.node_layer);
    count(mesh.copper_layer_of_layer);
    count(mesh.copper_phi);
    count(mesh.node_column);
    count(mesh.attr_frame);
    count(mesh.nodes);
    return bytes;
}

std::int64_t rss_kib() {
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0)
        throw std::runtime_error("getrusage failed");
    require(usage.ru_maxrss >= 0, "negative ru_maxrss");
#ifdef __APPLE__
    const auto kib = static_cast<std::uint64_t>(usage.ru_maxrss) / 1024;
#else
    const auto kib = static_cast<std::uint64_t>(usage.ru_maxrss);
#endif
    require(kib <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max() / 1024),
            "ru_maxrss exceeds signed byte capacity");
    return static_cast<std::int64_t>(kib);
}

StackModel stack() {
    StackModel model;
    model.id = "grid_build_scale";
    model.outline.box = {0, 0, 0.02, 0.02};
    const std::array<std::string, 3> materials{"organic", "silicon", "copper"};
    for (std::size_t i = 0; i < 6; ++i) {
        Layer layer;
        layer.name = "layer_" + std::to_string(i + 1);
        layer.kind = "Explicit";
        layer.material = materials[i % materials.size()];
        layer.thickness = 1e-4;
        layer.n_elem_min = 8;
        layer.grading = 1;
        model.layers.push_back(layer);
    }
    return model;
}

struct Result {
    Local nx = 0, ny = 0;
    std::string mode;
    std::int64_t rss = 0;
    std::uint64_t cells = 0, nodes = 0, bytes = 0;
    double seconds = 0;
};

Result measure(Local nx, Local ny, const std::string& mode) {
    Result result;
    result.nx = nx;
    result.ny = ny;
    result.mode = mode;
    if (mode == "idle") {
        result.rss = rss_kib();
        return result;
    }
    require(mode == "build", "expected idle or build mode");
    const auto model = stack();
    GridOptions options;
    options.nx = nx;
    options.ny = ny;
    options.levels = 1;
    options.ranks = 1;
    options.max_ratio = 5;
    options.cell_budget = 2000000;
    options.snap_tol = 1e-14;
    options.kz_min = 4;
    const auto start = Clock::now();
    auto built = build_tensor_grid(model, options);
    const auto end = Clock::now();
    // Sample before error messages, layer_divisions, or validation allocations.
    result.rss = rss_kib();
    result.seconds = std::chrono::duration<double>(end - start).count();
    if (!built)
        throw std::runtime_error("build_tensor_grid: " + built.error().path + ": " +
                                 built.error().reason);
    const auto& mesh = built.value(); // Retain the returned mesh without copying it.
    const auto divisions = layer_divisions(model, mesh);
    if (!divisions)
        throw std::runtime_error("layer_divisions: " + divisions.error().path + ": " +
                                 divisions.error().reason);
    require(divisions.value() == std::vector<Local>({8, 8, 8, 8, 8, 8}),
            "layer_divisions expected {8,8,8,8,8,8}");
    require(mesh.grid_report.padding == std::array<std::size_t, 2>{0, 0}, "padding expected {0,0}");
    const auto x = static_cast<std::uint64_t>(nx);
    const auto y = static_cast<std::uint64_t>(ny);
    check_equal(mesh.axes[0].size(), x + 1, "x axis length");
    check_equal(mesh.axes[1].size(), y + 1, "y axis length");
    check_equal(mesh.axes[2].size(), 49U, "z axis length");
    const auto cells = multiply(multiply(x, y), 48);
    const auto nodes = multiply(multiply(x + 1, y + 1), 49);
    check_equal(mesh.hex.size(), multiply(8, cells), "hex length");
    check_equal(mesh.vertices.size(), multiply(3, nodes), "vertices length");
    check_equal(mesh.grid_report.void_cells, 0, "void cells");
    result.cells = mesh.hex.size() / 8;
    result.nodes = mesh.vertices.size() / 3;
    result.bytes = array_bytes(mesh);
    require(std::isfinite(result.seconds) && result.seconds > 0,
            "nonpositive/nonfinite build time");
    return result;
}

template <class T>
T number(std::string_view input) {
    T value{};
    const auto parsed = std::from_chars(input.data(), input.data() + input.size(), value);
    require(parsed.ec == std::errc{} && parsed.ptr == input.data() + input.size() && !input.empty(),
            "invalid result number: " + std::string(input));
    return value;
}

template <>
double number<double>(std::string_view input) {
    std::istringstream stream{std::string(input)};
    stream.imbue(std::locale::classic());
    double value{};
    stream >> std::noskipws >> value;
    require(stream && stream.eof(), "invalid result number: " + std::string(input));
    return value;
}

Result parse(std::string_view line, Local nx, Local ny, const std::string& mode) {
    require(line.ends_with('\n'), "incomplete child result line");
    line.remove_suffix(1);
    require(line.starts_with("GRID_SCALE_V1 "), "missing child result version");
    line.remove_prefix(std::string_view("GRID_SCALE_V1 ").size());
    const auto field = [&line](std::string_view key, bool last = false) {
        require(line.starts_with(key), "missing/duplicate/out-of-order field " + std::string(key));
        line.remove_prefix(key.size());
        const auto end = line.find(' ');
        require(last ? end == std::string_view::npos : end != std::string_view::npos,
                "missing or trailing child result fields");
        const auto value = line.substr(0, end);
        line = last ? std::string_view{} : line.substr(end + 1);
        return value;
    };
    Result result;
    result.nx = number<Local>(field("nx="));
    result.ny = number<Local>(field("ny="));
    result.mode = std::string(field("mode="));
    result.rss = number<std::int64_t>(field("rss_kib="));
    result.cells = number<std::uint64_t>(field("cells="));
    result.nodes = number<std::uint64_t>(field("nodes="));
    result.bytes = number<std::uint64_t>(field("array_bytes="));
    result.seconds = number<double>(field("seconds=", true));
    check_equal(result.nx, nx, "child nx");
    check_equal(result.ny, ny, "child ny");
    check_equal(result.mode, mode, "child mode");
    require(result.rss >= 0 && result.rss <= std::numeric_limits<std::int64_t>::max() / 1024,
            "invalid child RSS");
    if (mode == "build") {
        check_equal(result.cells, multiply(multiply(nx, ny), 48), "child cells");
        check_equal(result.nodes, multiply(multiply(nx + 1, ny + 1), 49), "child nodes");
        require(result.bytes > 0 && std::isfinite(result.seconds) && result.seconds > 0,
                "invalid child bytes/duration");
    } else {
        require(result.cells == 0 && result.nodes == 0 && result.bytes == 0 &&
                    std::isfinite(result.seconds) && std::abs(result.seconds) <= 0,
                "invalid idle result");
    }
    return result;
}

Result launch(const std::string& executable, Local n, const std::string& mode) {
    const auto count = std::to_string(n);
    int descriptors[2];
    require(pipe(descriptors) == 0, "pipe failed");
    Fd input(descriptors[0]), output(descriptors[1]);
    const auto pid = fork();
    require(pid >= 0, "fork failed");
    if (pid == 0) {
        input.reset();
        if (duplicate_to(output.get(), STDOUT_FILENO) < 0)
            _exit(126);
        output.reset();
        execl(executable.c_str(),
              executable.c_str(),
              "child",
              count.c_str(),
              count.c_str(),
              mode.c_str(),
              static_cast<char*>(nullptr));
        _exit(127);
    }
    output.reset();
    // Drain even overlong output, then always reap before parsing or allocating
    // error messages.
    std::array<char, 4096> buffer{};
    std::array<char, 512> chunk{};
    std::size_t used = 0;
    bool overflow = false;
    int read_error = 0;
    for (;;) {
        const auto got = read(input.get(), chunk.data(), chunk.size());
        if (got < 0 && errno == EINTR)
            continue;
        if (got < 0) {
            read_error = errno;
            break;
        }
        if (got == 0)
            break;
        const auto size = static_cast<std::size_t>(got);
        if (size <= buffer.size() - used) {
            std::memcpy(buffer.data() + used, chunk.data(), size);
            used += size;
        } else {
            overflow = true;
        }
    }
    input.reset();
    int status = 0;
    pid_t waited;
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);
    const auto context = "child n=" + count + " mode=" + mode;
    require(waited == pid, context + " waitpid failed");
    if (WIFSIGNALED(status))
        throw std::runtime_error(context + " terminated by signal " +
                                 std::to_string(WTERMSIG(status)));
    require(WIFEXITED(status), context + " abnormal termination status=" + std::to_string(status));
    check_equal(WEXITSTATUS(status), 0, context + " exit code");
    require(read_error == 0, context + " read failed errno=" + std::to_string(read_error));
    require(!overflow, context + " overlong result");
    try {
        return parse(std::string_view(buffer.data(), used), n, n, mode);
    } catch (const std::exception& error) {
        throw std::runtime_error(context + " exit code=0: " + error.what());
    }
}

void child(Local nx, Local ny, const std::string& mode) {
    // Preserve a protocol descriptor, routing all library stdout diagnostics to
    // stderr.
    Fd protocol(dup(STDOUT_FILENO));
    require(protocol.get() >= 0, "dup protocol failed");
    require(duplicate_to(STDERR_FILENO, STDOUT_FILENO) >= 0, "redirect diagnostics failed");
    // Each exec child owns its runtime, including idle children so startup RSS
    // is subtracted on the same basis as the measured builds.
#ifdef CHIPCAE_ENABLE_KOKKOS
    Kokkos::ScopeGuard guard;
#endif
    const auto result = measure(nx, ny, mode);
    std::cout.flush();
    require(static_cast<bool>(std::cout), "diagnostic flush failed");
    std::ostringstream line;
    line << std::setprecision(17) << "GRID_SCALE_V1 nx=" << result.nx << " ny=" << result.ny
         << " mode=" << result.mode << " rss_kib=" << result.rss << " cells=" << result.cells
         << " nodes=" << result.nodes << " array_bytes=" << result.bytes
         << " seconds=" << result.seconds << '\n';
    const auto text = line.str();
    std::size_t sent = 0;
    while (sent < text.size()) {
        const auto wrote = write(protocol.get(), text.data() + sent, text.size() - sent);
        if (wrote < 0 && errno == EINTR)
            continue;
        require(wrote > 0, "write result failed");
        sent += static_cast<std::size_t>(wrote);
    }
}

void parent(const std::string& executable) {
    std::array<double, 2> seconds{};
    std::vector<std::string> failures;
    std::size_t size_index = 0;
    for (const Local n : {72, 144}) {
        const auto idle = launch(executable, n, "idle");
        const std::array<Result, 2> builds{launch(executable, n, "build"),
                                           launch(executable, n, "build")};
        check_equal(builds[0].cells, builds[1].cells, "deterministic cells");
        check_equal(builds[0].nodes, builds[1].nodes, "deterministic nodes");
        check_equal(builds[0].bytes, builds[1].bytes, "deterministic array_bytes");
        std::int64_t worst_delta = std::numeric_limits<std::int64_t>::min();
        double worst_ratio = -std::numeric_limits<double>::infinity();
        std::size_t repetition = 0;
        for (const auto& build : builds) {
            std::cerr << std::setprecision(12) << "SAMPLE n=" << n << " repetition=" << ++repetition
                      << " idle_rss_kib=" << idle.rss << " build_rss_kib=" << build.rss
                      << " array_bytes=" << build.bytes << " seconds=" << build.seconds << '\n';
            const auto delta = build.rss - idle.rss;
            const auto signed_bytes = delta * 1024;
            const auto budget = add(multiply(3, build.bytes), 33554432);
            worst_delta = std::max(worst_delta, delta);
            worst_ratio = std::max(
                worst_ratio, static_cast<double>(signed_bytes) / static_cast<double>(build.bytes));
            if (signed_bytes > 0 && static_cast<std::uint64_t>(signed_bytes) > budget) {
                std::ostringstream message;
                message << "memory_budget n=" << n << " delta_rss_kib=" << delta
                        << " delta_bytes=" << signed_bytes << " array_bytes=" << build.bytes
                        << " budget_bytes=" << budget << " (3*array_bytes+33554432)";
                failures.push_back(message.str());
            }
        }
        seconds[size_index++] = std::min(builds[0].seconds, builds[1].seconds);
        std::cout << std::setprecision(12) << "SCALE n=" << n << " cells=" << builds[0].cells
                  << " nodes=" << builds[0].nodes << " array_bytes=" << builds[0].bytes
                  << " delta_rss_kib=" << worst_delta << " ratio=" << worst_ratio
                  << " seconds=" << seconds[size_index - 1] << '\n';
    }
    const auto scaling = seconds[1] / seconds[0];
    if (!std::isfinite(scaling) || scaling > 5.0) {
        std::ostringstream message;
        message << "time_scaling t2/t1=" << scaling << " expected <=5.0";
        failures.push_back(message.str());
    }
    for (const auto& failure : failures)
        std::cerr << "FAIL: " << failure << '\n';
    require(failures.empty(), "grid build scale acceptance budget failed");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            parent(std::filesystem::canonical(argv[0]).string());
        } else {
            require(argc == 5 && std::string_view(argv[1]) == "child",
                    "usage: [child <nx> <ny> <idle|build>]");
            const auto nx = number<Local>(argv[2]);
            const auto ny = number<Local>(argv[3]);
            require(nx > 0 && ny > 0, "child dimensions must be positive");
            child(nx, ny, argv[4]);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
