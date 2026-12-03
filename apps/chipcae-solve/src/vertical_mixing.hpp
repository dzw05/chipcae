#pragma once

#include "chipcae/solve/mixture.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace chipcae::solve {
namespace vertical_detail {
inline constexpr double levin_equal_bulk_rel_tol = 1e-12;

inline void validate_fraction(double f) {
    // The ruled fraction contract rejects negative zero before endpoint delegation.
    if (!std::isfinite(f) || std::signbit(f) || f > 1)
        throw InputError(ErrorCode::INPUT_INVALID, "invalid copper fraction");
}

struct Moduli {
    double K, G;
};

inline Moduli validate_phase(const Material& phase, const char* name) {
    // The internal mixing contract restricts both isotropic phases to |nu| < 0.5.
    if (!std::isfinite(phase.E) || phase.E <= 0 || !std::isfinite(phase.nu) ||
        std::abs(phase.nu) >= 0.5 || !std::isfinite(phase.alpha))
        throw InputError(ErrorCode::INPUT_INVALID,
                         std::string("invalid vertical elastic phase: ") + name);
    const double G = phase.E / (2 * (1 + phase.nu));
    const double K = phase.E / (2 * (1 + phase.nu) * (1 - 2 * phase.nu));
    if (!std::isfinite(K) || K <= 0 || !std::isfinite(G) || G <= 0)
        throw InputError(ErrorCode::INPUT_INVALID,
                         std::string("invalid vertical derived K/G: ") + name);
    return {K, G};
}

inline void validate_matrix(const mfem::DenseMatrix& matrix) {
    for (int r = 0; r < 6; ++r) {
        if (matrix(r, r) <= 0)
            throw InputError(ErrorCode::INPUT_INVALID, "invalid vertical constitutive diagonal");
        for (int c = 0; c < 6; ++c)
            if (!std::isfinite(matrix(r, c)))
                throw InputError(ErrorCode::INPUT_INVALID,
                                 "non-finite vertical constitutive value");
    }
}
} // namespace vertical_detail

