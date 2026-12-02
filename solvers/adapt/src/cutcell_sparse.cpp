#include "chipcae/adapt/cutcell/vem1.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <numeric>
#include <sstream>

namespace chipcae::adapt::cutcell {
std::vector<double> CsrMatrix::multiply(std::span<const double> x) const {
    std::vector<double> y(size());
    for (std::size_t i = 0; i < size(); ++i) {
        long double sum = 0;
        for (auto k = offsets[i]; k < offsets[i + 1]; ++k)
            sum += static_cast<long double>(values[k]) * x[columns[k]];
        y[i] = static_cast<double>(sum);
    }
    return y;
}
CsrMatrix compress(std::size_t n, std::vector<Triplet> entries) {
    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
        return a.row < b.row || (a.row == b.row && a.column < b.column);
    });
    CsrMatrix m;
    m.offsets.resize(n + 1);
    for (const auto& e : entries) {
        if (e.row >= n || e.column >= n)
            continue;
        if (!m.columns.empty() && m.offsets[e.row + 1] > 0 && m.columns.back() == e.column)
            m.values.back() += e.value;
        else {
            m.columns.push_back(e.column);
            m.values.push_back(e.value);
            ++m.offsets[e.row + 1];
        }
    }
    for (std::size_t i = 1; i <= n; ++i)
        m.offsets[i] += m.offsets[i - 1];
    return m;
}
Result<LinearSolve> pcg(const CsrMatrix& a,
                        std::span<const double> b,
                        std::span<const double> initial,
                        double tolerance) {
    const auto n = a.size();
    if (b.size() != n || (!initial.empty() && initial.size() != n) || !(tolerance > 0) ||
        !std::isfinite(tolerance))
        return {std::nullopt, "invalid PCG dimensions/tolerance"};
    LinearSolve out;
    out.x.assign(n, 0);
    if (!initial.empty())
        std::copy(initial.begin(), initial.end(), out.x.begin());
    if (!n)
        return {out, {}};
    std::vector<double> diagonal(n);
    for (std::size_t i = 0; i < n; ++i)
        for (auto k = a.offsets[i]; k < a.offsets[i + 1]; ++k)
            if (a.columns[k] == i)
                diagonal[i] = a.values[k];
    for (double d : diagonal)
        if (!(d > 0) || !std::isfinite(d))
            return {std::nullopt, "PCG requires positive finite diagonal"};
    const auto inner = [](const auto& x, const auto& y) {
        return std::inner_product(x.begin(), x.end(), y.begin(), 0.);
    };
    auto ax = a.multiply(out.x);
    std::vector<double> r(n), z(n), p(n);
    for (std::size_t i = 0; i < n; ++i) {
        r[i] = b[i] - ax[i];
        z[i] = r[i] / diagonal[i];
    }
    p = z;
    const double bnorm = std::sqrt(inner(b, b));
    const double scale = bnorm > 0 ? bnorm : 1;
    double rz = inner(r, z);
    const std::size_t maximum = std::max<std::size_t>(500, 10 * n);
    for (std::size_t iteration = 0; iteration <= maximum; ++iteration) {
        out.relative_residual = std::sqrt(inner(r, r)) / scale;
        if (out.relative_residual <= tolerance) {
            // Recompute the actual residual; recursive CG residuals can hide loss of orthogonality.
            ax = a.multiply(out.x);
            for (std::size_t i = 0; i < n; ++i)
                r[i] = b[i] - ax[i];
            out.relative_residual = std::sqrt(inner(r, r)) / scale;
            if (out.relative_residual <= 8 * tolerance) {
                out.iterations = iteration;
                return {std::move(out), {}};
            }
            for (std::size_t i = 0; i < n; ++i)
                z[i] = r[i] / diagonal[i];
            p = z;
            rz = inner(r, z);
        }
        const auto ap = a.multiply(p);
        const double pap = inner(p, ap);
        if (!(pap > 0) || !std::isfinite(pap) || !std::isfinite(rz))
            return {std::nullopt, "PCG breakdown (not SPD or nonfinite)"};
        const double alpha = rz / pap;
        for (std::size_t i = 0; i < n; ++i) {
            out.x[i] += alpha * p[i];
            r[i] -= alpha * ap[i];
            z[i] = r[i] / diagonal[i];
        }
        const double next = inner(r, z), beta = next / rz;
        for (std::size_t i = 0; i < n; ++i)
            p[i] = z[i] + beta * p[i];
        rz = next;
    }
    ax = a.multiply(out.x);
    for (std::size_t i = 0; i < n; ++i)
        r[i] = b[i] - ax[i];
    std::ostringstream reason;
    reason << std::setprecision(17) << "PCG iteration budget exhausted: n=" << n
           << " iterations=" << maximum
           << " true_relative_residual=" << std::sqrt(inner(r, r)) / scale << " rhs_norm=" << bnorm;
    return {std::nullopt, reason.str()};
}
} // namespace chipcae::adapt::cutcell
