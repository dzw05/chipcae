#include "grid.hpp"
#include "limits.hpp"

#include <chrono>
#include <cmath>
#include <limits>

namespace chipcae::solvers::struct_thermal::detail {

void Level::factor() {
    Timer phase(detailed(grid.timing), "factor_halo", grid.level);
    grid.halo->update(gx);
    grid.halo->update(gy);
    phase.next("factor_lines");
    auto x = gx, y = gy, z = gz, pivot = inv;
    for (auto block : grid.blocks)
        Kokkos::parallel_for(
            "factor z lines", block.columns(), KOKKOS_LAMBDA(int c) {
                const int sx = block.stride(), sy = block.nz + 2;
                auto q = block.base(c);
                double previous = 0;
                for (int k = 0; k < block.nz; ++k) {
                    auto p = q + k;
                    double down = z(p - 1);
                    double diagonal = x(p) + x(p - sx) + y(p) + y(p - sy) + z(p) + down;
                    previous = pivot(p) = 1 / (diagonal - previous * down * down);
                }
            });
}

// factor() has already populated the negative x and y face halos.
void Level::build_sparse() {
    rows = Kokkos::View<Row*>("ELL7", grid.nx * grid.ny * grid.nz);
    auto matrix = rows;
    auto x = gx, y = gy, z = gz;
    int ny = grid.ny;
    for (auto b : grid.blocks)
        Kokkos::parallel_for(
            "assemble ELL7", b.columns(), KOKKOS_LAMBDA(int c) {
                int dx = b.stride(), dy = b.nz + 2;
                for (int k = 0; k < b.nz; ++k) {
                    int p = int(b.base(c)) + k;
                    double xm = x(p - dx), xp = x(p), ym = y(p - dy), yp = y(p), zm = z(p - 1),
                           zp = z(p);
                    matrix((b.x(c) * ny + b.y(c)) * b.nz + k) =
                        Row{{p, p - dx, p + dx, p - dy, p + dy, p - 1, p + 1},
                            {xm + xp + ym + yp + zm + zp, -xm, -xp, -ym, -yp, -zm, -zp}};
                }
            });
}

void Level::apply(V a, V out, bool residual) const {
    grid.halo->update(a);
    // Only PCG products vary. The V-cycle always uses the same stencil.
    if (!residual && rows.extent(0)) {
        auto matrix = rows;
        int ny = grid.ny;
        for (auto block : grid.blocks)
            Kokkos::parallel_for(
                "ELL7 SpMV", block.columns(), KOKKOS_LAMBDA(int c) {
                    int start = (block.x(c) * ny + block.y(c)) * block.nz;
                    for (int k = 0; k < block.nz; ++k) {
                        const auto& row = matrix(start + k);
                        double sum = 0;
                        for (int i = 0; i < 7; ++i)
                            sum += row.value[i] * a(row.column[i]);
                        out(block.base(c) + k) = sum;
                    }
                });
        return;
    }
    if (!residual && flux.ids.extent(0)) {
        auto f = flux;
        for (auto block : grid.blocks)
            Kokkos::parallel_for(
                "on-demand flux", block.columns(), KOKKOS_LAMBDA(int c) {
                    int i = block.x(c), j = block.y(c), sx = block.stride(), sy = block.nz + 2;
                    double dx = f.width(0, i), dy = f.width(1, j);
                    for (int k = 0; k < block.nz; ++k) {
                        auto p = block.base(c) + k;
                        double t = a(p), dz = f.width(2, k);
                        out(p) = f.g(0, i, p, sx, dy * dz, false) * (t - a(p - sx)) +
                                 f.g(0, i, p, sx, dy * dz, true) * (t - a(p + sx)) +
                                 f.g(1, j, p, sy, dx * dz, false) * (t - a(p - sy)) +
                                 f.g(1, j, p, sy, dx * dz, true) * (t - a(p + sy)) +
                                 f.g(2, k, p, 1, dx * dy, false) * (t - a(p - 1)) +
                                 f.g(2, k, p, 1, dx * dy, true) * (t - a(p + 1));
                    }
                });
        return;
    }
    auto x = gx, y = gy, z = gz, rhs = b;
    for (auto block : grid.blocks)
        Kokkos::parallel_for(
            "TPFA", block.columns(), KOKKOS_LAMBDA(int c) {
                const int sx = block.stride(), sy = block.nz + 2;
                auto q = block.base(c);
                for (int k = 0; k < block.nz; ++k) {
                    auto p = q + k;
                    double t = a(p);
                    double v = x(p - sx) * (t - a(p - sx)) + x(p) * (t - a(p + sx)) +
                               y(p - sy) * (t - a(p - sy)) + y(p) * (t - a(p + sy)) +
                               z(p - 1) * (t - a(p - 1)) + z(p) * (t - a(p + 1));
                    out(p) = residual ? rhs(p) - v : v;
                }
            });
}

void Level::sweep(int color, bool from_zero) const {
    if (!from_zero)
        grid.halo->update(u);
    auto x = gx, y = gy, z = gz, pivot = inv, rhs = b, t = u;
    for (auto block : grid.blocks) {
        // In each row take every other column, using global parity even
        // for odd block origins. Only odd widths can have a short row.
        const int pairs = (block.y1 - block.y0 + 1) / 2;
        Kokkos::parallel_for(
            "red black z lines", (block.x1 - block.x0) * pairs, KOKKOS_LAMBDA(int c) {
                const int i = block.x0 + c / pairs;
                const int j = block.y0 + 2 * (c % pairs) + ((i + block.y0 + color) & 1);
                if (j >= block.y1)
                    return;
                const int sx = block.stride(), sy = block.nz + 2;
                auto q = block.base(i, j);
                double previous = 0;
                for (int k = 0; k < block.nz; ++k) {
                    auto p = q + k;
                    double r = rhs(p);
                    if (!from_zero)
                        r = r + x(p - sx) * t(p - sx) + x(p) * t(p + sx) + y(p - sy) * t(p - sy) +
                            y(p) * t(p + sy);
                    previous = t(p) = (r + z(p - 1) * previous) * pivot(p);
                }
                for (int k = block.nz - 2; k >= 0; --k) {
                    auto p = q + k;
                    previous = t(p) += pivot(p) * z(p) * previous;
                }
            });
    }
}

namespace {
// From aggregate centre to aggregate centre: one crossing plus half
// each adjacent internal resistance. Singleton end cells have no internal leg.
// This coarse rule (and the parallel sum of boundary conductances below) only shapes
// the preconditioner; accuracy is set by the fine operator and the true-residual gate.
// Covered with graded axes and non-uniform boundary data by tests/review_0d112d81.cpp.
KOKKOS_INLINE_FUNCTION double series(V g, std::size_t p, int i, int n, int step, int scale) {
    if (i + 1 == n)
        return g(p);
    if (scale == 1)
        return g(p);
    if (i % 2 == 0)
        return 0;
    double r = 1 / g(p) + .5 / g(p - step);
    if (i + 2 < n)
        r += .5 / g(p + step);
    return 1 / r;
}

void aggregate(Level& f, Level& a, int sx, int sy) {
    Timer phase(detailed(a.grid.timing), "series", a.grid.level);
    const int nx = f.grid.nx, ny = f.grid.ny;
    auto gx = f.gx, gy = f.gy, gz = f.gz, x = a.gx, y = a.gy, z = a.gz;
    auto rx = f.u, ry = f.b;
    // Form each series path on the block that owns the crossing.
    for (auto b : f.grid.blocks)
        Kokkos::parallel_for(
            "series", b.columns(), KOKKOS_LAMBDA(int col) {
                auto q = b.base(col);
                for (int k = 0; k < b.nz; ++k) {
                    rx(q + k) = series(gx, q + k, b.x(col), nx, b.stride(), sx);
                    ry(q + k) = series(gy, q + k, b.y(col), ny, b.nz + 2, sy);
                }
            });
    phase.next("series_halo");
    f.grid.halo->update(rx);
    f.grid.halo->update(ry);
    f.grid.halo->update(gz);
    phase.next("parallel_paths");
    for (std::size_t l = 0; l < a.grid.blocks.size(); ++l) {
        auto b = f.grid.blocks[l], c = a.grid.blocks[l];
        Kokkos::parallel_for(
            "parallel paths", c.columns(), KOKKOS_LAMBDA(int col) {
                int i = sx * c.x(col), j = sy * c.y(col);
                auto q = c.base(col);
                for (int di = 0; di < sx && i + di < nx; ++di)
                    for (int dj = 0; dj < sy && j + dj < ny; ++dj) {
                        auto t = b.base(i + di, j + dj);
                        z(q - 1) += gz(t - 1);
                        for (int k = 0; k < b.nz; ++k) {
                            if (i + di == 0)
                                x(q + k - c.stride()) += gx(t + k - b.stride());
                            if (j + dj == 0)
                                y(q + k - c.nz - 2) += gy(t + k - b.nz - 2);
                            x(q + k) += rx(t + k);
                            y(q + k) += ry(t + k);
                            z(q + k) += gz(t + k);
                        }
                    }
            });
    }
    phase.stop();
    Timer factor(a.grid.timing, "factor", a.grid.level);
    a.factor();
}

// Bilinear P = F J. J replicates a parent, F exchanges 1/4 across
// each pair straddling an aggregate boundary (reflection at outer walls).
// F is symmetric. Splitting P^T = J^T F into two gathers needs only
// one halo per stage, even if a block boundary splits a pair.
void filter(const Grid& grid, int sx, int sy, V in, V out, bool add) {
    grid.halo->update(in);
    const int nx = grid.nx, ny = grid.ny;
    for (auto b : grid.blocks)
        Kokkos::parallel_for(
            "bilinear weights", b.columns(), KOKKOS_LAMBDA(int col) {
                int i = b.x(col), j = b.y(col);
                int di = (i % 2 ? 1 : -1), dj = (j % 2 ? 1 : -1);
                int dx = sx == 2 && i + di >= 0 && i + di < nx ? di * b.stride() : 0;
                int dy = sy == 2 && j + dj >= 0 && j + dj < ny ? dj * (b.nz + 2) : 0;
                auto q = b.base(col);
                for (int k = 0; k < b.nz; ++k) {
                    auto p = q + k;
                    double v = (9 * in(p) + 3 * in(p + dy) + 3 * in(p + dx) + in(p + dx + dy)) / 16;
                    out(p) = add ? out(p) + v : v;
                }
            });
}

struct Step {
    int sx, sy;
    Level coarse;
    static Level allocate(Grid grid) {
        Timer views(grid.timing, "views", grid.level);
        return Level(std::move(grid));
    }
    Step(Level& f, int x, int y, HaloExchange& comm)
        : sx(x), sy(y), coarse(allocate(Grid(f.grid, x, y, comm))) {
        aggregate(f, coarse, x, y);
    }
};

void cycle(Level& a, std::span<Step> steps, V scratch) {
    auto* fine = detailed(a.grid.timing);
    Timer own(fine, "cycle_self", a.grid.level);
    Timer stage(fine, "clear", a.grid.level);
    // The first red solve starts from zero and overwrites every red line.
    // Black only reads those new lines. Physical ghosts stay zero for the
    // lifetime of u, and the black sweep refreshes all inter-block ghosts.
    if (steps.empty()) {
        stage.next("coarse_solve");
        // Only one column remains: the z solve is exact.
        a.sweep(0, true);
        return;
    }
    stage.next("pre_red");
    a.sweep(0, true);
    stage.next("pre_black");
    a.sweep(1);
    stage.next("residual");
    auto& h = steps.front();
    auto& coarse = h.coarse;
    int sx = h.sx, sy = h.sy;
    auto r = coarse.b, v = coarse.u, w = a.tmp;
    int nx = a.grid.nx, ny = a.grid.ny;
    a.apply(a.u, w, true);
    stage.next("filter_down");
    filter(a.grid, sx, sy, w, scratch, false);
    stage.next("restrict");
    a.grid.halo->update(scratch);
    for (std::size_t l = 0; l < a.grid.blocks.size(); ++l) {
        auto b = a.grid.blocks[l], c = coarse.grid.blocks[l];
        Kokkos::parallel_for(
            "restrict power", c.columns(), KOKKOS_LAMBDA(int col) {
                int i = sx * c.x(col), j = sy * c.y(col);
                auto q = c.base(col);
                for (int k = 0; k < c.nz; ++k) {
                    double sum = 0;
                    for (int di = 0; di < sx && i + di < nx; ++di)
                        for (int dj = 0; dj < sy && j + dj < ny; ++dj)
                            sum += scratch(b.base(i + di, j + dj) + k);
                    r(q + k) = sum;
                }
            });
    }
    stage.stop();
    own.pause();
    cycle(coarse, steps.subspan(1), scratch);
    own.resume();
    Timer up(fine, "prolong", a.grid.level);
    coarse.grid.halo->update(v);
    for (std::size_t l = 0; l < a.grid.blocks.size(); ++l) {
        auto b = a.grid.blocks[l], c = coarse.grid.blocks[l];
        Kokkos::parallel_for(
            "prolong temperature", b.columns(), KOKKOS_LAMBDA(int col) {
                auto q = b.base(col), p = c.base(b.x(col) / sx, b.y(col) / sy);
                for (int k = 0; k < b.nz; ++k)
                    w(q + k) = v(p + k);
            });
    }
    up.next("filter_up");
    filter(a.grid, sx, sy, w, a.u, true);
    up.next("post_black");
    a.sweep(1);
    up.next("post_red");
    a.sweep(0);
}

double dot(const Grid& grid, V x, V y, V columns, GlobalReduction& comm) {
    Timer partial(detailed(grid.timing), "dot_columns");
    int ny = grid.ny;
    for (auto b : grid.blocks)
        Kokkos::parallel_for(
            "dot by column", b.columns(), KOKKOS_LAMBDA(int col) {
                auto q = b.base(col);
                double s = 0;
                for (int k = 0; k < b.nz; ++k)
                    s += x(q + k) * y(q + k);
                columns(b.x(col) * ny + b.y(col)) = s;
            });
    partial.stop();
    return comm.sum(columns);
}

// Preserve weak-direction resolution when kx/dx^2 and ky/dy^2 differ.
std::vector<Step> hierarchy(const Problem& p, Level& a, HaloExchange& comm) {
    Coarsening plan(p);
    std::vector<Step> steps;
    // Each step halves at least one dimension, bounded by the index bits.
    steps.reserve(2 * std::numeric_limits<int>::digits);
    {
        Timer build(a.grid.timing, "build", 0);
        Timer factor(a.grid.timing, "factor", 0);
        a.factor();
    }
    for (;;) {
        auto& f = steps.empty() ? a : steps.back().coarse;
        int nx = f.grid.nx, ny = f.grid.ny;
        if (nx == 1 && ny == 1)
            break;
        auto [sx, sy] = plan.next(nx, ny);
        Timer build(a.grid.timing, "build", f.grid.level + 1);
        steps.emplace_back(f, sx, sy, comm);
    }
    return steps;
}
} // namespace

bool pcg(const Problem& p,
         const Options& o,
         Level& a,
         V rhs,
         V x,
         Result& result,
         HaloExchange& comm,
         GlobalReduction& red) {
    auto* timing = a.grid.timing;
    Timer setup(timing, "hierarchy");
    auto steps = hierarchy(p, a, comm);
    setup.stop();
    if (o.op == Operator::sparse) {
        Timer sparse(timing, "build_sparse");
        a.build_sparse();
    }
    if (o.op == Operator::sparse)
        result.operator_bytes = a.rows.span() * sizeof(Row);
    else if (o.op == Operator::matrix_free) {
        const auto& f = a.flux;
        result.operator_bytes =
            f.ids.span() * sizeof(double) + sizeof(f.h) + f.materials.span() * sizeof(Conductivity);
        for (const auto& axis : f.axis)
            result.operator_bytes += axis.span() * sizeof(double);
    } else
        result.operator_bytes = (a.gx.span() + a.gy.span() + a.gz.span()) * sizeof(double);
    std::vector<double> timings;
    result.levels = steps.size() + 1;
    auto& grid = a.grid;
    Timer init(timing, "pcg_allocate");
    V columns("column sums", grid.nx * grid.ny);
    V direction = zero_field("direction", grid.size), scratch = zero_field("Ap", grid.size);
    auto r = a.b, u = a.u;
    init.next("initial_copy");
    Kokkos::deep_copy(r, rhs);
    init.next("bb");
    double bb = dot(grid, rhs, rhs, columns, red);
    init.stop();
    if (!std::isfinite(bb))
        return false;
    if (!(bb > 0)) {
        Timer null_load(timing, "null_load");
        // A vanishing squared norm alone does not imply a zero RHS.
        int ny = grid.ny;
        for (auto b : grid.blocks)
            Kokkos::parallel_for(
                "check null load", b.columns(), KOKKOS_LAMBDA(int c) {
                    auto q = b.base(c);
                    double sum = 0;
                    for (int k = 0; k < b.nz; ++k)
                        sum += Kokkos::abs(rhs(q + k));
                    columns(b.x(c) * ny + b.y(c)) = sum;
                });
        if (red.sum(columns) > 0)
            return false;
    }
    double last = 0;
    for (;;) {
        if (timing)
            timing->step = result.iterations + 1;
        Timer iteration(timing, "step");
        Timer part(timing, "rr");
        double rr = dot(grid, r, r, columns, red);
        part.next("host");
        if (rr <= 1e-24 * bb || result.iterations == o.max_iterations) {
            if (timing)
                ++timing->checks;
            part.next("true_Ax");
            // Only a fresh application of the finest unscaled equation may accept.
            a.apply(x, scratch);
            part.next("true_subtract");
            for (auto b : grid.blocks)
                Kokkos::parallel_for(
                    "true residual", b.columns(), KOKKOS_LAMBDA(int c) {
                        auto q = b.base(c);
                        for (int k = 0; k < b.nz; ++k)
                            r(q + k) = rhs(q + k) - scratch(q + k);
                    });
            part.next("actual");
            double actual = dot(grid, r, r, columns, red);
            part.next("host");
            if (!std::isfinite(actual))
                return false;
            // Squaring a nonzero residual can underflow even with a positive bb.
            if (!(actual > 0)) {
                int ny = grid.ny;
                for (auto b : grid.blocks)
                    Kokkos::parallel_for(
                        "check true residual", b.columns(), KOKKOS_LAMBDA(int c) {
                            auto q = b.base(c);
                            double sum = 0;
                            for (int k = 0; k < b.nz; ++k)
                                sum += Kokkos::abs(r(q + k));
                            columns(b.x(c) * ny + b.y(c)) = sum;
                        });
                if (red.sum(columns) > 0)
                    return false;
            }
            result.true_relative_residual =
                bb > 0 ? std::sqrt(actual / bb)
                       : (actual > 0 ? std::numeric_limits<double>::infinity() : 0);
            if (result.true_relative_residual <= 3e-10) {
                if (!timings.empty()) {
                    std::sort(timings.begin(), timings.end());
                    result.median_apply_s =
                        .5 * (timings[(timings.size() - 1) / 2] + timings[timings.size() / 2]);
                }
                part.stop();
                iteration.finish_as("accept");
                if (timing)
                    timing->step = 0;
                return true;
            }
            if (result.iterations == o.max_iterations)
                return false;
            part.next("restart");
            last = 0;
            if (timing)
                ++timing->restarts;
        }
        part.next("v_cycle");
        cycle(a, steps, scratch);
        part.next("rho");
        double rho = dot(grid, r, u, columns, red);
        part.next("host");
        if (!(rho > 0 && std::isfinite(rho)))
            return false;
        double beta = last > 0 ? rho / last : 0;
        part.next("direction");
        for (auto b : grid.blocks)
            Kokkos::parallel_for(
                "CG direction", b.columns(), KOKKOS_LAMBDA(int c) {
                    auto q = b.base(c);
                    for (int k = 0; k < b.nz; ++k)
                        direction(q + k) = u(q + k) + beta * direction(q + k);
                });
        part.stop();
        if (o.measure_products) {
            using Clock = std::chrono::steady_clock;
            Kokkos::fence();
            auto start = Clock::now();
            a.apply(direction, scratch);
            Kokkos::fence();
            timings.push_back(std::chrono::duration<double>(Clock::now() - start).count());
            if (timing)
                timing->samples.push_back({"Ap", -1, timing->step, -1, timings.back()});
        } else
            a.apply(direction, scratch);
        Timer tail(timing, "denom");
        double denom = dot(grid, direction, scratch, columns, red);
        tail.next("host");
        if (!(denom > 0 && std::isfinite(denom)))
            return false;
        double alpha = rho / denom;
        tail.next("update");
        for (auto b : grid.blocks)
            Kokkos::parallel_for(
                "CG step", b.columns(), KOKKOS_LAMBDA(int c) {
                    auto q = b.base(c);
                    for (int k = 0; k < b.nz; ++k) {
                        x(q + k) += alpha * direction(q + k);
                        r(q + k) -= alpha * scratch(q + k);
                    }
                });
        tail.next("host");
        last = rho;
        ++result.iterations;
    }
}
} // namespace chipcae::solvers::struct_thermal::detail
