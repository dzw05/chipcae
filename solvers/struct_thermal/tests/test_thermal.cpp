#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <Kokkos_Core.hpp>
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
using namespace chipcae::solvers::struct_thermal;

namespace {
void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
void near(double a, double b, double tol) {
    check(std::abs(a - b) <= tol, "absolute tolerance exceeded");
}

Field axis(int n, double size = 1) {
    Field v(n + 1);
    for (int i = 0; i <= n; ++i)
        v[i] = size * (double(i) / n);
    return v;
}
Problem grid(int n, int m, int l) {
    Problem p;
    p.x = axis(n);
    p.y = axis(m);
    p.z = axis(l);
    p.materials = {{Tensor::diag3, {1.5, .7, 1}}};
    p.material.resize(n * m * l);
    return p;
}
Result run(const Problem& p, const Options& opts = {}) {
    auto s = solve(p, opts);
    if (!s)
        throw std::runtime_error(s.error().path + " " + s.error().reason);
    auto& r = s.value();
    const auto& a = r.balance;
    std::cout << " n=" << r.rise.size() << " levels=" << r.levels << " its=" << r.iterations
              << " rel=" << r.true_relative_residual << " cell_W=" << a.max_cell_W
              << " global_W=" << a.global_W << " jump_W=" << a.max_jump_W << '\n';
    check(r.rise.size() == p.material.size() && r.rise.size() == a.cell_W.size(), "missing cells");
    check(r.true_relative_residual <= 3e-10, "true residual");
    check(a.max_cell_W < 1e-8 && std::abs(a.global_W) < 1e-9, "balance");
    for (int d = 0; d < 4; ++d)
        near(a.side_W[d], 0, 1e-12);
    near(a.input_W, a.injected_W, 1e-12);
    near(a.external_W, a.injected_W, 1e-9);
    check(a.max_jump_W < 1e-8 && a.max_robin_error_W < 1e-9, "face closure");
    return std::move(r);
}

void sources() {
    auto p = grid(2, 1, 1);
    p.sources = {{{.1, 0, 0}, {.6, 1, 1}, 5}, {{.5, 0, 0}, {1, 1, 1}, .5}};
    std::size_t count = 0;
    Options opts;
    opts.intersection = [&](const Intersection& x) {
        if (count == 0) {
            near(x.centroid[0], .3, 1e-14);
            near(x.load.watts, 4, 1e-14);
        }
        ++count;
    };
    auto r = run(p, opts);
    check(count == 3 && r.loads.size() == 2, "source intersections");
    auto& s = r.loads[0];
    near(s.volume, .5, 1e-14);
    near(s.watts, 5, 1e-14);
    near(s.geometry_Wm[0], 1.75, 1e-14);
    near(s.discrete_Wm[0], 1.75, 1e-14);
    near(r.source_W[0], 4, 1e-14);
    near(r.source_W[1], 1.5, 1e-14);
    p.sources = {{{.05, .1, .2}, {.15, .3, .4}, 2}};
    auto a = run(p).loads.at(0);
    near(a.volume, .004, 1e-14);
    for (int d = 0; d < 3; ++d) {
        near(a.geometry_Wm[d], .2 * (d + 1), 1e-14);
        near(a.discrete_Wm[d], d ? 1 : .5, 1e-14);
    }
}

void invalid() {
    auto p = grid(9, 8, 4);
    auto zero = run(p);
    check(zero.iterations == 0, "zero right hand side");
    auto q = p;
    q.materials[0].tensor = Tensor::inplane2_kz;
    auto s = solve(q);
    check(!s && s.error().reason.find("UNSUPPORTED") != std::string::npos, "unsupported tensor");
    q = p;
    q.materials[0].k[2] = 0;
    check(!solve(q), "nonpositive diagonal");
    q = p;
    q.material[0] = 4;
    check(!solve(q), "bad index");
    q = p;
    q.x[1] = 0;
    check(!solve(q), "collapsed cell");
    q = p;
    q.z[1] = std::numeric_limits<double>::quiet_NaN();
    check(!solve(q), "NaN");
    q = p;
    q.x = axis(9, 1e-180);
    q.y = axis(8, 1e-180);
    check(!solve(q), "underflowed conducting area");
    q = p;
    q.sources = {{{0, 0, 0}, {1, 1, 1}, 1e-200}};
    check(!solve(q), "nonzero load with underflowed norm must not falsely converge");
    q = p;
    q.h = -2;
    check(!solve(q), "negative h");
    q = p;
    q.sources = {{{0, 0, 0}, {1, 1, 1.1}, 1}};
    check(!solve(q), "outside domain");
    q.sources[0].hi[2] = 0;
    check(!solve(q), "zero volume");
    Options o;
    o.blocks = {1, 1, 2};
    check(!solve(p, o), "split z line");
    o.blocks = {1, 1, 1};
    o.max_iterations = 1;
    p.ambient_K = 310;
    check(!solve(p, o), "iteration limit must not return success");
}

void layered() {
    auto p = grid(9, 7, 4);
    p.x[2] = .19;
    p.y[3] = .37;
    p.z = {0, .02, .2, .65, 1};
    p.materials = {{Tensor::scalar, {.4}},
                   {Tensor::diag3, {5, 3, 1.2}},
                   {Tensor::scalar, {40}},
                   {Tensor::scalar, {.25}}};
    for (std::size_t i = 0; i < p.material.size(); ++i)
        p.material[i] = i % 4;
    p.ambient_K = 306;
    p.h = 3;
    double total = 1. / 3;
    const double k[] = {.4, 1.2, 40, .25};
    for (int i = 0; i < 4; ++i)
        total += (p.z[i + 1] - p.z[i]) / k[i];
    std::size_t faces = 0;
    Options o;
    o.face = [&](const Face& f) {
        ++faces;
        auto i = f.cell / 28, j = f.cell / 4 % 7;
        double q = (p.x[i + 1] - p.x[i]) * (p.y[j + 1] - p.y[j]) * 6 / total;
        near(f.out_W, f.axis != 2 ? 0 : (f.side == 5 ? q : -q), 1e-9);
        if (!f.side)
            near(f.neighbor_out_W, -f.out_W, 1e-10);
    };
    auto r = run(p, o);
    check(faces == 10 * 7 * 4 + 9 * 8 * 4 + 9 * 7 * 5, "all faces");
    double worst = 0;
    for (std::size_t c = 0; c < r.rise.size(); ++c) {
        int l = c % 4;
        double t = .5 * (p.z[l + 1] - p.z[l]) / k[l];
        for (int j = 0; j < l; ++j)
            t += (p.z[j + 1] - p.z[j]) / k[j];
        worst = std::max(worst, std::abs(r.rise[c] - 6 * t / total));
    }
    std::cout << "layered_max_K=" << worst << '\n';
    check(worst <= 1e-6, "layered solution");
}

void affine() {
    auto p = grid(3, 3, 3);
    p.x = {0, .08, .2, 1};
    p.y = {0, .23, .55, 1};
    p.z = {0, .02, .82, 1};
    auto r = run(p);
    const Field* axis[] = {&p.x, &p.y, &p.z};
    const Field* g[] = {&r.op.gx, &r.op.gy, &r.op.gz};
    Triple grad = {.4, -.9, 2};
    auto value = [&](int c) {
        double t = 0;
        for (int d = 2; d >= 0; --d, c /= 3)
            t += grad[d] * .5 * ((*axis[d])[c % 3] + (*axis[d])[c % 3 + 1]);
        return t;
    };
    double worst = 0;
    for (int c = 0; c < 27; ++c) {
        Triple width{};
        for (int d = 0, s = 9; d < 3; ++d, s /= 3) {
            auto j = c / s % 3;
            width[d] = (*axis[d])[j + 1] - (*axis[d])[j];
        }
        for (int d = 0, s = 9; d < 3; ++d, s /= 3)
            if (c / s % 3 != 2) {
                double exact =
                    -grad[d] * p.materials[0].k[d] * width[(d + 1) % 3] * width[(d + 2) % 3];
                double flux = g[d]->at(c) * (value(c) - value(c + s));
                check(std::isfinite(flux), "non-finite face");
                worst = std::max(worst, std::abs(flux / exact - 1));
            }
    }
    std::cout << "affine_max_relative=" << worst << '\n';
    check(worst <= 1e-9, "affine");
    // A compatible affine solution checks both z boundaries and the
    // insulating sides via the independent face ledger.
    p.ambient_K = 303;
    p.h = 2;
    Options opts;
    double zero = 0, relative = 0;
    opts.face = [&](const Face& f) {
        if (f.axis != 2) {
            zero = std::max(zero, std::abs(f.out_W));
            return;
        }
        int i = f.cell / 9, j = f.cell / 3 % 3;
        double flux = (f.side == 5 ? 2 : -2) * (p.x[i + 1] - p.x[i]) * (p.y[j + 1] - p.y[j]);
        relative = std::max(relative, std::abs(f.out_W / flux - 1));
        if (!f.side)
            relative = std::max(relative, std::abs(f.neighbor_out_W / flux + 1));
    };
    run(p, opts);
    std::cout << "affine_z_relative=" << relative << " transverse_W=" << zero << '\n';
    check(relative <= 1e-9 && zero < 1e-9, "compatible affine field");
}

// -div(K grad u) = 1.5 + .8 cos(pi x) cos(pi y), zero rise at
// the bottom, u' + 2u = 0 at the top. Exact column integrals.
void mms() {
    constexpr double pi = std::numbers::pi;
    double last = 0;
    for (int n : {8, 16, 32}) {
        auto p = grid(n, n, n);
        p.h = 2;
        auto integral = [&](int i) {
            return (std::sin(pi * p.x[i + 1]) - std::sin(pi * p.x[i])) / pi;
        };
        for (int i = 0; i < n; ++i)
            for (int j = 0; j < n; ++j)
                p.sources.push_back({{p.x[i], p.y[j], 0},
                                     {p.x[i + 1], p.y[j + 1], 1},
                                     1.5 / (n * n) + .8 * integral(i) * integral(j)});
        auto r = run(p);
        double w = pi * std::sqrt(2.2);
        double a =
            (w * std::sinh(w) + 2 * (std::cosh(w) - 1)) / (w * std::cosh(w) + 2 * std::sinh(w));
        double sum = 0;
        for (int c = 0; c < n * n * n; ++c) {
            double x = (c / n / n + .5) / n, y = (c / n % n + .5) / n, z = (c % n + .5) / n;
            double exact = z - .75 * z * z +
                           .8 * std::cos(pi * x) * std::cos(pi * y) *
                               (1 - std::cosh(w * z) + a * std::sinh(w * z)) / (w * w);
            double e = r.rise[c] - exact;
            sum += e * e;
        }
        double error = std::sqrt(sum / (n * n * n));
        std::cout << "L2=" << error;
        if (last > 0) {
            double order = std::log2(last / error);
            std::cout << " order=" << order;
            check(order >= 1.8, "MMS order");
        }
        std::cout << '\n';
        last = error;
    }
}

Problem thin(int nx, int ny, double aspect, double contrast, double anisotropy) {
    auto p = grid(nx, ny, 12);
    double h = .012 / nx / aspect;
    p.x = axis(nx, .012);
    p.y = axis(ny, .012);
    p.z = axis(12, 12 * h);
    p.z[5] = 4.8 * h;
    p.materials = {{Tensor::scalar, {1}},
                   {Tensor::diag3, {contrast * anisotropy, contrast, contrast}}};
    for (std::size_t c = 0; c < p.material.size(); ++c)
        p.material[c] = (c % 12 / 3) % 2;
    p.sources = {{{.0021, .005, 6 * h}, {.0065, .0082, 7.4 * h}, .12},
                 {{.008, .002, 9 * h}, {.009, .005, 11 * h}, .06}};
    return p;
}
void stress(std::string_view kind) {
    int low = 200, high = 0;
    double growth = 1;
    for (double x : {1., 10., 100., 1000., 10000.}) {
        if (kind != "contrast" && x > 1000)
            break;
        if (kind == "contrast" && x > 1 && x < 100)
            continue;
        auto p = thin(48,
                      48,
                      kind == "aspect" ? x : 4,
                      kind == "contrast" ? x : 1,
                      kind == "anisotropy" ? x : 1);
        std::cout << kind << '=' << x << std::flush;
        auto r = run(p);
        check(r.levels >= 3 && r.iterations <= 100, "bounded GMG");
        low = std::min(low, r.iterations);
        growth = std::max(growth, double(r.iterations) / low);
        high = std::max(high, r.iterations);
    }
    if (kind != "contrast") {
        std::cout << "growth=" << growth << " max/min=" << double(high) / low << '\n';
        // Measure increases along the sweep. Thinning can make the
        // exact line solves more effective, reducing the iteration count.
        check(growth <= 1.5, "iteration growth");
        if (kind == "anisotropy")
            check(2 * high <= 3 * low, "anisotropy spread");
    }
}

// Replay from the public row record; reconstruct its conductances directly
// from physical half-cell distances and tabulated directional conductivity.
void replay() {
    auto p = grid(7, 5, 4);
    p.x[1] = .02;
    p.y[3] = .46;
    p.z[2] = .39;
    p.h = 4;
    p.ambient_K = 299.7;
    p.materials.push_back({Tensor::diag3, {.3, 12, 2}});
    for (std::size_t i = 0; i < p.material.size(); ++i)
        p.material[i] = (i / 4 + i) % 3 == 1;
    p.sources = {{{.23, .25, .2}, {.9, .7, .65}, .04}};
    Options o;
    o.blocks = {2, 2, 1};
    auto r = run(p, o);
    const Field* g[] = {&r.op.gx, &r.op.gy, &r.op.gz};
    const Field* coord[] = {&p.x, &p.y, &p.z};
    double rr = 0, bb = 0;
    for (int c = 0; c < 140; ++c) {
        int pos[] = {c / 20, c / 4 % 5, c % 4};
        int step[] = {20, 4, 1};
        Triple w{};
        for (int d = 0; d < 3; ++d)
            w[d] = (*coord[d])[pos[d] + 1] - (*coord[d])[pos[d]];
        double t = r.rise[c], a = 0;
        for (int d = 0; d < 3; ++d) {
            int i = pos[d], s = step[d];
            double area = w[(d + 1) % 3] * w[(d + 2) % 3];
            auto& axis = *coord[d];
            double ra = w[d] / (2 * p.materials[p.material[c]].k[d] * area);
            if (i)
                a += g[d]->at(c - s) * (t - r.rise[c - s]);
            else if (d == 2) {
                near(r.op.bottom.at(c / 4), 1 / ra, 1e-12);
                a += r.op.bottom[c / 4] * t;
            }
            bool inside = i + 2 < int(axis.size());
            double rb = inside ? (axis[i + 2] - axis[i + 1]) /
                                     (2 * p.materials[p.material[c + s]].k[d] * area)
                               : 1 / (area * p.h);
            double expected = inside || d == 2 ? 1 / (ra + rb) : 0;
            near(g[d]->at(c), expected, 1e-12);
            a += g[d]->at(c) * (inside ? t - r.rise[c + s] : t);
        }
        near(r.rhs[c],
             r.source_W[c] + (pos[2] == 3 ? r.op.gz[c] * (p.ambient_K - p.bottom_K) : 0),
             1e-15);
        double e = a - r.rhs[c];
        near(e, r.balance.cell_W[c], 1e-13);
        rr += e * e;
        bb += r.rhs[c] * r.rhs[c];
    }
    double relative = std::sqrt(rr / bb);
    std::cout << "replayed_relative=" << relative << '\n';
    check(relative <= 3e-10, "replayed residual");
    near(relative, r.true_relative_residual, 1e-15);
}

void blocks() {
    auto p = thin(43, 39, 3, 100, 2);
    auto a = run(p);
    for (int n : {2, 3}) {
        Options o;
        o.blocks = {n, 2, 1};
        auto b = run(p, o);
        double worst = 0;
        for (std::size_t i = 0; i < a.rise.size(); ++i)
            worst = std::max(
                worst, std::abs(a.rise[i] - b.rise[i]) / std::max(1e-30, std::abs(a.rise[i])));
        std::cout << "block_relative=" << worst << '\n';
        check(worst <= 1e-12, "halo decomposition");
    }
}
} // namespace
int main(int argc, char** argv) {
    Kokkos::ScopeGuard guard(argc, argv);
    std::cout << std::setprecision(14) << "backend=" << Kokkos::DefaultExecutionSpace::name()
              << '\n';
    if (argc != 2)
        return 2;
    try {
        std::string_view name = argv[1];
        if (name == "sources")
            sources();
        else if (name == "invalid")
            invalid();
        else if (name == "layered")
            layered();
        else if (name == "affine")
            affine();
        else if (name == "mms")
            mms();
        else if (name == "replay")
            replay();
        else if (name == "blocks")
            blocks();
        else if (name == "anisotropy" || name == "contrast" || name == "aspect")
            stress(name);
        else
            return 2;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
