#include "chipcae/solvers/fvm/temperature_map.hpp"

#include "mfd_local.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace chipcae::solvers::fvm {
namespace {
using Vector = std::array<long double, 3>;
// Roundoff allowance for sums of double-precision geometric quadrature data.
// This validates the measure; it is not a reconstruction/stabilization parameter.
constexpr long double kMomentRoundoff = 512 * std::numeric_limits<double>::epsilon();
mesh::Error invalid(const std::string& reason) {
    return {"fvm/temperature_map", "INPUT_INVALID: " + reason};
}
} // namespace

Expected<std::vector<double>> map_temperature(const FvGrid& g,
                                              std::span<const double> cells,
                                              std::span<const double> faces,
                                              std::span<const double> rho_cp,
                                              std::span<const TemperaturePoint> points) {
    const auto nc = g.cv_volume.size();
    if (nc == 0 || cells.size() != nc || rho_cp.size() != nc || faces.size() != g.faces.size())
        return invalid("empty grid or inconsistent field sizes");
    for (double t : faces)
        if (!std::isfinite(t))
            return invalid("nonfinite face temperature");

    std::vector<Vector> gradient(nc), first(nc), coordinate_scale(nc);
    std::vector<long double> capacity(nc), weights(nc), slope_integral(nc);
    for (std::size_t c = 0; c < nc; ++c) {
        if (!std::isfinite(cells[c]) || !std::isfinite(rho_cp[c]) || !(rho_cp[c] > 0))
            return invalid("nonfinite temperature or nonpositive heat capacity cv=" +
                           std::to_string(c));
        auto geometry = detail::geometry_defect(g, c);
        if (!geometry)
            return geometry.error();
        capacity[c] = static_cast<long double>(rho_cp[c]) * g.cv_volume[c];
        // Divergence theorem: grad(T)_c = (1/V_c) sum_f A_cf (T_f-T_c).
        // For affine T, N^T R = V I gives the exact gradient on planar-faced
        // concave cells too; neither a centre-distance sign nor star shape is
        // needed. Subtract T_c before summing to retain constant exactness.
        for (auto j = g.cv_face_off[c]; j < g.cv_face_off[c + 1]; ++j) {
            const auto id = static_cast<std::size_t>(g.cv_faces[j]);
            const auto& face = g.faces[id];
            const auto sign = face.lo == static_cast<std::int64_t>(c) ? 1 : -1;
            for (int d = 0; d < 3; ++d)
                gradient[c][d] += sign * static_cast<long double>(face.area_vector[d]) *
                                  (static_cast<long double>(faces[id]) - cells[c]) / g.cv_volume[c];
        }
        for (int d = 0; d < 3; ++d)
            coordinate_scale[c][d] = std::abs(static_cast<long double>(g.cv_centroid[c][d]));
    }

    std::vector<long double> slope(points.size());
    for (std::size_t p = 0; p < points.size(); ++p) {
        const auto& point = points[p];
        const auto c = point.cv;
        if (c >= nc || !std::isfinite(point.capacity_weight) || !(point.capacity_weight > 0))
            return invalid("invalid point CV or capacity weight point=" + std::to_string(p));
        const long double w = point.capacity_weight;
        weights[c] += w;
        for (int d = 0; d < 3; ++d) {
            if (!std::isfinite(point.position[d]))
                return invalid("nonfinite point position point=" + std::to_string(p));
            const auto r = static_cast<long double>(point.position[d]) - g.cv_centroid[c][d];
            first[c][d] += w * r;
            coordinate_scale[c][d] = std::max(coordinate_scale[c][d], std::abs(r));
            slope[p] += gradient[c][d] * r;
        }
        slope_integral[c] += w * slope[p];
    }

    std::vector<long double> correction(nc);
    for (std::size_t c = 0; c < nc; ++c) {
        // With C_c = rho_cp,c V_c, affine reproduction and conservation require
        // sum_p w_p = C_c and sum_p w_p (x_p-x_c) = 0. Fail closed when the
        // supplied quadrature/lumped measure violates either necessary moment.
        if (!(weights[c] > 0) || !std::isfinite(weights[c]) ||
            std::abs(weights[c] - capacity[c]) > kMomentRoundoff * capacity[c])
            return invalid("point capacity does not cover CV cv=" + std::to_string(c));
        for (int d = 0; d < 3; ++d)
            if (!std::isfinite(first[c][d]) ||
                std::abs(first[c][d]) > kMomentRoundoff * capacity[c] * coordinate_scale[c][d])
                return invalid("inconsistent capacity first moment cv=" + std::to_string(c));
        // Start with Ttilde_p = T_c + grad(T)_c . (x_p-x_c). Minimizing
        // sum_p w_p (T_p-Ttilde_p)^2 subject to sum_p w_p T_p = C_c T_c
        // gives a constant correction within each CV:
        //   delta_c = ((C_c-sum w_p) T_c - sum w_p grad(T)_c.(x_p-x_c)) / sum w_p.
        // The moment conditions make delta zero for exact affine data. Wide,
        // centred sums avoid subtracting large absolute thermal energies.
        // These are HEAT CAPACITY weights, never an unweighted nodal average.
        correction[c] = ((capacity[c] - weights[c]) * cells[c] - slope_integral[c]) / weights[c];
    }
    std::vector<double> result(points.size());
    for (std::size_t p = 0; p < points.size(); ++p) {
        const auto c = points[p].cv;
        result[p] = static_cast<double>(cells[c] + slope[p] + correction[c]);
        if (!std::isfinite(result[p]))
            return invalid("nonfinite reconstructed temperature point=" + std::to_string(p));
    }
    return result;
}
} // namespace chipcae::solvers::fvm
