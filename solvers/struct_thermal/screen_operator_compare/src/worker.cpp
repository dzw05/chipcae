#include "backend_v1.hpp"

#include <cerrno>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

namespace chipcae::screen_compare::v1 {
namespace {
// This stream lives for one fork/wait only. Identical binary and ABI, no
// user-controlled input, no persistent pointers or JSON copies of CV data.
class Exchange {
    FILE* file;
    bool writing;
    std::size_t remaining;

    template <class T>
    void transfer(T* data, std::size_t n) {
        static_assert(std::is_trivially_copyable_v<T>);
        if (!n)
            return;
        if (n > remaining / sizeof(T) || (writing ? std::fwrite(data, sizeof(T), n, file)
                                                  : std::fread(data, sizeof(T), n, file)) != n)
            throw std::runtime_error("invalid worker stream");
        remaining -= n * sizeof(T);
    }
    template <class T>
    void io(T& v) {
        transfer(&v, 1);
    }
    template <class T>
    void array(T& v) {
        auto n = v.size();
        io(n);
        if (n > remaining / sizeof(typename T::value_type))
            throw std::runtime_error("bad field length");
        if (!writing)
            v.resize(n);
        transfer(v.data(), n);
    }
    void io(Field& v) { array(v); }
    void io(std::string& v) { array(v); }
    template <class... T>
    void fields(T&... v) {
        (io(v), ...);
    }
    template <class T, class F>
    void sequence(std::vector<T>& v, F element) {
        auto n = v.size();
        io(n);
        if (n > remaining / sizeof(std::size_t))
            throw std::runtime_error("bad row length");
        if (!writing)
            v.resize(n);
        for (auto& item : v)
            element(item);
    }

public:
    explicit Exchange(FILE* f) : file(f), writing(true), remaining(SIZE_MAX) {}
    Exchange(FILE* f, std::size_t bytes) : file(f), writing(false), remaining(bytes) {}

    void operator()(Row& row) {
        auto& g = row.actual;
        auto& m = row.measured;
        fields(row.mode,
               row.method,
               row.scenario,
               row.cells,
               g.bottom_K,
               g.ambient_K,
               g.reference_K,
               g.h_W_m2K);
        for (auto& axis : g.axes_m)
            io(axis);
        array(g.k_W_mK);
        array(g.sources);
        fields(m.hardware,
               m.compiler,
               m.backend,
               m.precision,
               m.pc,
               m.transfer,
               m.solver_revision,
               m.threads,
               m.max_iterations,
               m.tolerance,
               m.process,
               m.preparations,
               m.pc_builds,
               m.applies,
               m.solves,
               m.setup_s,
               m.pc_s,
               m.apply_s,
               m.solve_s,
               m.audit_s,
               m.peak_rss_bytes,
               m.sparse_builds,
               m.sparse_build_s,
               m.operator_bytes,
               m.hierarchy);
        for (auto& v : row.conductance.positive)
            io(v);
        fields(row.conductance.bottom, row.conductance.top);
        auto field = [&](Field& x) { io(x); };
        sequence(row.applied_to, field);
        sequence(row.ax_W, field);
        sequence(row.solutions, [&](Solve& s) {
            fields(s.power_scale,
                   s.source_W,
                   s.rhs_W,
                   s.rise_K,
                   s.flux_W,
                   s.iterations,
                   s.zero_rhs,
                   s.native_converged,
                   s.native_audit,
                   s.injected_W,
                   s.external_W,
                   s.max_jump_W,
                   s.failure);
            bool has = s.native_relative.has_value();
            io(has);
            if (has) {
                if (!writing)
                    s.native_relative.emplace();
                io(*s.native_relative);
            }
        });
        if (!writing && remaining)
            throw std::runtime_error("trailing worker bytes");
    }
};

struct CloseFile {
    void operator()(FILE* f) const { std::fclose(f); }
};
std::unique_ptr<FILE, CloseFile> scratch_file(const std::filesystem::path& dir) {
    auto path = (dir / "screen-XXXXXX").string();
    int fd = mkstemp(path.data());
    if (fd < 0)
        throw std::runtime_error("cannot create worker file");
    if (unlink(path.c_str()) == 0)
        if (auto f = fdopen(fd, "w+b"))
            return {f, CloseFile{}};
    close(fd);
    throw std::runtime_error("cannot open private worker stream");
}
} // namespace

std::size_t peak_rss() {
    struct rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0)
        throw std::runtime_error("RSS unavailable");
    std::size_t bytes = usage.ru_maxrss;
#ifndef __APPLE__
    bytes *= 1024;
#endif
    return bytes;
}

Row isolated(const RunPlanV1& plan, std::string_view mode, const std::filesystem::path& scratch) {
    auto start = Clock::now();
    auto stream = scratch_file(scratch);
    // The single-threaded benchmark parent never initializes OpenMP or
    // Kokkos. Initialization, hierarchy lifetime and teardown are per row.
    pid_t pid = fork();
    if (pid < 0)
        throw std::runtime_error("fork failed");
    if (!pid) {
        try {
            auto row = execute(plan, mode);
            Exchange send(stream.get());
            send(row);
            _exit(std::fflush(stream.get()) == 0 ? 0 : 1);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "N1 worker failed after %.9g s: %s\n", elapsed(start), e.what());
            _exit(1);
        }
    }
    int status = 0;
    pid_t done;
    do {
        done = waitpid(pid, &status, 0);
    } while (done < 0 && errno == EINTR);
    if (done != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
        throw std::runtime_error("N1 worker failed");
    if (std::fseek(stream.get(), 0, SEEK_END))
        throw std::runtime_error("worker seek failed");
    const auto bytes = std::ftell(stream.get());
    if (bytes <= 0 || std::fseek(stream.get(), 0, SEEK_SET))
        throw std::runtime_error("empty worker stream");
    Row row{};
    Exchange receive(stream.get(), bytes);
    receive(row);
    if (row.measured.process != std::size_t(pid))
        throw std::runtime_error("worker identity mismatch");
    row.measured.exchange_bytes = bytes;
    row.measured.wall_s = elapsed(start);
    return row;
}
} // namespace chipcae::screen_compare::v1
