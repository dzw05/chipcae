#include "source.hpp"

#include <cmath>
#include <limits>
#include <optional>
#include <sstream>

namespace chipcae::solvers::struct_thermal {
namespace detail {
namespace {
bool positive(double x) {
    return x > 0 && std::isfinite(x);
}

std::optional<mesh::Error> validate(const Problem& p, const Options& o) {
    if (!Kokkos::is_initialized() || Kokkos::is_finalized())
        return mesh::Error{"runtime", "Kokkos must be active"};
    const Field* axes[] = {&p.x, &p.y, &p.z};
    std::size_t storage = 1;
    for (int d = 0; d < 3; ++d) {
        const auto& axis = *axes[d];
        if (axis.size() < 2 || !positive(axis.back() - axis.front()))
            return mesh::Error{"grid", "invalid axis extent"};
        for (std::size_t i = 1; i < axis.size(); ++i)
            if (!positive(axis[i] - axis[i - 1]))
                return mesh::Error{"grid", "non-increasing axis"};
        if (o.blocks[d] <= 0 || std::size_t(o.blocks[d]) >= axis.size() ||
            (d == 2 && o.blocks[d] != 1))
            return mesh::Error{"blocks", "UNSUPPORTED block layout: preserve whole z lines"};
        std::size_t padded = axis.size() - 1 + 2 * std::size_t(o.blocks[d]);
        if (padded > std::numeric_limits<int>::max() / storage)
            return mesh::Error{"grid", "padded index range exceeded"};
        storage *= padded;
    }
    if (!positive(p.bottom_K) || !positive(p.ambient_K) || !positive(p.h) || o.max_iterations <= 0)
        return mesh::Error{"solve", "expected positive Kelvin, Robin h and iteration budget"};
    if (p.material.size() != (p.x.size() - 1) * (p.y.size() - 1) * (p.z.size() - 1))
        return mesh::Error{"material", "one material index per cell required"};
    for (const auto& m : p.materials) {
        if (m.tensor != Tensor::scalar && m.tensor != Tensor::diag3)
            return mesh::Error{"materials", "UNSUPPORTED tensor for cc_struct_tpfa/1"};
        if (!positive(m.k[0]) ||
            (m.tensor == Tensor::diag3 && (!positive(m.k[1]) || !positive(m.k[2]))))
            return mesh::Error{"materials", "invalid conductivity"};
    }
    for (auto id : p.material)
        if (id >= p.materials.size())
            return mesh::Error{"material", "unknown index"};
    for (const auto& s : p.sources) {
        for (int d = 0; d < 3; ++d)
            if (!(s.lo[d] >= axes[d]->front() && s.hi[d] <= axes[d]->back() && s.lo[d] < s.hi[d]))
                return mesh::Error{"sources", "source must have positive volume inside the domain"};
        const auto density = Patch(p, s).density;
        if (!(s.watts >= 0 && std::isfinite(s.watts) && std::isfinite(density)) ||
            (s.watts > 0 && !(density > 0)))
            return mesh::Error{"sources", "invalid power or volume"};
    }
    return {};
}
struct Conductivity {
    double x, y, z;
};

// Axis-aligned specialization of the prototype half-cell resistance.
KOKKOS_INLINE_FUNCTION double face(double area, double w1, double k1, double w2, double k2) {
    return area / (.5 * w1 / k1 + .5 * w2 / k2);
}
} // namespace

void assemble(const Problem& p, Level& a, V source, V rhs) {
    const auto& g = a.grid;
    auto x = upload(p.x), y = upload(p.y), z = upload(p.z);
    // Transport integer ids exactly in a reusable scalar halo buffer.
    auto ids = a.tmp;
    auto host = Kokkos::create_mirror_view(ids);
    for (auto b : g.blocks)
        for (int c = 0; c < b.columns(); ++c) {
            int col = b.x(c) * g.ny + b.y(c);
            std::copy_n(p.material.data() + col * g.nz, g.nz, host.data() + b.base(c));
        }
    Kokkos::deep_copy(ids, host);
    g.halo->update(ids);
    std::vector<Conductivity> table;
    for (auto m : p.materials) {
        if (m.tensor == Tensor::scalar)
            m.k.fill(m.k[0]);
        table.push_back({m.k[0], m.k[1], m.k[2]});
    }
    auto materials = upload(table);
    // Launch over clipped ranges in input order. Overlapping sources add
    // deterministically, with no per-cell search or atomic scatter.
    for (const auto& s : p.sources) {
        Patch patch(p, s);
        for (auto b : g.blocks) {
            int i0 = std::max(b.x0, patch.x.begin), j0 = std::max(b.y0, patch.y.begin);
            int ni = std::min(b.x1, patch.x.end) - i0, nj = std::min(b.y1, patch.y.end) - j0;
            if (ni <= 0 || nj <= 0)
                continue;
            Kokkos::parallel_for(
                "inject volume", ni * nj, KOKKOS_LAMBDA(int c) {
                    int i = i0 + c / nj, j = j0 + c % nj;
                    double area = patch.x.length(x(i), x(i + 1)) * patch.y.length(y(j), y(j + 1));
                    for (int k = patch.z.begin; k < patch.z.end; ++k) {
                        double volume = area * patch.z.length(z(k), z(k + 1));
                        source(b.base(i, j) + k) += volume * patch.density;
                    }
                });
        }
    }
    auto gx = a.gx, gy = a.gy, gz = a.gz;
    int nx = g.nx, ny = g.ny;
    double h = p.h, ambient = p.ambient_K - p.bottom_K;
    for (auto b : g.blocks)
        Kokkos::parallel_for(
            "assemble TPFA", b.columns(), KOKKOS_LAMBDA(int c) {
                int i = b.x(c), j = b.y(c);
                double dx = x(i + 1) - x(i), dy = y(j + 1) - y(j);
                auto q = b.base(c);
                for (int k = 0; k < b.nz; ++k) {
                    auto t = q + k;
                    auto m = materials(std::uint32_t(ids(t)));
                    double dz = z(k + 1) - z(k);
                    if (i + 1 < nx)
                        gx(t) = face(dy * dz,
                                     dx,
                                     m.x,
                                     x(i + 2) - x(i + 1),
                                     materials(std::uint32_t(ids(t + b.stride()))).x);
                    if (j + 1 < ny)
                        gy(t) = face(dx * dz,
                                     dy,
                                     m.y,
                                     y(j + 2) - y(j + 1),
                                     materials(std::uint32_t(ids(t + b.nz + 2))).y);
                    if (k == 0)
                        gz(t - 1) = dx * dy / (.5 * dz / m.z);
                    rhs(t) = source(t);
                    if (k + 1 < b.nz)
                        gz(t) = face(dx * dy,
                                     dz,
                                     m.z,
                                     z(k + 2) - z(k + 1),
                                     materials(std::uint32_t(ids(t + 1))).z);
                    else {
                        gz(t) = dx * dy / (.5 * dz / m.z + 1 / h);
                        rhs(t) += ambient * gz(t);
                    }
                }
            });
}

// Finite user inputs can still produce unrepresentable areas or powers.
// Check before forming the hierarchy, including on the zero-RHS path.
bool representable(const Level& a, V rhs, GlobalReduction& red) {
    auto x = a.gx, y = a.gy, z = a.gz;
    int nx = a.grid.nx, ny = a.grid.ny;
    int invalid = 0;
    for (auto b : a.grid.blocks) {
        int count = 0;
        Kokkos::parallel_reduce(
            "check coefficients",
            b.columns(),
            KOKKOS_LAMBDA(int c, int& bad) {
                auto q = b.base(c);
                bool ok = z(q - 1) > 0 && Kokkos::isfinite(z(q - 1));
                for (int k = 0; k < b.nz; ++k) {
                    auto t = q + k;
                    ok = ok && (b.x(c) + 1 == nx || x(t) > 0) && (b.y(c) + 1 == ny || y(t) > 0) &&
                         z(t) > 0 && Kokkos::isfinite(x(t) + y(t) + z(t)) &&
                         Kokkos::isfinite(rhs(t));
                }
                if (!ok)
                    ++bad;
            },
            count);
        invalid += count;
    }
    V flag("invalid column count", 1);
    Kokkos::deep_copy(flag, double(invalid));
    return red.sum(flag) < .5;
}
} // namespace detail

mesh::Expected<Result> solve(const Problem& p, const Options& o) {
    using namespace detail;
    if (auto e = validate(p, o))
        return *e;
    LocalHalo local;
    OrderedSum ordered;
    HaloExchange& halo = o.halo ? *o.halo : local;
    GlobalReduction& red = o.reduction ? *o.reduction : ordered;
    Result r;
    r.reference_K = p.bottom_K;
    {
        Level a(Grid(int(p.x.size() - 1),
                     int(p.y.size() - 1),
                     int(p.z.size() - 1),
                     o.blocks[0],
                     o.blocks[1],
                     halo));
        auto& grid = a.grid;
        V source("source", grid.size), rhs("rhs", grid.size), x("temperature rise", grid.size);
        assemble(p, a, source, rhs);
        if (!representable(a, rhs, red))
            return mesh::Error{"assembly", "unrepresentable conductance or load"};
        if (!pcg(p, o, a, rhs, x, r, halo, red)) {
            std::ostringstream message;
            message << "breakdown or true residual gate failed after " << r.iterations
                    << " iterations";
            if (r.true_relative_residual > 0)
                message << ", rel=" << r.true_relative_residual;
            return mesh::Error{"pcg", message.str()};
        }
        r.op = {grid.collect(a.gx, red),
                grid.collect(a.gy, red),
                grid.collect(a.gz, red),
                grid.collect(a.gz, red, true)};
        r.source_W = grid.collect(source, red);
        r.rhs = grid.collect(rhs, red);
        r.rise = grid.collect(x, red);
    }
    return audit(p, o, std::move(r));
}
} // namespace chipcae::solvers::struct_thermal
