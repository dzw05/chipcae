#include "chipcae/mesh/screen_layer_resolution/v1.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <set>
#include <stdexcept>
namespace chipcae::mesh::screen_layer_resolution::v1 {
bool accepts(Gate g, double x) {
    if (!std::isfinite(x))
        return false;
    x = std::abs(x);
    switch (g) {
    case Gate::jump_W:
    case Gate::cell_W:
        return x < 1e-8;
    case Gate::global_W:
    case Gate::adiabatic_W:
        return x < 1e-9;
    case Gate::layered_K:
        return x <= 1e-6;
    }
    return false;
}
Expected<std::vector<double>> f8_roundtrip(std::span<const double> in) {
    std::vector<double> out;
    out.reserve(in.size());
    for (double v : in)
        out.push_back(std::bit_cast<double>(std::bit_cast<std::uint64_t>(v)));
    return out;
}
Expected<Audit> authorize(std::span<const Evidence>) {
    return Error{"method_lock",
                 "UNSUPPORTED: no independently verified dual-signed method lock schema"};
}
Expected<Audit>
audit(const Mesh& m, const Interfaces& f, const ThermalInput& t, const Solution& s) {
    auto invalid = []() { return Error{"audit", "inconsistent geometry or power records"}; };
    auto rebuilt = build_interfaces(m);
    if (auto* e = std::get_if<Error>(&rebuilt))
        return *e;
    const auto& expected = std::get<Interfaces>(rebuilt);
    if (f.by_parent != expected.by_parent || f.faces.size() != expected.faces.size() ||
        s.powers.size() != f.faces.size() || s.temperature_K.size() != m.cells)
        return invalid();
    for (std::size_t n = 0; n < f.faces.size(); ++n) {
        const auto& a = f.faces[n];
        const auto& b = expected.faces[n];
        if (a.layer != b.layer || a.lower != b.lower || a.upper != b.upper ||
            a.lower_parent != b.lower_parent || a.upper_parent != b.upper_parent ||
            a.rect != b.rect || a.area != b.area || a.center != b.center || a.normal != b.normal)
            return invalid();
    }
    for (double v : s.temperature_K)
        if (!std::isfinite(v))
            return invalid();
    try {
        if ((!t.source_W.empty() && t.source_W.size() != m.cells) ||
            (!t.dirichlet_K.empty() && t.dirichlet_K.size() != 6 * m.cells) ||
            !std::isfinite(t.bottom_K) || !std::isfinite(t.ambient_K) || !std::isfinite(t.top_h) ||
            t.top_h <= 0 || (t.dirichlet_K.empty() && s.lateral_face_K.size() != m.cells))
            return invalid();
        for (double q : t.source_W)
            if (!std::isfinite(q))
                return invalid();
        for (double temperature : t.dirichlet_K)
            if (!std::isfinite(temperature))
                return invalid();
        std::vector<double> vertical(m.cells);

        Audit a;
        a.synthetic_ok = true;
        a.cell_W.resize(m.cells);
        auto record = [&](std::string check, std::string object, double value, Gate gate) {
            bool ok = accepts(gate, value);
            a.synthetic_ok = a.synthetic_ok && ok;
            a.items.push_back({std::move(check),
                               std::move(object),
                               ok ? "SYNTHETIC_OK" : "FAIL",
                               "N0 v3.2 checker-lock §2",
                               "",
                               value,
                               0,
                               std::abs(value),
                               0});
        };
        auto unsigned_item = [&](std::string check, std::string object, double value) {
            a.items.push_back(
                {std::move(check),
                 std::move(object),
                 "UNVERIFIED",
                 "c1218 brief / N0 checker-lock",
                 "Zhiwei: signed criterion and independent method verification missing",
                 value,
                 0,
                 std::abs(value),
                 0});
        };
        for (std::size_t c = 0; c < m.cells; ++c)
            if (!t.source_W.empty())
                a.cell_W[c] = -t.source_W[c];
        // Integrate outward physical fluxes directly, without the solver operator.
        for (std::size_t n = 0; n < m.layers.size(); ++n) {
            const auto& l = m.layers[n];
            std::array<double, 3> k{};
            for (const auto& material : m.input.materials)
                if (material.id == l.material)
                    k = material.k;
            for (double value : k)
                if (!std::isfinite(value) || value <= 0)
                    return invalid();
            for (std::size_t j = 0; j < l.ny; ++j)
                for (std::size_t i = 0; i < l.nx; ++i) {
                    const auto c = l.offset + j * l.nx + i;
                    const std::array<double, 3> d{l.x_edges[i + 1] - l.x_edges[i],
                                                  l.y_edges[j + 1] - l.y_edges[j],
                                                  l.z_hi - l.z_lo};
                    vertical[c] = k[2] / d[2];
                    if (i + 1 < l.nx) {
                        double distance = (l.x_edges[i + 2] - l.x_edges[i]) / 2;
                        double q = k[0] * d[1] * d[2] / distance *
                                   (s.temperature_K[c] - s.temperature_K[c + 1]);
                        a.cell_W[c] += q;
                        a.cell_W[c + 1] -= q;
                    }
                    if (j + 1 < l.ny) {
                        double distance = (l.y_edges[j + 2] - l.y_edges[j]) / 2;
                        double q = k[1] * d[0] * d[2] / distance *
                                   (s.temperature_K[c] - s.temperature_K[c + l.nx]);
                        a.cell_W[c] += q;
                        a.cell_W[c + l.nx] -= q;
                    }
                    const std::array<bool, 6> exterior{i == 0,
                                                       i + 1 == l.nx,
                                                       j == 0,
                                                       j + 1 == l.ny,
                                                       n == 0,
                                                       n + 1 == m.layers.size()};
                    for (std::size_t side = 0; side < 6; ++side) {
                        if (!exterior[side])
                            continue;
                        const auto axis = side / 2;
                        const double area = d[(axis + 1) % 3] * d[(axis + 2) % 3];
                        double q = 0;
                        if (!t.dirichlet_K.empty())
                            q = area * k[axis] / (d[axis] / 2) *
                                (s.temperature_K[c] - t.dirichlet_K[6 * c + side]);
                        else if (side < 4) {
                            const auto face = s.lateral_face_K[c][side];
                            if (!std::isfinite(face.base) || !std::isfinite(face.increment))
                                return invalid();
                            q = area * k[axis] / (d[axis] / 2) * (s.temperature_K[c] - face);
                        } else if (side == 4)
                            q = area * k[2] / (d[2] / 2) * (s.temperature_K[c] - t.bottom_K);
                        else if (side == 5)
                            q = area * (s.temperature_K[c] - t.ambient_K) /
                                (d[2] / (2 * k[2]) + 1 / t.top_h);
                        a.side_W[side] += q;
                        a.cell_W[c] += q;
                        a.global_W += q;
                    }
                    if (!t.source_W.empty())
                        a.global_W -= t.source_W[c];
                }
        }
        std::set<std::size_t> seen;
        std::vector<double> parent_lower(m.cells), parent_upper(m.cells);
        std::vector<std::size_t> count_lower(m.cells), count_upper(m.cells);
        // Numerical identity of W/K records: relative roundoff only, not a power gate
        // or an additional physical acceptance tolerance.
        auto same_conductance = [](double reported, double recomputed) {
            return std::isfinite(reported) && std::isfinite(recomputed) && reported > 0 &&
                   recomputed > 0 &&
                   std::abs(reported - recomputed) / std::max(reported, recomputed) <=
                       8 * std::numeric_limits<double>::epsilon();
        };
        for (const auto& p : s.powers) {
            if (p.subface >= f.faces.size() || !seen.insert(p.subface).second)
                return invalid();
            const auto& face = f.faces[p.subface];
            double gl = 2 * face.area * vertical[face.lower],
                   gh = 2 * face.area * vertical[face.upper];
            double ql = gl * (s.temperature_K[face.lower] - p.face_K),
                   qh = gh * (s.temperature_K[face.upper] - p.face_K);
            if (!std::isfinite(p.face_K) || !same_conductance(p.g_lower, gl) ||
                !same_conductance(p.g_upper, gh) || !accepts(Gate::jump_W, p.lower_W - ql) ||
                !accepts(Gate::jump_W, p.upper_W - qh))
                return invalid();
            record("jump", std::to_string(p.subface), ql + qh, Gate::jump_W);
            record("reported_jump", std::to_string(p.subface), p.lower_W + p.upper_W, Gate::jump_W);
            a.max_jump_W =
                std::max({a.max_jump_W, std::abs(ql + qh), std::abs(p.lower_W + p.upper_W)});
            a.cell_W[face.lower] += ql;
            a.cell_W[face.upper] += qh;
            parent_lower[face.lower] += ql + qh;
            parent_upper[face.upper] += ql + qh;
            ++count_lower[face.lower];
            ++count_upper[face.upper];
        }
        for (std::size_t c = 0; c < m.cells; ++c)
            record("cell", std::to_string(c), a.cell_W[c], Gate::cell_W);
        record("global", "all", a.global_W, Gate::global_W);
        const std::array<std::string, 4> names{"xmin", "xmax", "ymin", "ymax"};
        if (t.dirichlet_K.empty())
            for (std::size_t n = 0; n < 4; ++n)
                record("adiabatic", names[n], a.side_W[n], Gate::adiabatic_W);
        for (std::size_t c = 0; c < m.cells; ++c) {
            if (count_lower[c] > 1) {
                a.coarse_W.push_back(parent_lower[c]);
                unsigned_item("coarse_face", std::to_string(c) + "/zmax", parent_lower[c]);
            }
            if (count_upper[c] > 1) {
                a.coarse_W.push_back(parent_upper[c]);
                unsigned_item("coarse_face", std::to_string(c) + "/zmin", parent_upper[c]);
            }
        }
        if (!t.dirichlet_K.empty()) {
            for (std::size_t c = 0; c < m.cells; ++c)
                unsigned_item("local_temperature", std::to_string(c), s.temperature_K[c]);
            for (const auto& p : s.powers)
                unsigned_item("local_flux", std::to_string(p.subface), p.lower_W);
            unsigned_item("peak_location",
                          "all",
                          static_cast<double>(
                              std::max_element(s.temperature_K.begin(), s.temperature_K.end()) -
                              s.temperature_K.begin()));
        }
        return a;
    } catch (const std::exception& e) {
        return Error{"audit", e.what()};
    }
}
} // namespace chipcae::mesh::screen_layer_resolution::v1
