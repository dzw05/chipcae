#include "chipcae/struct_thermal/screen_residual/v1.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
namespace chipcae::struct_thermal::screen_residual {
namespace {
// A nonoverlapping expansion retains every addition and FMA product remainder.
struct Sum {
    std::vector<double> parts;
    void scalar(double q) {
        if (!std::isfinite(q))
            throw std::overflow_error("nonfinite arithmetic");
        std::size_t kept = 0;
        for (double x : parts) {
            const double s = q + x;
            const double part = s - q;
            const double error = (q - (s - part)) + (x - part);
            if (!std::isfinite(s))
                throw std::overflow_error("nonfinite arithmetic");
            if (error != 0)
                parts[kept++] = error;
            q = s;
        }
        parts.resize(kept);
        if (q != 0)
            parts.push_back(q);
    }
    void add(double a, double b = 1) {
        const double p = a * b;
        const double e = std::fma(a, b, -p);
        // A product can lose up to 106 significand bits in its FMA remainder.
        // Require that even its lowest possible bit remains representable.
        // Identity products are exact; otherwise refuse uncertifiable underflow.
        if (a != 0 && b != 0 && std::ilogb(std::abs(a)) + std::ilogb(std::abs(b)) < -970 &&
            std::abs(a) != 1 && std::abs(b) != 1)
            throw std::underflow_error("product underflow prevents reliable certification");
        scalar(e);
        scalar(p);
    }
    void merge(const Sum& other) {
        for (double x : other.parts)
            scalar(x);
    }
    double value() const {
        double v = 0;
        for (double x : parts)
            v += x;
        if (!std::isfinite(v))
            throw std::overflow_error("nonfinite sum");
        return v;
    }
};
void require(bool b) {
    if (!b)
        throw std::invalid_argument("invalid input shape, value or ordering");
}
struct Grid {
    std::array<std::size_t, 3> n;
    std::size_t size = 1;
    explicit Grid(const InputV1& in) {
        for (unsigned a = 0; a < 3; ++a) {
            require(in.axes[a].size() >= 2);
            n[a] = in.axes[a].size() - 1;
            require(size <= std::numeric_limits<std::size_t>::max() / n[a]);
            size *= n[a];
            for (std::size_t p = 0; p <= n[a]; ++p) {
                require(std::isfinite(in.axes[a][p]));
                if (p)
                    require(in.axes[a][p] > in.axes[a][p - 1] &&
                            std::isfinite(in.axes[a][p] - in.axes[a][p - 1]));
            }
        }
        require(size <= std::vector<double>().max_size() / 6);
        for (const auto* v : {&in.rhs, &in.source, &in.x}) {
            require(v->size() == size);
            for (double x : *v)
                require(std::isfinite(x));
        }
        for (unsigned a = 0; a < 3; ++a) {
            require(in.g[a].size() == size && in.conductivity[a].size() == size);
            for (std::size_t c = 0; c < size; ++c) {
                require(std::isfinite(in.g[a][c]) && std::isfinite(in.conductivity[a][c]) &&
                        in.conductivity[a][c] > 0);
                auto pos = coord(c);
                require(pos[a] + 1 < n[a] ? in.g[a][c] > 0 : in.g[a][c] == 0);
            }
        }
        std::size_t previous = 0;
        bool first = true;
        for (auto b : in.boundaries) {
            require(b.cell < size && b.side >= 4 && b.side < 6 && std::isfinite(b.conductance) &&
                    b.conductance > 0 && std::isfinite(b.temperature));
            auto pos = coord(b.cell);
            unsigned a = b.side / 2;
            require(b.side % 2 ? pos[a] + 1 == n[a] : pos[a] == 0);
            std::size_t key = b.cell * 6 + b.side;
            require(first || key > previous);
            previous = key;
            first = false;
        }
        require(std::isfinite(in.rtol) && in.rtol > 0 && std::isfinite(in.pc_residual));
        for (std::size_t c = 0; c < size; ++c) {
            auto p = coord(c);
            double v = 1;
            for (unsigned a = 0; a < 3; ++a)
                v *= width(in, a, p[a]);
            require(std::isfinite(v) && v > 0);
        }
    }
    std::array<std::size_t, 3> coord(std::size_t c) const {
        return {(c / n[2]) % n[0], c / (n[2] * n[0]), c % n[2]};
    }
    std::size_t stride(unsigned a) const { return a == 0 ? n[2] : a == 1 ? n[0] * n[2] : 1; }
    static double width(const InputV1& in, unsigned a, std::size_t p) {
        return in.axes[a][p + 1] - in.axes[a][p];
    }
};
ResultV1 rejected(const std::exception& e) {
    ResultV1 r;
    r.status = Status::rejected;
    r.reason = e.what();
    return r;
}
long double norm(const std::vector<double>& v) {
    long double scale = 0;
    for (double x : v)
        scale = std::max(scale, std::abs(static_cast<long double>(x)));
    if (scale == 0)
        return 0;
    long double squares = 0;
    for (double x : v) {
        const long double scaled = static_cast<long double>(x) / scale;
        squares += scaled * scaled;
    }
    return scale * std::sqrt(squares);
}
} // namespace
Status compare(Gate g, double v) {
    if (!std::isfinite(v))
        return Status::rejected;
    if (g == Gate::relative)
        return v >= 0 && v <= 3e-10 ? Status::pass : Status::fail;
    return std::abs(v) < (g == Gate::cell ? 1e-8 : 1e-9) ? Status::pass : Status::fail;
}
std::size_t cell_id(std::size_t i, std::size_t j, std::size_t k, std::size_t nx, std::size_t nz) {
    if (!nx || !nz || i >= nx || k >= nz || j > (std::numeric_limits<std::size_t>::max() - i) / nx)
        return std::numeric_limits<std::size_t>::max();
    auto row = j * nx + i;
    if (row > (std::numeric_limits<std::size_t>::max() - k) / nz)
        return std::numeric_limits<std::size_t>::max();
    return row * nz + k;
}
ResultV1 evaluate_residual(const InputV1& in) {
    try {
        Grid grid(in);
        ResultV1 r;
        r.residual.resize(grid.size);
        for (std::size_t c = 0; c < grid.size; ++c) {
            Sum s;
            s.add(in.rhs[c]);
            auto p = grid.coord(c);
            for (unsigned a = 0; a < 3; ++a) {
                auto step = grid.stride(a);
                if (p[a]) {
                    double g = in.g[a][c - step];
                    s.add(-g, in.x[c]);
                    s.add(g, in.x[c - step]);
                }
                if (p[a] + 1 < grid.n[a]) {
                    double g = in.g[a][c];
                    s.add(-g, in.x[c]);
                    s.add(g, in.x[c + step]);
                }
            }
            for (auto b : in.boundaries)
                if (b.cell == c)
                    s.add(-b.conductance, in.x[c]);
            r.residual[c] = s.value();
        }
        bool ok = in.native_success && in.iterations <= in.limit;
        r.zero_branch = std::all_of(in.rhs.begin(), in.rhs.end(), [](double v) { return v == 0; });
        if (r.zero_branch) {
            ok = ok && in.native_zero;
            for (double x : in.x)
                ok = ok && x == 0;
            for (double x : r.residual)
                ok = ok && x == 0;
        } else {
            r.relative = static_cast<double>(norm(r.residual) / norm(in.rhs));
            require(std::isfinite(*r.relative));
            ok = ok && compare(Gate::relative, *r.relative) == Status::pass &&
                 *r.relative <= in.rtol;
        }
        r.status = ok ? Status::pass : Status::fail;
        r.reason = "synthetic original-row check; engineering lock UNVERIFIED";
        return r;
    } catch (const std::exception& e) {
        return rejected(e);
    }
}
ResultV1 evaluate_balance(const InputV1& in) {
    try {
        Grid grid(in);
        require(std::isfinite(in.bottom_temperature) && std::isfinite(in.ambient_temperature) &&
                std::isfinite(in.top_film_resistance) && in.top_film_resistance >= 0);
        ResultV1 r;
        r.cell_balance.resize(grid.size);
        r.face_outward.resize(grid.size * 6);
        std::array<Sum, 6> sides;
        Sum global;
        for (std::size_t c = 0; c < grid.size; ++c) {
            auto p = grid.coord(c);
            Sum cell;
            for (unsigned side = 0; side < 6; ++side) {
                unsigned a = side / 2;
                bool plus = side % 2;
                Sum flux;
                double area = 1;
                for (unsigned d = 0; d < 3; ++d)
                    if (d != a)
                        area *= Grid::width(in, d, p[d]);
                double half = Grid::width(in, a, p[a]) / 2;
                double own = area * in.conductivity[a][c] / half;
                require(std::isfinite(own) && own > 0);
                if (plus ? p[a] + 1 < grid.n[a] : p[a] > 0) {
                    auto other = plus ? c + grid.stride(a) : c - grid.stride(a);
                    auto np = grid.coord(other);
                    double remote =
                        area * in.conductivity[a][other] / (Grid::width(in, a, np[a]) / 2);
                    require(std::isfinite(remote) && remote > 0);
                    const double small = std::min(own, remote);
                    const double large = std::max(own, remote);
                    const double conductance = small / (1 + small / large);
                    flux.add(conductance, in.x[c]);
                    flux.add(-conductance, in.x[other]);
                } else {
                    if (side == 4) {
                        flux.add(own, in.x[c]);
                        flux.add(-own, in.bottom_temperature);
                    }
                    if (side == 5) {
                        const double film = in.top_film_resistance / area;
                        Sum denominator;
                        denominator.add(film, own);
                        denominator.add(1);
                        const double divisor = denominator.value();
                        Sum remainder;
                        remainder.add(own);
                        // Divide as an expansion so a resistance correction smaller
                        // than one ulp survives subsequent power cancellation.
                        for (unsigned i = 0; i < 4; ++i) {
                            const double q = remainder.value() / divisor;
                            flux.add(q, in.x[c]);
                            flux.add(-q, in.ambient_temperature);
                            for (double d : denominator.parts)
                                remainder.add(-q, d);
                        }
                    }
                    sides[side].merge(flux);
                    global.merge(flux);
                }
                const double q = flux.value();
                r.face_outward[c * 6 + side] = q;
                cell.merge(flux);
            }
            cell.add(-in.source[c]);
            global.add(-in.source[c]);
            r.cell_balance[c] = cell.value();
            if (std::abs(r.cell_balance[c]) > std::abs(r.cell_balance[r.worst_cell]))
                r.worst_cell = c;
        }
        bool ok = true;
        for (double v : r.cell_balance)
            ok = ok && compare(Gate::cell, v) == Status::pass;
        for (unsigned s = 0; s < 6; ++s) {
            r.side_power[s] = sides[s].value();
            if (s < 4)
                ok = ok && compare(Gate::adiabatic, r.side_power[s]) == Status::pass;
        }
        r.global_balance = global.value();
        ok = ok && compare(Gate::global, r.global_balance) == Status::pass;
        r.status = ok ? Status::pass : Status::fail;
        r.reason = "synthetic balance; engineering independent boundary evidence UNVERIFIED";
        return r;
    } catch (const std::exception& e) {
        return rejected(e);
    }
}
ResultV1 validate_binding(const BindingV1& plan, const BindingV1& actual) {
    ResultV1 r;
    r.status = Status::rejected;
    r.reason = "missing lock, evidence or mismatched synthetic binding";
    for (auto b : {&plan, &actual})
        if (!b->lock_present || !b->double_signed || !b->independent || b->duplicate ||
            b->missing || b->conflict || b->method != "cc_struct_tpfa/1" ||
            b->capability != "screen/1")
            return r;
    for (auto f : {&BindingV1::method,
                   &BindingV1::capability,
                   &BindingV1::axes,
                   &BindingV1::pc,
                   &BindingV1::tolerance,
                   &BindingV1::threads,
                   &BindingV1::transfer,
                   &BindingV1::order,
                   &BindingV1::mg,
                   &BindingV1::g,
                   &BindingV1::source,
                   &BindingV1::rhs,
                   &BindingV1::solution})
        if ((plan.*f).empty() || plan.*f != actual.*f)
            return r;
    r.status = Status::pass;
    r.reason = "synthetic labels match; authenticated digest adapter absent; eligible=false";
    return r;
}
} // namespace chipcae::struct_thermal::screen_residual
