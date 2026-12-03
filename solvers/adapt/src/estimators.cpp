#include "chipcae/adapt/estimators.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <numeric>
#include <sstream>
#include <stdexcept>

namespace chipcae::adapt {
namespace {
template <class T>
Result<T> fail(const char* message) {
    return {std::nullopt, message};
}
bool finite(std::span<const double> v) {
    return std::all_of(v.begin(), v.end(), [](double x) { return std::isfinite(x); });
}
bool valid(const Matrix& a) {
    return a.rows > 0 && a.cols > 0 && a.rows <= a.entries.max_size() / a.cols &&
           a.entries.size() == a.rows * a.cols && finite(a.entries);
}
bool nonnegative(std::optional<double> x) {
    return x && std::isfinite(*x) && *x >= 0.0;
}
long double dot(std::span<const double> a, std::span<const double> b) {
    long double sum = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        sum += static_cast<long double>(a[i]) * b[i];
    return sum;
}
std::vector<double> multiply(const Matrix& a, std::span<const double> x) {
    std::vector<double> y(a.rows);
    for (std::size_t i = 0; i < a.rows; ++i) {
        long double sum = 0;
        for (std::size_t j = 0; j < a.cols; ++j)
            sum += static_cast<long double>(a(i, j)) * x[j];
        y[i] = static_cast<double>(sum);
    }
    return y;
}
// Scaled Cholesky, long-double accumulation. No absolute pivot floor: singular
// or non-positive pivots fail; all accepted matrices retain their physical scale.
struct Cholesky {
    std::size_t n{};
    std::vector<long double> l, scale;
    std::vector<double> solve(std::span<const double> rhs) const {
        std::vector<long double> x(n);
        for (std::size_t i = 0; i < n; ++i) {
            x[i] = rhs[i] / scale[i];
            for (std::size_t j = 0; j < i; ++j)
                x[i] -= l[i * n + j] * x[j];
            x[i] /= l[i * n + i];
        }
        for (std::size_t i = n; i-- > 0;) {
            for (std::size_t j = i + 1; j < n; ++j)
                x[i] -= l[j * n + i] * x[j];
            x[i] /= l[i * n + i];
        }
        std::vector<double> out(n);
        for (std::size_t i = 0; i < n; ++i)
            out[i] = static_cast<double>(x[i] / scale[i]);
        return out;
    }
};
Result<Cholesky> factor(const Matrix& a) {
    if (!valid(a) || a.rows != a.cols)
        return fail<Cholesky>("metric must be a finite square matrix");
    const std::size_t n = a.rows;
    Cholesky f{n, std::vector<long double>(n * n), std::vector<long double>(n)};
    const double symmetry_roundoff =
        std::numeric_limits<double>::epsilon() * static_cast<double>(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (!(a(i, i) > 0.0))
            return fail<Cholesky>("non-positive metric diagonal");
        f.scale[i] = std::sqrt(static_cast<long double>(a(i, i)));
    }
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j <= i; ++j) {
            const long double unit = f.scale[i] * f.scale[j];
            if (std::abs(static_cast<long double>(a(i, j)) - a(j, i)) > symmetry_roundoff * unit)
                return fail<Cholesky>("nonsymmetric metric");
            long double entry = static_cast<long double>(a(i, j)) / unit;
            for (std::size_t k = 0; k < j; ++k)
                entry -= f.l[i * n + k] * f.l[j * n + k];
            if (i == j) {
                if (!(entry > 0) || !std::isfinite(entry))
                    return fail<Cholesky>("singular or indefinite metric/constraint system");
                f.l[i * n + j] = std::sqrt(entry);
            } else {
                f.l[i * n + j] = entry / f.l[j * n + j];
            }
        }
    }
    return {std::move(f), {}};
}
Result<Reconstruction> reconstruct(const EquilibrationSystem& s, Field field) {
    if (!valid(s.metric) || !valid(s.constraints) || s.metric.rows != s.metric.cols ||
        s.constraints.cols != s.metric.rows || s.discrete.size() != s.metric.rows ||
        s.loads.size() != s.constraints.rows || s.constraints.rows > s.constraints.cols ||
        !finite(s.discrete) || !finite(s.loads) || !nonnegative(s.relative_equilibrium_tolerance) ||
        !(*s.relative_equilibrium_tolerance > 0.0) || !(*s.relative_equilibrium_tolerance < 1.0) ||
        !std::isfinite(s.data_oscillation_bound) || s.data_oscillation_bound < 0.0)
        return fail<Reconstruction>("invalid or incomplete equilibration input");
    const auto m = factor(s.metric);
    if (!m)
        return {std::nullopt, m.error};
    const std::size_t n = s.metric.rows, r = s.constraints.rows;
    Matrix lifts(n, r);
    for (std::size_t j = 0; j < r; ++j) {
        std::vector<double> row(n);
        for (std::size_t i = 0; i < n; ++i)
            row[i] = s.constraints(j, i);
        const auto v = m.value->solve(row);
        for (std::size_t i = 0; i < n; ++i)
            lifts(i, j) = v[i];
    }
    Matrix schur(r, r);
    for (std::size_t i = 0; i < r; ++i) {
        for (std::size_t j = 0; j <= i; ++j) {
            long double value = 0;
            for (std::size_t k = 0; k < n; ++k)
                value += static_cast<long double>(s.constraints(i, k)) * lifts(k, j);
            schur(i, j) = schur(j, i) = static_cast<double>(value);
        }
    }
    const auto b = factor(schur);
    if (!b)
        return {std::nullopt, b.error};
    auto residual = multiply(s.constraints, s.discrete);
    for (std::size_t j = 0; j < r; ++j)
        residual[j] = s.loads[j] - residual[j];
    const auto multiplier = b.value->solve(residual);
    auto correction = multiply(lifts, multiplier);
    auto coefficients = s.discrete;
    for (std::size_t i = 0; i < n; ++i)
        coefficients[i] += correction[i];
    if (!finite(coefficients) || !finite(correction))
        return fail<Reconstruction>("nonfinite reconstruction");
    const auto equilibrated = multiply(s.constraints, coefficients);
    if (!finite(equilibrated))
        return fail<Reconstruction>("nonfinite equilibrium evaluation");
    double coefficient_norm = 0.0;
    for (const double value : coefficients)
        coefficient_norm = std::max(coefficient_norm, std::abs(value));
    double relative_residual = 0.0;
    std::size_t worst_row = 0;
    for (std::size_t i = 0; i < r; ++i) {
        long double scale = std::abs(s.loads[i]);
        // Rowwise normwise backward error: a zero physical coefficient must
        // not turn roundoff in a homogeneous equation into relative error one.
        // No absolute floor; the denominator scales with the field and row.
        for (std::size_t j = 0; j < n; ++j)
            scale += std::abs(static_cast<long double>(s.constraints(i, j))) * coefficient_norm;
        if (!std::isfinite(scale))
            return fail<Reconstruction>("nonfinite equilibrium scale");
        const double error = std::abs(equilibrated[i] - s.loads[i]);
        if (scale > 0) {
            const double normalized = static_cast<double>(error / scale);
            if (normalized > relative_residual) {
                relative_residual = normalized;
                worst_row = i;
            }
        } else if (error > 0.0)
            return fail<Reconstruction>("zero-scale equilibrium failure");
    }
    if (relative_residual > *s.relative_equilibrium_tolerance) {
        std::ostringstream message;
        message << std::setprecision(17) << "equilibrium residual row=" << worst_row
                << " normalized=" << relative_residual
                << " absolute=" << std::abs(equilibrated[worst_row] - s.loads[worst_row])
                << " load=" << s.loads[worst_row];
        return {std::nullopt, message.str()};
    }
    const long double energy2 = dot(correction, multiply(s.metric, correction));
    if (!(energy2 >= 0) || !std::isfinite(energy2))
        return fail<Reconstruction>("invalid complementary energy");
    if (!std::isfinite(static_cast<double>(std::sqrt(energy2))))
        return fail<Reconstruction>("complementary energy exceeds representable range");
    return {Reconstruction{field,
                           std::move(coefficients),
                           std::move(correction),
                           static_cast<double>(std::sqrt(energy2)),
                           relative_residual,
                           s.data_oscillation_bound},
            {}};
}
} // namespace

