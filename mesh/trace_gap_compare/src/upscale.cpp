#include "model.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace gap {
namespace {
// Inputs are the two synthetic families only. For the diagonal, integrate the
// clipped ramp (3x/7 - shift - y)+ using its squared positive-part primitive.
struct Mask {
    double area;
    bool centre;
};
Mask mask(const Fixture& c, int x0, int x1, int y0, int y1, int z0) {
    if (c.normal == 2) {
        const bool lower = z0 < c.layers.front().thickness;
        const int shift = lower ? 0 : c.shift;
        auto primitive = [&](int x, int y) {
            const int v = std::max(0, 3 * x - 7 * (y + shift));
            return v * v;
        };
        const double below =
            (primitive(x1, y0) - primitive(x0, y0) - primitive(x1, y1) + primitive(x0, y1)) / 42.;
        // Assign points exactly on the common edge to the lower layer only.
        const bool inside = 7 * (y0 + y1 + 2 * shift) <= 3 * (x0 + x1);
        return lower ? Mask{below, inside} : Mask{(x1 - x0) * (y1 - y0) - below, !inside};
    }
    Mask result{};
    for (const auto& rect : c.layers.front().polygons) {
        const auto [a, b] = rect[0];
        const auto [u, v] = rect[2];
        const int dx = std::max(0, std::min(x1, u) - std::max(x0, a));
        const int dy = std::max(0, std::min(y1, v) - std::max(y0, b));
        result.area += dx * dy;
        result.centre |= 2 * a <= x0 + x1 && x0 + x1 < 2 * u && 2 * b <= y0 + y1 && y0 + y1 < 2 * v;
    }
    return result;
}

template <class Fn>
void visit(Index n, Fn fn) {
    for (int i = 0; i < n[0]; ++i)
        for (int j = 0; j < n[1]; ++j)
            for (int k = 0; k < n[2]; ++k)
                fn(Index{i, j, k});
}

// A straight path in the actual representation. Partial cells have positive Cu
// weight in arithmetic mixtures. This is a topology diagnostic, never a heat threshold.
bool channel(const Grid& grid, const std::vector<double>& fraction, int axis) {
    auto n = grid.shape();
    int a = (axis + 1) % 3, b = (axis + 2) % 3;
    Index p{};
    for (p[a] = 0; p[a] < n[a]; ++p[a])
        for (p[b] = 0; p[b] < n[b]; ++p[b]) {
            bool present = true;
            for (p[axis] = 0; p[axis] < n[axis]; ++p[axis])
                present &= fraction[grid.id(p)] > 0;
            if (present)
                return true;
        }
    return false;
}

double mixture(const Fixture& c, double f) {
    return f * c.cu + (1 - f) * c.base;
}
double volume(Index h) {
    return double(h[0]) * h[1] * h[2];
}

struct Window {
    Index origin, count;
    Index global(Index p) const {
        for (int d = 0; d < 3; ++d)
            p[d] += origin[d];
        return p;
    }
};

double network(const Fixture& c,
               const Grid& grid,
               const std::vector<double>& fractions,
               const Window& w,
               int axis) {
    auto transverse = w.count;
    transverse[axis] = 1;
    const double area = volume(c.extraction) / c.extraction[axis];
    double conductance = 0;
    visit(transverse, [&](Index p) {
        double resistance = 0;
        for (p[axis] = 0; p[axis] < w.count[axis]; ++p[axis]) {
            const double k = mixture(c, fractions[grid.id(w.global(p))]);
            resistance += c.extraction[axis] / (area * k);
        }
        conductance += 1 / resistance;
    });
    return conductance * c.coarse[axis] / (volume(c.coarse) / c.coarse[axis]);
}

double local_field(const Fixture& c,
                   const Grid& grid,
                   const std::vector<double>& fractions,
                   Window w,
                   int axis,
                   bool wide,
                   Diagnostics& d) {
    if (wide) {
        // One adjacent coarse cell at each terminal, clipped at the specimen boundary.
        const int halo = w.count[axis];
        const int end = std::min(grid.shape()[axis], w.origin[axis] + 2 * halo);
        w.origin[axis] = std::max(0, w.origin[axis] - halo);
        w.count[axis] = end - w.origin[axis];
    }
    Field f;
    Index length{};
    for (int a = 0; a < 3; ++a) {
        length[a] = w.count[a] * c.extraction[a];
        for (int i = 0; i <= w.count[a]; ++i)
            f.grid.faces[a].push_back(i * c.extraction[a]);
    }
    visit(w.count, [&](Index p) {
        const double k = mixture(c, fractions[grid.id(w.global(p))]);
        f.ids.push_back(static_cast<std::uint32_t>(f.materials.size()));
        f.materials.push_back({st::Tensor::scalar, {k, k, k}});
    });
    const auto m = solve_case(c, f, axis, true);
    ++d.local_solves;
    d.local_max_residual = std::max(d.local_max_residual, m.residual);
    const double resistance = (m.surface - c.cold) / m.bottom;
    const double area = volume(length) / length[axis] * c.dbu * c.dbu;
    return length[axis] * c.dbu / (resistance * area);
}
} // namespace

