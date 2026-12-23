#include "model.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace gap {
Measurement solve_case(const Fixture& c, const Field& field, int normal, bool local) {
    // Swap the drive axis with z. In both global experiments physical y remains solver y.
    Grid g = field.grid;
    std::swap(g.faces[normal], g.faces[2]);
    st::Problem p;
    p.x = g.metres(0, c.dbu);
    p.y = g.metres(1, c.dbu);
    p.z = g.metres(2, c.dbu);
    p.materials = field.materials;
    for (auto& m : p.materials)
        std::swap(m.k[normal], m.k[2]);
    auto [nx, ny, nz] = g.shape();
    p.material.reserve(g.size());
    for (int i = 0; i < nx; ++i)
        for (int j = 0; j < ny; ++j)
            for (int k = 0; k < nz; ++k) {
                Index u{i, j, k};
                std::swap(u[normal], u[2]);
                const auto id = field.grid.id(u);
                p.material.push_back(field.ids.at(id));
                if (!field.direction.empty())
                    p.direction.push_back(field.direction.at(id));
            }
    p.bottom_K = c.cold;
    p.ambient_K = c.hot;
    p.h = c.h;
    st::Options options;
    Measurement m;
    auto& [x, y, z] = g.faces;
    long double surface = 0, transverse = 0, magnitude = 0;
    std::array<long double, 2> planes{};
    options.face = [&](const st::Face& face) {
        if (face.side != 6 && (local || (face.side != 5 && face.side != 0)))
            return;
        const int k = int(face.cell % nz);
        const int j = int(face.cell / nz % ny);
        const int i = int(face.cell / nz / ny);
        const int area = (x[i + 1] - x[i]) * (y[j + 1] - y[j]);
        if (face.side == 6)
            surface += face.rise * area;
        else if (face.side == 5 && y[j] >= c.branch[0] && y[j + 1] <= c.branch[1])
            m.branch += face.out_W;
        else if (face.axis == 2 && face.side == 0) {
            for (int s = 0; s < 2; ++s)
                if (z[k + 1] == c.sections[s])
                    planes[s] += face.rise * area;
        } else if (face.axis == 1 && face.side == 0) {
            // Positive is outward from the measured strip. Count each physical face once.
            for (int side = 0; side < 2; ++side)
                if (y[j + 1] == c.branch[side]) {
                    transverse += (side ? 1 : -1) * face.out_W;
                    magnitude += std::abs(face.out_W);
                }
        }
    };
    auto result = st::solve(p, options);
    if (!result)
        throw std::runtime_error(result.error().path + " " + result.error().reason);
    const auto& r = result.value();
    const auto& b = r.balance;
    m.surface = c.cold + double(surface / (x.back() * y.back()));
    m.bottom = b.side_W[4];
    m.top = b.side_W[5];
    m.global = b.global_W;
    m.max_cell = b.max_cell_W;
    m.mismatch = b.max_jump_W;
    m.residual = r.true_relative_residual;
    m.iterations = r.iterations;
    if (!(m.bottom > 0 && m.top < 0 && m.surface > c.cold && m.mismatch < 1e-8 &&
          m.residual <= 3e-10 && m.max_cell < 1e-8 && std::abs(m.global) < 1e-9))
        throw std::runtime_error("invalid flow or balance");
    if (!local) {
        m.sections = measure_sections(c, g, r.rise, planes);
        m.transverse = double(transverse);
        m.absolute = double(magnitude);
    }
    return m;
}
} // namespace gap
