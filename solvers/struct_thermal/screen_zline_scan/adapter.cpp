#include "grid.hpp"
#include "limits.hpp"

#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string_view>

namespace chipcae::solvers::struct_thermal::detail {
void assemble(const Problem&, Level&, V, V, Operator);
bool representable(const Level&, V, GlobalReduction&);
} // namespace chipcae::solvers::struct_thermal::detail

namespace {
using namespace chipcae::solvers::struct_thermal;
using namespace chipcae::solvers::struct_thermal::detail;

// Observe the committed kernel through its reduction interface. Copy the
// iterate and recursive residual BEFORE the native true-residual replacement.
struct Record final : GlobalReduction {
    Level& fine;
    V x;
    Result& result;
    bool trace;
    OrderedSum native{nullptr};
    std::ofstream fields;
    enum Phase { norm, recursive, actual, rho, denominator } phase = norm;
    double bb = 0;
    int limit;

    Record(Level& a, V solution, Result& r, bool full, int n)
        : fine(a), x(solution), result(r), trace(full), fields("fields.bin", std::ios::binary),
          limit(n) {
        fields.exceptions(std::ios::badbit | std::ios::failbit);
    }
    void save(V v) {
        Field field(9 * 7 * 12);
        fine.grid.collect(v, field, native, "snapshot");
        fields.write(reinterpret_cast<const char*>(field.data()), field.size() * sizeof(double));
    }
    double sum(V columns) override {
        double d = native.sum(columns);
        switch (phase) {
        case norm:
            bb = d;
            phase = recursive;
            break;
        case recursive:
            std::cout << "rr " << result.iterations << ' ' << d << '\n';
            if (trace) {
                save(x);
                save(fine.b);
            }
            phase = d <= 1e-24 * bb || result.iterations == limit ? actual : rho;
            break;
        case actual:
            std::cout << "check " << result.iterations << ' ' << d << '\n';
            phase = rho;
            break;
        case rho:
            std::cout << "rho " << result.iterations << ' ' << d << '\n';
            phase = denominator;
            break;
        case denominator:
            std::cout << "pAp " << result.iterations << ' ' << d << '\n';
            phase = recursive;
            break;
        }
        return d;
    }
    void assemble(std::span<double> f) override { native.assemble(f); }
};

int run(bool trace) {
    Problem p;
    p.x.resize(10);
    p.y.resize(8);
    p.z.resize(13);
    for (auto v : {&p.x, &p.y, &p.z}) {
        for (double& u : *v)
            std::cin >> u;
        if (!valid_axis(*v))
            return 2;
    }
    double a, j, power;
    Options o;
    o.blocks = {3, 2, 1};
    if (!(std::cin >> a >> j >> power >> o.max_iterations) ||
        !(a >= 1 && a <= 1000 && j >= 1 && j <= 10000 && power >= 0 && power <= .03) ||
        o.max_iterations < 1 || o.max_iterations > 120)
        return 2;
    p.materials = {{Tensor::diag3, {1, 1, 1}}, {Tensor::diag3, {j * a, j, j}}};
    for (int col = 0; col < 63; ++col)
        for (char k : std::string_view("AAAaaaAAAaaa"))
            p.material.push_back(k == 'a');
    p.ambient_K = p.bottom_K = 308.15;
    p.h = 5000;
    p.sources = {{{.21 * p.x.back(), .33 * p.y.back(), .52 * p.z.back()},
                  {.61 * p.x.back(), .73 * p.y.back(), .86 * p.z.back()},
                  power}};
    Coarsening plan(p);
    for (int nx = 9, ny = 7; nx > 1 || ny > 1;) {
        auto [sx, sy] = plan.next(nx, ny);
        std::cout << "step " << sx << ' ' << sy << '\n';
        nx = (nx + sx - 1) / sx;
        ny = (ny + sy - 1) / sy;
    }
    LocalHalo halo(nullptr);
    OrderedSum red(nullptr);
    Level fine(Grid(9, 7, 12, 3, 2, halo, nullptr));
    auto n = fine.grid.size;
    auto rhs = zero_field("rhs", n), source = zero_field("source", n), x = zero_field("rise", n);
    assemble(p, fine, source, rhs, o.op);
    if (!representable(fine, rhs, red))
        return 2;
    Result r;
    r.reference_K = p.bottom_K;
    Record output(fine, x, r, trace, o.max_iterations);
    bool ok = pcg(p, o, fine, rhs, x, r, halo, output);
    output.save(x);
    output.fields.close();
    if (ok) {
        auto collect = [&](V v, Field& out, bool bottom = false) {
            out.resize(bottom ? 63 : 756);
            fine.grid.collect(v, out, red, "collect", bottom);
        };
        collect(x, r.rise);
        collect(rhs, r.rhs);
        collect(source, r.source_W);
        collect(fine.gx, r.op.gx);
        collect(fine.gy, r.op.gy);
        collect(fine.gz, r.op.gz);
        collect(fine.gz, r.op.bottom, true);
        auto audited = audit(p, o, std::move(r), nullptr);
        ok = bool(audited);
        if (ok)
            r = std::move(audited.value());
    }
    std::cout << "result " << r.iterations << ' ' << r.true_relative_residual << '\n';
    return ok ? 0 : 1;
}
} // namespace
int main(int argc, char** argv) {
    Kokkos::ScopeGuard runtime(argc, argv);
    std::cout << std::setprecision(17);
    return run(argc == 2 && std::string_view(argv[1]) == "diagnostic");
}
