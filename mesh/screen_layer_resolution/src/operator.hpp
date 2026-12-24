#pragma once
#include "chipcae/mesh/screen_layer_resolution/v1.hpp"
#include "mesh_validation.hpp"

#include <cmath>
#include <stdexcept>
namespace chipcae::mesh::screen_layer_resolution::v1::detail {
struct Cell {
    double dx, dy, dz;
    std::array<double, 3> k;
};
struct Edge {
    std::size_t a, b;
    double g;
};
struct Boundary {
    std::size_t cell, side;
    double g, t;
};
struct Operator {
    std::vector<Cell> cells;
    std::vector<Edge> edges;
    std::vector<Boundary> boundaries;
};
inline Operator assemble(const Mesh& m, const Interfaces& f, const ThermalInput& t) {
    if (!valid_mesh(m))
        throw std::runtime_error("invalid mesh dimensions, offsets or edges");
    if ((!t.source_W.empty() && t.source_W.size() != m.cells) ||
        (!t.dirichlet_K.empty() && t.dirichlet_K.size() != 6 * m.cells) ||
        !std::isfinite(t.bottom_K) || !std::isfinite(t.ambient_K) || !std::isfinite(t.top_h) ||
        t.top_h <= 0)
        throw std::runtime_error("invalid thermal input");
    auto rebuilt = build_interfaces(m);
    if (std::holds_alternative<Error>(rebuilt))
        throw std::runtime_error("invalid interface mesh");
    const auto& expected = std::get<Interfaces>(rebuilt);
    if (f.by_parent != expected.by_parent || f.faces.size() != expected.faces.size())
        throw std::runtime_error("incomplete interfaces");
    for (std::size_t n = 0; n < f.faces.size(); ++n) {
        const auto& a = f.faces[n];
        const auto& b = expected.faces[n];
        if (a.layer != b.layer || a.lower != b.lower || a.upper != b.upper ||
            a.lower_parent != b.lower_parent || a.upper_parent != b.upper_parent ||
            a.rect != b.rect || a.area != b.area || a.center != b.center || a.normal != b.normal)
            throw std::runtime_error("invalid interface geometry");
    }
    Operator op;
    op.cells.resize(m.cells);
    for (std::size_t n = 0; n < m.layers.size(); ++n) {
        const auto& l = m.layers[n];
        std::array<double, 3> k{};
        for (const auto& mat : m.input.materials)
            if (mat.id == l.material)
                k = mat.k;
        for (double v : k)
            if (!std::isfinite(v) || v <= 0)
                throw std::runtime_error("invalid conductivity");
        for (std::size_t j = 0; j < l.ny; ++j)
            for (std::size_t i = 0; i < l.nx; ++i) {
                auto c = l.offset + j * l.nx + i;
                Cell v{l.x_edges[i + 1] - l.x_edges[i],
                       l.y_edges[j + 1] - l.y_edges[j],
                       l.z_hi - l.z_lo,
                       k};
                op.cells[c] = v;
                if (i + 1 < l.nx) {
                    double dx = l.x_edges[i + 2] - l.x_edges[i + 1];
                    op.edges.push_back({c, c + 1, v.dy * v.dz * k[0] / ((v.dx + dx) / 2)});
                }
                if (j + 1 < l.ny) {
                    double dy = l.y_edges[j + 2] - l.y_edges[j + 1];
                    op.edges.push_back({c, c + l.nx, v.dx * v.dz * k[1] / ((v.dy + dy) / 2)});
                }
                std::array<bool, 6> exterior{
                    i == 0, i + 1 == l.nx, j == 0, j + 1 == l.ny, n == 0, n + 1 == m.layers.size()};
                const std::array<double, 3> widths{v.dx, v.dy, v.dz};
                for (std::size_t s = 0; s < 6; ++s)
                    if (exterior[s]) {
                        auto d = s / 2;
                        double area = widths[(d + 1) % 3] * widths[(d + 2) % 3];
                        double g = 2 * area * k[d] / widths[d];
                        if (!t.dirichlet_K.empty()) {
                            double temp = t.dirichlet_K[c * 6 + s];
                            if (!std::isfinite(temp))
                                throw std::runtime_error("invalid boundary temperature");
                            op.boundaries.push_back({c, s, g, temp});
                        } else if (s == 4)
                            op.boundaries.push_back({c, s, g, t.bottom_K});
                        else if (s == 5)
                            op.boundaries.push_back(
                                {c, s, area / (v.dz / (2 * k[2]) + 1 / t.top_h), t.ambient_K});
                    }
            }
    }
    for (const auto& s : f.faces) {
        if (s.lower >= m.cells || s.upper >= m.cells)
            throw std::runtime_error("invalid interface cell");
        const auto& a = op.cells[s.lower];
        const auto& b = op.cells[s.upper];
        op.edges.push_back(
            {s.lower, s.upper, s.area / (a.dz / (2 * a.k[2]) + b.dz / (2 * b.k[2]))});
    }
    for (double v : t.source_W)
        if (!std::isfinite(v))
            throw std::runtime_error("invalid source");
    return op;
}
inline std::vector<FacePower>
recover(const Interfaces& f, const Operator& op, const std::vector<Temperature>& temp) {
    std::vector<FacePower> out;
    for (std::size_t n = 0; n < f.faces.size(); ++n) {
        const auto& s = f.faces[n];
        const auto& a = op.cells[s.lower];
        const auto& b = op.cells[s.upper];
        double gl = 2 * s.area * a.k[2] / a.dz, gh = 2 * s.area * b.k[2] / b.dz;
        // Keep the small correction separate from the more conductive cell's rise.
        const auto anchor = gl >= gh ? temp[s.lower] : temp[s.upper];
        const double correction = gl >= gh ? (temp[s.upper] - temp[s.lower]) * (gh / (gl + gh))
                                           : (temp[s.lower] - temp[s.upper]) * (gl / (gl + gh));
        Temperature face{anchor.base, anchor.increment + correction};
        out.push_back({n, face, gl, gh, gl * (temp[s.lower] - face), gh * (temp[s.upper] - face)});
    }
    return out;
}
} // namespace chipcae::mesh::screen_layer_resolution::v1::detail
