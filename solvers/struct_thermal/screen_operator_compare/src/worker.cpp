#include "backend_v1.hpp"

#include <cerrno>
#include <cstdio>
#include <exception>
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
    Exchange(FILE* f, bool send) : file(f), writing(send), remaining(SIZE_MAX) {}
    std::size_t bytes() const { return SIZE_MAX - remaining; }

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
        // Sample after all large writes, including worker teardown and IPC.
        if (writing)
            m.peak_rss_bytes = peak_rss();
        io(m.peak_rss_bytes);
    }
};

struct CloseFile {
    void operator()(FILE* f) const { std::fclose(f); }
};
using Stream = std::unique_ptr<FILE, CloseFile>;
Stream stream(int fd, const char* mode) {
    if (auto* f = fdopen(fd, mode))
        return Stream(f);
    close(fd);
    throw std::runtime_error("cannot open worker pipe");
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
    if (!std::filesystem::is_directory(scratch))
        throw std::runtime_error("invalid working directory");
    int fd[2];
    if (pipe(fd) != 0)
        throw std::runtime_error("worker pipe failed");
    // The single-threaded benchmark parent never initializes OpenMP or
    // Kokkos. Initialization, hierarchy lifetime and teardown are per row.
    pid_t pid = fork();
    if (pid < 0) {
        close(fd[0]);
        close(fd[1]);
        throw std::runtime_error("fork failed");
    }
    if (!pid) {
        close(fd[0]);
        try {
            auto output = stream(fd[1], "wb");
            auto row = execute(plan, mode);
            Exchange send(output.get(), true);
            send(row);
            _exit(std::fflush(output.get()) == 0 ? 0 : 1);
        } catch (const std::exception& e) {
            std::fprintf(stderr,
                         "structured thermal worker failed after %.9g s: %s\n",
                         elapsed(start),
                         e.what());
            _exit(1);
        }
    }
    close(fd[1]);
    Row row{};
    std::exception_ptr failure;
    try {
        auto input = stream(fd[0], "rb");
        Exchange receive(input.get(), false);
        receive(row);
        if (std::fgetc(input.get()) != EOF || std::ferror(input.get()))
            throw std::runtime_error("trailing worker bytes or pipe error");
        row.measured.exchange_bytes = receive.bytes();
    } catch (...) {
        failure = std::current_exception();
    }
    int status = 0;
    pid_t done;
    do {
        done = waitpid(pid, &status, 0);
    } while (done < 0 && errno == EINTR);
    if (done != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
        throw std::runtime_error("structured thermal worker failed");
    if (failure)
        std::rethrow_exception(failure);
    if (row.measured.process != std::size_t(pid))
        throw std::runtime_error("worker identity mismatch");
    row.measured.wall_s = elapsed(start);
    return row;
}
} // namespace chipcae::screen_compare::v1
