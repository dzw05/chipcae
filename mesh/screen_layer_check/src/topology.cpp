#include <algorithm>
#include <chipcae/mesh/screen_layer_check/check.hpp>
#include <cmath>
#include <limits>
#include <set>
namespace chipcae::mesh::screen_layer_check {
namespace {
using J = ObjectV1;
ResultV1 invalid(const std::string& key) {
    J a;
    a["error_object"] = key;
    return {a, true, "invalid structured object: " + key};
}
bool finite(double v) {
    return std::isfinite(v);
}
std::size_t cv(const std::array<std::size_t, 3>& p, const std::array<std::size_t, 3>& n) {
    return (p[1] * n[0] + p[0]) * n[2] + p[2];
}
} // namespace
ResultV1 validate(const StructuredViewV1& v) {
    std::size_t count = 1;
    std::array<std::size_t, 3> n{};
    for (std::size_t a = 0; a < 3; ++a) {
        if (v.axes[a].size() < 2)
            return invalid("axes");
        n[a] = v.axes[a].size() - 1;
        if (n[a] > std::numeric_limits<std::size_t>::max() / count)
            return invalid("shape");
        count *= n[a];
        for (std::size_t i = 0; i <= n[a]; ++i)
            if (!finite(v.axes[a][i]) || (i && v.axes[a][i] <= v.axes[a][i - 1]))
                return invalid("axes");
    }
    if (!finite(v.reference_K))
        return invalid("reference_K");
    if (v.cv_dof.size() != count || v.dof_cv.size() != count || v.rise_K.size() != count ||
        v.source_W.size() != count)
        return invalid("shape");
    for (std::size_t c = 0; c < count; ++c) {
        if (v.cv_dof[c] != c || v.dof_cv[c] != c)
            return invalid("cv_dof");
        if (!finite(v.rise_K[c]) || !finite(v.source_W[c]))
            return invalid("field");
    }
    for (std::size_t i = 0; i < v.input_block_ids.size(); ++i)
        if (i && v.input_block_ids[i] <= v.input_block_ids[i - 1])
            return invalid("input_block_ids");
    if (v.blocks.empty() || v.tensor_diag.empty())
        return invalid("blocks");
    for (const auto& t : v.tensor_diag)
        for (double k : t)
            if (!finite(k) || k <= 0)
                return invalid("tensor_diag");
    for (const auto& b : v.blocks) {
        if (b.tensor >= v.tensor_diag.size())
            return invalid("block_tensor");
        if (b.input_source_id < -1)
            return invalid("block_source_id");
        if (b.input_source_id != -1 && !std::binary_search(v.input_block_ids.begin(),
                                                           v.input_block_ids.end(),
                                                           b.input_source_id))
            return invalid("block_source_id");
        for (std::size_t a = 0; a < 3; ++a)
            if (b.begin[a] >= b.end[a] || b.end[a] > n[a])
                return invalid("block_bounds");
    }
    // Validate unique coverage before allocating per-cell recovery arrays.
    for (std::size_t j = 0; j < n[1]; ++j)
        for (std::size_t i = 0; i < n[0]; ++i)
            for (std::size_t k = 0; k < n[2]; ++k) {
                std::array<std::size_t, 3> p{i, j, k};
                std::size_t covered = 0;
                for (const auto& b : v.blocks)
                    if (i >= b.begin[0] && i < b.end[0] && j >= b.begin[1] && j < b.end[1] &&
                        k >= b.begin[2] && k < b.end[2])
                        ++covered;
                if (covered != 1)
                    return invalid("block_coverage");
                double volume = 1;
                for (std::size_t a = 0; a < 3; ++a)
                    volume *= v.axes[a][p[a] + 1] - v.axes[a][p[a]];
                if (!finite(volume) || volume <= 0)
                    return invalid("volume");
            }
    std::size_t nb = 0;
    for (std::size_t a = 0; a < 3; ++a) {
        const auto plane = count / n[a];
        if (plane > std::numeric_limits<std::size_t>::max() / 2 - nb / 2)
            return invalid("shape");
        nb += 2 * plane;
        if (v.conductance[a].size() != count)
            return invalid("conductance");
        for (std::size_t j = 0; j < n[1]; ++j)
            for (std::size_t i = 0; i < n[0]; ++i)
                for (std::size_t k = 0; k < n[2]; ++k) {
                    std::array<std::size_t, 3> p{i, j, k};
                    double g = v.conductance[a][cv(p, n)];
                    if (!finite(g) || (p[a] + 1 == n[a] ? g != 0 : g <= 0))
                        return invalid("conductance");
                }
    }
    if (v.boundary.size() != nb)
        return invalid("boundary");
    for (const auto& b : v.boundary) {
        if (b.kind != "adiabatic" && b.kind != "dirichlet" && b.kind != "convection")
            return invalid("boundary.kind");
        if (!finite(b.temperature_K) || !finite(b.h_W_m2K) || b.h_W_m2K < 0 ||
            !finite(b.diagonal_W_K) || !finite(b.rhs_W))
            return invalid("boundary");
    }
    return {J(), false, {}};
}
ResultV1 check_interfaces(const StructuredViewV1& v) {
    auto validation = validate(v);
    if (validation.rejected)
        return validation;
    std::array<std::size_t, 3> n{v.axes[0].size() - 1, v.axes[1].size() - 1, v.axes[2].size() - 1};
    const auto count = v.rise_K.size();
    std::vector<std::array<double, 3>> conductivity(count);
    for (std::size_t j = 0; j < n[1]; ++j)
        for (std::size_t i = 0; i < n[0]; ++i)
            for (std::size_t k = 0; k < n[2]; ++k)
                for (const auto& b : v.blocks)
                    if (i >= b.begin[0] && i < b.end[0] && j >= b.begin[1] && j < b.end[1] &&
                        k >= b.begin[2] && k < b.end[2])
                        conductivity[cv({i, j, k}, n)] = v.tensor_diag[b.tensor];
    std::vector<double> balance(count);
    J faces = J::array();
    std::vector<std::array<std::size_t, 6>> boundary_index(count);
    std::size_t bi = 0;
    for (std::size_t j = 0; j < n[1]; ++j)
        for (std::size_t i = 0; i < n[0]; ++i)
            for (std::size_t k = 0; k < n[2]; ++k) {
                std::array<std::size_t, 3> p{i, j, k};
                for (std::size_t a = 0; a < 3; ++a) {
                    if (p[a] == 0)
                        boundary_index[cv(p, n)][2 * a] = bi++;
                    if (p[a] + 1 == n[a])
                        boundary_index[cv(p, n)][2 * a + 1] = bi++;
                }
            }
    for (std::size_t a = 0; a < 3; ++a) {
        // All planes, stable (j,i,k) per direction; no explicit production face table.
        for (std::size_t j = 0; j < n[1] + (a == 1 ? 1 : 0); ++j)
            for (std::size_t i = 0; i < n[0] + (a == 0 ? 1 : 0); ++i)
                for (std::size_t k = 0; k < n[2] + (a == 2 ? 1 : 0); ++k) {
                    std::array<std::size_t, 3> p{i, j, k};
                    const bool outer = p[a] == 0 || p[a] == n[a];
                    auto lo = p, hi = p;
                    if (p[a])
                        --lo[a];
                    if (hi[a] == n[a])
                        --hi[a];
                    const auto lc = cv(lo, n), hc = cv(hi, n);
                    double area = 1;
                    for (std::size_t b = 0; b < 3; ++b)
                        if (b != a)
                            area *= v.axes[b][p[b] + 1] - v.axes[b][p[b]];
                    auto half = [&](const auto& cell) {
                        return area * conductivity[cv(cell, n)][a] /
                               ((v.axes[a][cell[a] + 1] - v.axes[a][cell[a]]) / 2);
                    };
                    J f;
                    f["axis"] = a;
                    f["plane"] = p[a];
                    f["area_m2"] = area;
                    f["ordinal"] = faces.size();
                    if (!outer) {
                        double g1 = half(lo), g2 = half(hi);
                        const double small = std::min(g1, g2), large = std::max(g1, g2);
                        const double g = small / (1 + small / large);
                        const long double x1 = v.rise_K[lc], x2 = v.rise_K[hc];
                        const double xf = static_cast<double>((g / g2) * x1 + (g / g1) * x2);
                        if (!finite(g1) || !finite(g2) || g1 <= 0 || g2 <= 0 || !finite(g) ||
                            g <= 0)
                            return invalid("conductance");
                        // Both outward fluxes share the same equivalent conductance;
                        // the rounded face temperature is for reporting only.
                        const double w1 = static_cast<double>(g * (x1 - x2)), w2 = -w1;
                        balance[lc] += w1;
                        balance[hc] += w2;
                        f["lo"] = lc;
                        f["hi"] = hc;
                        f["G_recomputed_W_K"] = g;
                        f["G_production_W_K"] = v.conductance[a][lc];
                        f["face_K"] = xf + v.reference_K;
                        f["out_lo_W"] = w1;
                        f["out_hi_W"] = w2;
                        f["absolute_difference_W_K"] =
                            std::abs(g - f.at("G_production_W_K").as<double>());
                        f["relative_difference"] =
                            std::abs(g - f.at("G_production_W_K").as<double>()) / g;
                    } else {
                        const auto& cell = p[a] == 0 ? hi : lo;
                        auto c = cv(cell, n);
                        const auto& b = v.boundary[boundary_index[c][2 * a + (p[a] == 0 ? 0 : 1)]];
                        double gc = half(cell), g = 0, xf = v.rise_K[c];
                        if (b.kind == "dirichlet") {
                            g = gc;
                            xf = b.temperature_K - v.reference_K;
                        }
                        if (b.kind == "convection" && b.h_W_m2K > 0) {
                            double ha = b.h_W_m2K * area;
                            g = 1 / (1 / gc + 1 / ha);
                            xf = (gc * v.rise_K[c] + ha * (b.temperature_K - v.reference_K)) /
                                 (gc + ha);
                        }
                        if (!finite(gc) || gc <= 0 || !finite(g) || !finite(xf))
                            return invalid("conductance");
                        double w = gc * (v.rise_K[c] - xf);
                        balance[c] += w;
                        f["cell"] = c;
                        f["out_W"] = w;
                        f["face_K"] = xf + v.reference_K;
                        f["boundary_diag_recomputed"] = g;
                        f["boundary_rhs_recomputed"] = g * (b.temperature_K - v.reference_K);
                        f["diagonal_difference"] = g - b.diagonal_W_K;
                        f["rhs_difference"] = g * (b.temperature_K - v.reference_K) - b.rhs_W;
                    }
                    for (const auto& member : f.object_range())
                        if (member.value().is_number() && !finite(member.value().as<double>()))
                            return invalid("interface_flux");
                    // No floating engineering tolerance is inferred from these raw differences.
                    f["status"] = "UNVERIFIED";
                    f["missing_reason"] = "locked numerical gates absent; Zhiwei";
                    faces.push_back(f);
                }
    }
    J a;
    a["faces"] = faces;
    a["cell_balance_W"] = J::array();
    double global = 0;
    for (std::size_t c = 0; c < count; ++c) {
        balance[c] -= v.source_W[c];
        if (!finite(balance[c]))
            return invalid("balance");
        a["cell_balance_W"].push_back(balance[c]);
        global += balance[c];
    }
    if (!finite(global))
        return invalid("balance");
    a["global_balance_W"] = global;
    a["numerical_status"] = "UNVERIFIED";
    return {a, false, {}};
}
} // namespace chipcae::mesh::screen_layer_check
