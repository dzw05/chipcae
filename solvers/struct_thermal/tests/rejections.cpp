#include "../src/grid.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

using namespace chipcae::solvers::struct_thermal;
using namespace chipcae::solvers::struct_thermal::detail;
namespace {
void check(bool ok, const char* name) {
    if (!ok)
        throw std::runtime_error(name);
    std::cout << name << std::endl;
}
void error(const chipcae::mesh::Expected<Result>& r,
           const char* path,
           const char* reason,
           const char* name) {
    check(!r && r.error().path == path && r.error().reason == reason, name);
}
Problem problem() {
    Problem p;
    p.x = p.y = p.z = {0, 1};
    p.materials = {{Tensor::scalar, {1, 1, 1}}};
    p.material = {0};
    return p;
}
constexpr double inf = std::numeric_limits<double>::infinity();
constexpr double nan = std::numeric_limits<double>::quiet_NaN();
// A nonfinite remote contribution enters through the supported reduction interface.
class RemoteSum final : public GlobalReduction {
    OrderedSum local{nullptr};

public:
    int calls = 0;
    int bad_call = 0;
    double sum(DeviceField columns) override {
        ++calls;
        const double value = local.sum(columns);
        return calls == bad_call ? value + inf : value;
    }
    void assemble(std::span<double>) override {}
};
bool pcg_case(double rhs_value, double initial, int budget, RemoteSum& red) {
    auto p = problem();
    LocalHalo halo(nullptr);
    Level a(Grid(1, 1, 1, 1, 1, halo, nullptr));
    auto b = a.grid.blocks.front();
    auto q = b.base(0);
    auto gz = Kokkos::create_mirror_view(a.gz);
    gz(q - 1) = 1;
    Kokkos::deep_copy(a.gz, gz);
    auto rhs = zero_field("test rhs", a.grid.size);
    auto x = zero_field("test x", a.grid.size);
    auto hr = Kokkos::create_mirror_view(rhs), hx = Kokkos::create_mirror_view(x);
    hr(q) = rhs_value;
    hx(q) = initial;
    Kokkos::deep_copy(rhs, hr);
    Kokkos::deep_copy(x, hx);
    Options o;
    o.max_iterations = budget;
    Result r;
    return pcg(p, o, a, rhs, x, r, halo, red);
}
void pcg_rejections() {
    for (int call : {3, 4}) {
        RemoteSum bad, good;
        bad.bad_call = call;
        check(!pcg_case(1, 0, 120, bad) && bad.calls == call,
              call == 3 ? "rho_nonfinite" : "denom_nonfinite");
        check(pcg_case(1, 0, 120, good), "finite_remote_contribution_positive");
    }
    RemoteSum a, b, c, d;
    check(!pcg_case(1, inf, 0, a) && a.calls == 3, "actual_squared_nonfinite");
    check(pcg_case(1, 1, 0, b), "actual_squared_finite_positive");
    check(!pcg_case(0, 1e-170, 0, c) && c.calls == 5, "actual_squared_underflow");
    check(pcg_case(0, 0, 0, d), "actual_zero_residual_positive");
}
void validation_rejections() {
    for (double value : {0., -1., inf, nan}) {
        for (bool bottom : {false, true}) {
            auto p = problem();
            (bottom ? p.bottom_K : p.ambient_K) = value;
            error(solve(p),
                  "solve",
                  "expected positive Kelvin, Robin h and iteration budget",
                  bottom ? "bottom_invalid" : "ambient_invalid");
            (bottom ? p.bottom_K : p.ambient_K) = 300;
            check(bool(solve(p)), "kelvin_positive");
        }
    }
    for (int budget : {0, -1}) {
        Options o;
        o.max_iterations = budget;
        error(solve(problem(), o),
              "solve",
              "expected positive Kelvin, Robin h and iteration budget",
              "iteration_nonpositive");
        o.max_iterations = 1;
        check(bool(solve(problem(), o)), "iteration_positive");
    }
    Options o;
    o.op = static_cast<Operator>(99);
    error(solve(problem(), o),
          "solve",
          "invalid operator or count limit exceeded",
          "unknown_operator");
    o.op = Operator::stencil;
    check(bool(solve(problem(), o)), "known_operator_positive");
    for (int axis = 0; axis < 3; ++axis) {
        for (double value : {inf, nan}) {
            auto p = problem();
            std::vector<Triple> k{{1, 1, 1}};
            std::vector<std::uint8_t> direction{0};
            k[0][axis] = value;
            auto r = mapped_problem(Tensor::diag3, p.x, p.y, p.z, k, p.material, direction, 0);
            check(!r && r.error().path == "mapping" && r.error().reason == "invalid conductivity",
                  "mapped_k_nonfinite");
            k[0][axis] = 1;
            check(bool(mapped_problem(Tensor::diag3, p.x, p.y, p.z, k, p.material, direction, 0)),
                  "mapped_k_finite_positive");
        }
    }
}
void audit_rejections() {
    auto p = problem();
    auto baseline = solve(p);
    check(bool(baseline), "audit_baseline");
    for (double rise : {inf, 1.}) {
        auto bad = baseline.value();
        bad.rise[0] = rise;
        error(audit(p, {}, std::move(bad), nullptr),
              "audit",
              std::isfinite(rise) ? "heat balance failed" : "nonfinite flux",
              std::isfinite(rise) ? "audit_cell_balance" : "audit_nonfinite_defect");
        auto good = baseline.value();
        check(bool(audit(p, {}, std::move(good), nullptr)), "audit_rise_positive");
    }
    for (bool robin : {false, true}) {
        auto bad_metric = baseline.value();
        (robin ? bad_metric.balance.max_robin_error_W : bad_metric.balance.max_cell_W) = 1e-8;
        error(audit(p, {}, std::move(bad_metric), nullptr),
              "audit",
              "heat balance failed",
              robin ? "audit_robin_gate" : "audit_cell_gate");
        auto good_metric = baseline.value();
        check(bool(audit(p, {}, std::move(good_metric), nullptr)), "audit_metric_positive");
    }
    auto global_input = p;
    global_input.sources = {{{0, 0, 0}, {1, 1, 1}, 5e-9}};
    auto bad = baseline.value();
    bad.source_W[0] = 5e-9;
    error(audit(global_input, {}, std::move(bad), nullptr),
          "audit",
          "heat balance failed",
          "audit_global_balance");
    auto good = baseline.value();
    check(bool(audit(p, {}, std::move(good), nullptr)), "audit_source_positive");
    auto with_input = p;
    with_input.sources = {{{0, 0, 0}, {1, 1, 1}, 5e-9}};
    bad = baseline.value();
    error(audit(with_input, {}, std::move(bad), nullptr),
          "audit",
          "heat balance failed",
          "audit_input_balance");
    good = baseline.value();
    check(bool(audit(p, {}, std::move(good), nullptr)), "audit_input_positive");
}
void reader_size_rejection(const char* cli) {
    namespace fs = std::filesystem;
    auto pattern = (fs::temp_directory_path() / "struct-rejections-XXXXXX").string();
    check(mkdtemp(pattern.data()) != nullptr, "temporary_directory");
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{pattern};
    const auto input = (cleanup.path / "input").string();
    const auto output = (cleanup.path / "output").string();
    const auto diagnostic = (cleanup.path / "stderr").string();
    {
        std::ofstream f(input);
        f << "1 1 1 0 1 0 1 0 1 scalar 1 1 1 1 0 0 0 300 300 2 0 1 A 0 0 0 1 1 1 0\n";
    }
    auto run = [&] {
        const auto pid = fork();
        check(pid >= 0, "fork_product");
        if (pid == 0) {
            if (!freopen(diagnostic.c_str(), "w", stderr) || !freopen("/dev/null", "w", stdout))
                _exit(126);
            execl(cli, cli, "solve", input.c_str(), output.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }
        int status = 0;
        check(waitpid(pid, &status, 0) == pid && WIFEXITED(status), "product_exited");
        return WEXITSTATUS(status);
    };
    check(run() == 0, "reader_size_positive");
    // resize_file uses truncate: the appended extent is a hole, not 512 MiB of writes.
    fs::resize_file(input, 512ULL * 1024 * 1024 + 1);
    check(run() != 0, "reader_size_rejected");
    std::ifstream f(diagnostic);
    std::string message((std::istreambuf_iterator<char>(f)), {});
    check(message == "file too large\n", "reader_size_specific_error");
}
} // namespace
int main(int argc, char** argv) {
    try {
        check(argc == 2, "product_path_argument");
        reader_size_rejection(argv[1]);
        error(solve(problem()), "runtime", "Kokkos must be active", "kokkos_inactive");
        Kokkos::ScopeGuard guard;
        check(bool(solve(problem())), "kokkos_active_positive");
        validation_rejections();
        pcg_rejections();
        audit_rejections();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
