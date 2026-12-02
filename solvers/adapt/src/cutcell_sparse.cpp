#include "chipcae/adapt/cutcell/vem1.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <sstream>

namespace chipcae::adapt::cutcell {
namespace {
// Dispatch to hardware FMA when supported, with identical IEEE results and a
// portable fallback. Avoid one libm call per nonzero on generic x86 builds.
#if defined(__linux__) && defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
__attribute__((target_clones("default", "fma")))
#endif
double accurate_dot(std::span<const double> values,
                    std::span<const std::size_t> columns,
                    std::span<const double> x) {
    double sum = 0;
    long double correction = 0;
    for (std::size_t k = 0; k < values.size(); ++k) {
        const double a = values[k], b = x[columns[k]], product = a * b;
        const double next = sum + product;
        const double addition_error =
            std::abs(sum) >= std::abs(product) ? (sum - next) + product : (product - next) + sum;
        correction += static_cast<long double>(addition_error) + std::fma(a, b, -product);
        sum = next;
    }
    return static_cast<double>(static_cast<long double>(sum) + correction);
}
} // namespace
std::vector<double> CsrMatrix::multiply(std::span<const double> x) const {
    std::vector<double> y(size());
    for (std::size_t i = 0; i < size(); ++i) {
        const auto count = offsets[i + 1] - offsets[i];
        y[i] = accurate_dot(std::span(values).subspan(offsets[i], count),
                            std::span(columns).subspan(offsets[i], count),
                            x);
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
namespace {
// CG search directions use extended-precision row sums. Cancellation-recovered
// products are used for the initial and recomputed TRUE residuals; a failed
// true-residual check restarts CG with that accurately measured residual.
// This reliable-update scheme keeps the acceptance check unchanged without
// paying for error-free products on every Krylov direction.
std::vector<double> direction_product(const CsrMatrix& a, std::span<const double> p) {
    std::vector<double> result(a.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        long double sum = 0;
        for (auto k = a.offsets[i]; k < a.offsets[i + 1]; ++k)
            sum += static_cast<long double>(a.values[k]) * p[a.columns[k]];
        result[i] = static_cast<double>(sum);
    }
    return result;
}
// Diagonally scaled IC(0). A deterministic diagonal shift is used only when
// dropping fill destroys a positive pivot; the original operator is unchanged.
struct IncompleteCholesky {
    std::vector<std::size_t> offsets, columns;
    std::vector<double> factor, diagonal, scaling;
    bool ready{};
    explicit IncompleteCholesky(const CsrMatrix& a, std::span<const double> diag) {
        const auto n = a.size();
        scaling.resize(n);
        for (std::size_t i = 0; i < n; ++i)
            scaling[i] = std::sqrt(diag[i]);
        offsets.push_back(0);
        std::vector<double> original;
        for (std::size_t i = 0; i < n; ++i) {
            for (auto k = a.offsets[i]; k < a.offsets[i + 1]; ++k)
                if (a.columns[k] < i) {
                    columns.push_back(a.columns[k]);
                    original.push_back(a.values[k] / (scaling[i] * scaling[a.columns[k]]));
                }
            offsets.push_back(columns.size());
        }
        diagonal.resize(n);
        for (double shift : {0., .001, .01, .1, 1., 10.}) {
            factor = original;
            bool positive = true;
            for (std::size_t i = 0; i < n && positive; ++i) {
                double pivot = 1 + shift;
                for (auto k = offsets[i]; k < offsets[i + 1]; ++k) {
                    const auto j = columns[k];
                    long double value = original[k];
                    auto l = offsets[i], r = offsets[j];
                    while (l < k && r < offsets[j + 1]) {
                        if (columns[l] < columns[r])
                            ++l;
                        else if (columns[r] < columns[l])
                            ++r;
                        else {
                            value -= static_cast<long double>(factor[l]) * factor[r];
                            ++l;
                            ++r;
                        }
                    }
                    factor[k] = static_cast<double>(value) / diagonal[j];
                    pivot -= factor[k] * factor[k];
                }
                positive = std::isfinite(pivot) && pivot > 1e-12;
                if (positive)
                    diagonal[i] = std::sqrt(pivot);
            }
            if (positive) {
                ready = true;
                break;
            }
        }
    }
    void apply(std::span<const double> rhs, std::vector<double>& z) const {
        const auto n = rhs.size();
        if (!ready) {
            for (std::size_t i = 0; i < n; ++i)
                z[i] = rhs[i] / (scaling[i] * scaling[i]);
            return;
        }
        for (std::size_t i = 0; i < n; ++i) {
            long double value = rhs[i] / scaling[i];
            for (auto k = offsets[i]; k < offsets[i + 1]; ++k)
                value -= static_cast<long double>(factor[k]) * z[columns[k]];
            z[i] = static_cast<double>(value) / diagonal[i];
        }
        for (std::size_t ii = n; ii > 0; --ii) {
            const auto i = ii - 1;
            z[i] /= diagonal[i];
            for (auto k = offsets[i]; k < offsets[i + 1]; ++k)
                z[columns[k]] -= factor[k] * z[i];
        }
        for (std::size_t i = 0; i < n; ++i)
            z[i] /= scaling[i];
    }
};
long double scalar_product(std::span<const double> a, std::span<const double> b) {
    long double sum = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        sum += static_cast<long double>(a[i]) * b[i];
    return sum;
}
// A-orthonormal coarse columns Z implement the balanced SPD preconditioner
// (I-Z Z^T A) B (I-A Z Z^T) + Z Z^T, B=IC(0)^-1. No operator/tolerance change.
struct BalancedPreconditioner {
    IncompleteCholesky local;
    std::vector<std::vector<double>> basis, image;
    std::vector<double> work, coefficients, correction;
    BalancedPreconditioner(const CsrMatrix& a, std::span<const double> diagonal)
        : local(a, diagonal), work(a.size()) {
        for (auto column : a.coarse_modes) {
            const double length = std::sqrt(static_cast<double>(scalar_product(column, column)));
            if (!(length > 0))
                continue;
            for (auto& value : column)
                value /= length;
            auto product = a.multiply(column);
            const long double original = scalar_product(column, product);
            for (unsigned pass = 0; pass < 2; ++pass)
                for (std::size_t j = 0; j < basis.size(); ++j) {
                    const double coefficient =
                        static_cast<double>(scalar_product(basis[j], product));
                    for (std::size_t i = 0; i < column.size(); ++i) {
                        column[i] -= coefficient * basis[j][i];
                        product[i] -= coefficient * image[j][i];
                    }
                }
            const long double energy = scalar_product(column, product);
            // Drop only dependent preconditioning columns; every physical DOF remains.
            if (!(original > 0) ||
                !(energy > 64 * std::numeric_limits<double>::epsilon() * original))
                continue;
            const double scale = std::sqrt(static_cast<double>(energy));
            for (std::size_t i = 0; i < column.size(); ++i) {
                column[i] /= scale;
                product[i] /= scale;
            }
            basis.push_back(std::move(column));
            image.push_back(std::move(product));
        }
        coefficients.resize(basis.size());
        correction.resize(basis.size());
    }
    void apply(std::span<const double> rhs, std::vector<double>& z) {
        if (basis.empty()) {
            local.apply(rhs, z);
            return;
        }
        std::copy(rhs.begin(), rhs.end(), work.begin());
        for (std::size_t j = 0; j < basis.size(); ++j) {
            coefficients[j] = static_cast<double>(scalar_product(basis[j], rhs));
            for (std::size_t i = 0; i < work.size(); ++i)
                work[i] -= image[j][i] * coefficients[j];
        }
        local.apply(work, z);
        for (std::size_t j = 0; j < basis.size(); ++j)
            correction[j] = coefficients[j] - static_cast<double>(scalar_product(image[j], z));
        for (std::size_t j = 0; j < basis.size(); ++j)
            for (std::size_t i = 0; i < z.size(); ++i)
                z[i] += basis[j][i] * correction[j];
    }
};
} // namespace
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
    for (const auto& mode : a.coarse_modes)
        if (mode.size() != n ||
            !std::all_of(mode.begin(), mode.end(), [](double x) { return std::isfinite(x); }))
            return {std::nullopt, "invalid PCG coarse mode"};
    BalancedPreconditioner preconditioner(a, diagonal);
    const bool trace = std::getenv("CHIPCAE_CUTCELL_PCG_TRACE") != nullptr;
    if (trace)
        std::cerr << "pcg start n=" << n << " coarse=" << preconditioner.basis.size() << std::endl;
    const auto inner = [](const auto& x, const auto& y) {
        return std::inner_product(x.begin(), x.end(), y.begin(), 0.);
    };
    std::vector<long double> accumulated(out.x.begin(), out.x.end());
    auto ax = a.multiply(out.x);
    std::vector<double> r(n), z(n), p(n);
    for (std::size_t i = 0; i < n; ++i) {
        r[i] = b[i] - ax[i];
    }
    preconditioner.apply(r, z);
    p = z;
    const double bnorm = std::sqrt(inner(b, b));
    const double scale = bnorm > 0 ? bnorm : 1;
    double rz = inner(r, z);
    const std::size_t maximum = std::max<std::size_t>(500, 10 * n);
    for (std::size_t iteration = 0; iteration <= maximum; ++iteration) {
        out.relative_residual = std::sqrt(inner(r, r)) / scale;
        if (trace && iteration > 0 && iteration % 500 == 0)
            std::cerr << "pcg progress n=" << n << " iteration=" << iteration
                      << " recursive_residual=" << out.relative_residual << std::endl;
        if (out.relative_residual <= tolerance) {
            // Recompute the actual residual; recursive CG residuals can hide loss of orthogonality.
            ax = a.multiply(out.x);
            for (std::size_t i = 0; i < n; ++i)
                r[i] = b[i] - ax[i];
            out.relative_residual = std::sqrt(inner(r, r)) / scale;
            if (out.relative_residual <= 8 * tolerance) {
                out.iterations = iteration;
                if (trace)
                    std::cerr << "pcg done n=" << n << " iterations=" << iteration
                              << " true_residual=" << out.relative_residual << std::endl;
                return {std::move(out), {}};
            }
            for (std::size_t i = 0; i < n; ++i)
                accumulated[i] = out.x[i];
            preconditioner.apply(r, z);
            p = z;
            rz = inner(r, z);
        }
        const auto ap = direction_product(a, p);
        const double pap = inner(p, ap);
        if (!(pap > 0) || !std::isfinite(pap) || !std::isfinite(rz))
            return {std::nullopt, "PCG breakdown (not SPD or nonfinite)"};
        const double alpha = rz / pap;
        for (std::size_t i = 0; i < n; ++i) {
            accumulated[i] += static_cast<long double>(alpha) * p[i];
            out.x[i] = static_cast<double>(accumulated[i]);
            r[i] -= alpha * ap[i];
        }
        preconditioner.apply(r, z);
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