// Column axis is z. K denotes plane-strain bulk, never the 3D bulk used by Levin.
inline Constitutive mixture_vertical(const Material& matrix, const Material& inclusion, double f) {
    vertical_detail::validate_fraction(f);
    // Preserve legacy endpoint behavior, including ignoring the absent phase.
    if (f == 0 || f == 1)
        return mixture(matrix, inclusion, f);
    auto m = vertical_detail::validate_phase(matrix, "matrix");
    auto i = vertical_detail::validate_phase(inclusion, "inclusion");

    // Work in units of the largest modulus: products and matrix inversion must not
    // overflow/underflow merely because both phases use very large/small E.
    const double elastic_scale = std::max({matrix.E, inclusion.E, m.K, i.K, m.G, i.G});
    m.K /= elastic_scale;
    m.G /= elastic_scale;
    i.K /= elastic_scale;
    i.G /= elastic_scale;
    const double Em = matrix.E / elastic_scale, Ei = inclusion.E / elastic_scale;

    const double v = 1 - f, dn = inclusion.nu - matrix.nu;
    const double den = f / m.K + v / i.K + 1 / m.G;
    // Hashin--Rosen (1964), with the 1965 erratum; Hill (1964).
    const double Ez = f * Ei + v * Em + 4 * f * v * dn * dn / den;
    const double nuzt = f * inclusion.nu + v * matrix.nu + f * v * dn * (1 / m.K - 1 / i.K) / den;
    const double Gzt = m.G * (v * m.G + (1 + f) * i.G) / ((1 + f) * m.G + v * i.G);
    // Matrix-host HS bounds: lower for hard inclusions, upper for soft inclusions.
    // Contrast-multiplied forms also cover equal moduli without reciprocal singularities.
    const double dK = i.K - m.K, dG = i.G - m.G;
    const double Kt = m.K + f * dK * (m.K + m.G) / (m.K + m.G + v * dK);
    const double Gt = m.G + f * dG / (1 + v * dG * (m.K + 2 * m.G) / (2 * m.G * (m.K + m.G)));
    // Transverse isotropy identities (Hashin 1983); reciprocal transverse/axial nu.
    const double factor = 1 + 4 * Kt * nuzt * nuzt / Ez;
    const double Et = 4 * Kt * Gt / (Kt + factor * Gt);
    const double nut = (Kt - factor * Gt) / (Kt + factor * Gt);
    const double nutz = nuzt * Et / Ez;
    const double p[9] = {Et, Et, Ez, nut, nutz, nutz, Gt, Gzt, Gzt};
    for (double value : p)
        if (!std::isfinite(value))
            throw InputError(ErrorCode::INPUT_INVALID, "non-finite vertical engineering constant");
    if (Et <= 0 || Ez <= 0 || Gt <= 0 || Gzt <= 0 || Kt <= 0)
        throw InputError(ErrorCode::INPUT_INVALID, "invalid vertical effective modulus");
    // Match mixture.hpp's engineering shear ordering (xx, yy, zz, yz, xz, xy).
    mfem::DenseMatrix compliance(6);
    compliance = 0.0;
    for (int d = 0; d < 3; ++d)
        compliance(d, d) = 1 / p[d];
    compliance(0, 1) = compliance(1, 0) = -p[3] / p[0];
    compliance(0, 2) = compliance(2, 0) = -p[4] / p[0];
    compliance(1, 2) = compliance(2, 1) = -p[5] / p[1];
    compliance(3, 3) = 1 / p[8];
    compliance(4, 4) = 1 / p[7];
    compliance(5, 5) = 1 / p[6];
    vertical_detail::validate_matrix(compliance);
    Constitutive result;
    mfem::DenseMatrixInverse inverse(compliance);
    inverse.GetInverseMatrix(result.C);
    for (int r = 0; r < 6; ++r)
        for (int c = 0; c < 6; ++c)
            result.C(r, c) *= elastic_scale;
    vertical_detail::validate_matrix(result.C);

    // Levin (1967), anisotropic form of Rosen--Hashin (1970). Contract the inverse
    // of the actual stiffness, scaled before inversion, so C and alpha use the same law.
    for (int r = 0; r < 6; ++r)
        for (int c = 0; c < 6; ++c)
            compliance(r, c) = result.C(r, c) / elastic_scale;
    // DenseMatrixInverse owns its factors, so reuse the existing compliance buffer.
    mfem::DenseMatrixInverse stiffness_inverse(compliance);
    stiffness_inverse.GetInverseMatrix(compliance);
    vertical_detail::validate_matrix(compliance);
    const double rm = 3 * (1 - 2 * matrix.nu) / Em;
    const double ri = 3 * (1 - 2 * inclusion.nu) / Ei;
    const double bulk_scale = std::max(ri, rm);
    if (!std::isfinite(bulk_scale) || bulk_scale <= 0)
        throw InputError(ErrorCode::INPUT_INVALID, "invalid vertical inverse bulk modulus");
    const double bm = rm / bulk_scale, bi = ri / bulk_scale, diff = bi - bm;
    const double meanS = (f * bi + v * bm) / 3;
    const double alpha_scale = std::max(std::abs(matrix.alpha), std::abs(inclusion.alpha));
    const double am = alpha_scale > 0 ? matrix.alpha / alpha_scale : 0;
    const double ai = alpha_scale > 0 ? inclusion.alpha / alpha_scale : 0;
    const double amean = f * ai + v * am;
    for (int d = 0; d < 3; ++d) {
        const double row = compliance(d, 0) / bulk_scale + compliance(d, 1) / bulk_scale +
                           compliance(d, 2) / bulk_scale;
        // Form the dimensionless compliance ratio before applying the CTE contrast.
        // Scaling CTEs also prevents ai-am and the final cancellation from overflowing.
        const double alpha = std::abs(diff) <= vertical_detail::levin_equal_bulk_rel_tol
                                 ? amean
                                 : std::fma(ai - am, 3 * (row - meanS) / diff, amean);
        result.alpha[d] = alpha * alpha_scale;
        if (!std::isfinite(result.alpha[d]))
            throw InputError(ErrorCode::INPUT_INVALID, "non-finite vertical thermal expansion");
    }
    return result;
}

inline void copper_vertical_conductivity(double km, double ki, double f, double* k) {
    vertical_detail::validate_fraction(f);
    // The legacy conductivity law requires both phases even at endpoints (unlike mixture()).
    if (!std::isfinite(km) || km <= 0 || !std::isfinite(ki) || ki <= 0)
        throw InputError(ErrorCode::INPUT_INVALID, "invalid vertical conductivity km/ki");
    if (f == 0 || f == 1) {
        material::copper_laminate_conductivity(km, ki, f, k);
        return;
    }
    // Rayleigh / Maxwell Garnett cylinder law; scale to avoid overflowing ki+km.
    const double scale = std::max(km, ki), m = km / scale, i = ki / scale;
    k[0] = k[1] = km * (((1 + f) * i + (1 - f) * m) / ((1 - f) * i + (1 + f) * m));
    k[2] = f * ki + (1 - f) * km;
}
} // namespace chipcae::solve