Field extract_materials(const Fixture& c,
                        std::string_view method,
                        std::string_view resolution,
                        Diagnostics& d) {
    if (method == "v1_diag3")
        return map_baseline(c, d);
    const bool reference = method == "reference";
    const auto level = resolution == "initial" ? 0 : resolution == "mid" ? 1 : 2;
    auto fine = make_grid(c, reference ? c.reference[level] : c.extraction, reference);
    const auto& [x, y, z] = fine.faces;
    std::vector<double> fractions(fine.size());
    Field out;
    if (reference)
        out.materials = {{st::Tensor::scalar, {c.base, c.base, c.base}},
                         {st::Tensor::scalar, {c.cu, c.cu, c.cu}}};
    visit(fine.shape(), [&](Index p) {
        auto [i, j, k] = p;
        const Mask copper = mask(c, x[i], x[i + 1], y[j], y[j + 1], z[k]);
        const int area = (x[i + 1] - x[i]) * (y[j + 1] - y[j]);
        if (reference) {
            // Direct phase assignment. Analytic area is used only to audit the staircase.
            out.ids.push_back(copper.centre ? 1 : 0);
            fractions[fine.id(p)] = double(copper.centre);
            const double pixel = copper.centre ? area : 0;
            d.copper += pixel * (z[k + 1] - z[k]);
            d.staircase += std::abs(pixel - copper.area) * (z[k + 1] - z[k]);
        } else {
            fractions[fine.id(p)] = copper.area / area;
        }
    });
    d.channel = channel(fine, fractions, c.normal);
    if (reference) {
        out.grid = std::move(fine);
        return out;
    }
    d.extraction_cells = fine.size();
    if (c.gap[1] > c.gap[0])
        d.extraction_gap = d.channel ? "gap_missed" : "gap_resolved";

    out.grid = make_grid(c, c.coarse);
    Index ratio{};
    for (int a = 0; a < 3; ++a) {
        if (c.coarse[a] % c.extraction[a] != 0)
            throw std::runtime_error("expected nested extraction and coarse grids");
        ratio[a] = c.coarse[a] / c.extraction[a];
    }
    std::vector<double> coarse_fraction;
    visit(out.grid.shape(), [&](Index cell) {
        Window w{cell, ratio};
        for (int a = 0; a < 3; ++a)
            w.origin[a] *= ratio[a];
        // On these nested grids each intersection is an entire extraction cell.
        double copper = 0;
        visit(w.count,
              [&](Index p) { copper += fractions[fine.id(w.global(p))] * volume(c.extraction); });
        d.copper += copper;
        coarse_fraction.push_back(copper / volume(c.coarse));
        st::Triple k{};
        for (int a = 0; a < 3; ++a) {
            if (method == "fraction")
                k[a] = mixture(c, coarse_fraction.back());
            else if (method == "network")
                k[a] = network(c, fine, fractions, w, a);
            else if (method == "local_field")
                k[a] = local_field(c, fine, fractions, w, a, resolution == "wide", d);
            else
                throw std::runtime_error("unknown extraction method");
        }
        out.ids.push_back(static_cast<std::uint32_t>(out.materials.size()));
        out.materials.push_back({st::Tensor::diag3, k});
    });
    if (method == "fraction")
        d.channel = channel(out.grid, coarse_fraction, c.normal);
    return out;
}
} // namespace gap
