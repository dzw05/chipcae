#include "operator.hpp"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <set>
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
        const auto op = detail::assemble(m, f, t);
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
        // In-plane edges precede subfaces in the assembled operator.
        const auto interior = op.edges.size() - f.faces.size();
        for (std::size_t n = 0; n < interior; ++n) {
            const auto& e = op.edges[n];
            double q = e.g * (s.temperature_K[e.a] - s.temperature_K[e.b]);
            a.cell_W[e.a] += q;
            a.cell_W[e.b] -= q;
        }
        std::set<std::size_t> seen;
        std::vector<double> parent_lower(m.cells), parent_upper(m.cells);
        for (const auto& p : s.powers) {
            if (p.subface >= f.faces.size() || !seen.insert(p.subface).second)
                return invalid();
            const auto& face = f.faces[p.subface];
            const auto& lo = op.cells[face.lower];
            const auto& hi = op.cells[face.upper];
            double gl = 2 * face.area * lo.k[2] / lo.dz, gh = 2 * face.area * hi.k[2] / hi.dz;
            double ql = gl * (s.temperature_K[face.lower] - p.face_K),
                   qh = gh * (s.temperature_K[face.upper] - p.face_K);
            if (!std::isfinite(p.face_K) || !accepts(Gate::jump_W, p.g_lower - gl) ||
                !accepts(Gate::jump_W, p.g_upper - gh) || !accepts(Gate::jump_W, p.lower_W - ql) ||
                !accepts(Gate::jump_W, p.upper_W - qh))
                return invalid();
            record("jump", std::to_string(p.subface), ql + qh, Gate::jump_W);
            a.max_jump_W = std::max(a.max_jump_W, std::abs(ql + qh));
            a.cell_W[face.lower] += ql;
            a.cell_W[face.upper] += qh;
            parent_lower[face.lower] += ql + qh;
            parent_upper[face.upper] += ql + qh;
        }
        for (const auto& b : op.boundaries) {
            double q = b.g * (s.temperature_K[b.cell] - b.t);
            a.side_W[b.side] += q;
            a.cell_W[b.cell] += q;
        }
        for (std::size_t c = 0; c < m.cells; ++c) {
            record("cell", std::to_string(c), a.cell_W[c], Gate::cell_W);
            a.global_W += a.cell_W[c];
        }
        record("global", "all", a.global_W, Gate::global_W);
        const std::array<std::string, 4> names{"xmin", "xmax", "ymin", "ymax"};
        for (std::size_t n = 0; n < 4; ++n)
            record("adiabatic", names[n], a.side_W[n], Gate::adiabatic_W);
        for (std::size_t c = 0; c < m.cells; ++c)
            if (f.by_parent[c].size() > 1) {
                bool lower = f.faces[f.by_parent[c][0]].lower == c;
                double v = lower ? parent_lower[c] : parent_upper[c];
                a.coarse_W.push_back(v);
                unsigned_item("coarse_face", std::to_string(c), v);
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