Matrix::Matrix(std::size_t row_count, std::size_t column_count)
    : rows(row_count), cols(column_count) {
    if (cols > 0 && rows > entries.max_size() / cols)
        throw std::length_error("adaptive dense patch matrix exceeds addressable storage");
    entries.resize(rows * cols);
}
double& Matrix::operator()(std::size_t i, std::size_t j) {
    return entries.at(i * cols + j);
}
double Matrix::operator()(std::size_t i, std::size_t j) const {
    return entries.at(i * cols + j);
}

Result<std::vector<std::size_t>> doerfler(std::span<const double> indicators, double theta) {
    if (!std::isfinite(theta) || !(theta > 0.0) || theta > 1.0 || !finite(indicators) ||
        std::any_of(indicators.begin(), indicators.end(), [](double x) { return x < 0.0; }))
        return fail<std::vector<std::size_t>>("invalid Dorfler fraction or squared indicator");
    std::vector<std::size_t> indices(indicators.size());
    std::iota(indices.begin(), indices.end(), std::size_t{0});
    std::stable_sort(indices.begin(), indices.end(), [&](std::size_t a, std::size_t b) {
        return indicators[a] > indicators[b];
    });
    const long double total = std::accumulate(indicators.begin(), indicators.end(), 0.0L);
    const long double target = theta * total;
    long double selected = 0;
    std::size_t count = 0;
    // theta=1 selects every positive contribution even if a tiny term was lost
    // to summation. Zero indicators never force gratuitous refinement.
    for (const auto i : indices) {
        if (!(indicators[i] > 0.0) || (theta < 1.0 && selected >= target))
            break;
        selected += indicators[i];
        ++count;
    }
    indices.resize(count);
    return {std::move(indices), {}};
}
Result<Reconstruction> equilibrated_heat(const EquilibrationSystem& s) {
    return reconstruct(s, Field::HeatFlux);
}
Result<Reconstruction> equilibrated_stress(const EquilibrationSystem& s) {
    return reconstruct(s, Field::SymmetricStress);
}
Result<GoalEstimate> equilibrated_goal(const EquilibrationSystem& s,
                                       const Reconstruction& r,
                                       std::span<const double> weights,
                                       std::optional<double> dual_error,
                                       double offset,
                                       std::optional<double> remainder) {
    if (!valid(s.metric) || weights.size() != s.metric.rows ||
        r.correction.size() != weights.size() || !finite(weights) || !finite(r.correction) ||
        !std::isfinite(offset) || !nonnegative(dual_error) || !nonnegative(remainder) ||
        !std::isfinite(r.energy_bound) || r.energy_bound < 0.0 ||
        !std::isfinite(r.data_oscillation_bound) || r.data_oscillation_bound < 0.0)
        return fail<GoalEstimate>("invalid or missing certified goal bound");
    const auto m = factor(s.metric);
    if (!m)
        return {std::nullopt, m.error};
    const auto representer = m.value->solve(weights);
    const long double dual2 = dot(weights, representer);
    if (!(dual2 >= 0) || !std::isfinite(dual2))
        return fail<GoalEstimate>("invalid dual norm");
    const long double eta =
        std::abs(dot(r.correction, weights) + offset) + r.energy_bound * *dual_error +
        r.data_oscillation_bound * (std::sqrt(dual2) + *dual_error) + *remainder;
    GoalEstimate out{static_cast<double>(eta), {}};
    if (!std::isfinite(out.eta))
        return fail<GoalEstimate>("nonfinite goal estimate");
    for (std::size_t i = 0; i < weights.size(); ++i) {
        const double contribution = r.correction[i] * weights[i];
        out.indicators.push_back(contribution * contribution);
    }
    if (!finite(out.indicators))
        return fail<GoalEstimate>("nonfinite goal indicator");
    return {std::move(out), {}};
}
Result<GoalEstimate> dwr(std::span<const double> residual,
                         std::span<const double> adjoint,
                         double offset,
                         std::optional<double> remainder) {
    if (residual.empty() || residual.size() != adjoint.size() || !finite(residual) ||
        !finite(adjoint) || !std::isfinite(offset) || !nonnegative(remainder))
        return fail<GoalEstimate>("invalid or incomplete DWR residual/adjoint data");
    GoalEstimate out{static_cast<double>(std::abs(dot(residual, adjoint) + offset) + *remainder),
                     {}};
    for (std::size_t i = 0; i < residual.size(); ++i) {
        const double contribution = residual[i] * adjoint[i];
        out.indicators.push_back(contribution * contribution);
    }
    if (!std::isfinite(out.eta) || !finite(out.indicators))
        return fail<GoalEstimate>("nonfinite DWR estimate");
    return {std::move(out), {}};
}
} // namespace chipcae::adapt
