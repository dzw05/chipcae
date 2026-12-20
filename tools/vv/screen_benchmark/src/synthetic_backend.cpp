// SPDX-License-Identifier: Apache-2.0
#include "screen_benchmark/backend.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <sys/resource.h>

namespace screen_benchmark::v1 {
namespace {
using Clock = std::chrono::steady_clock;
double seconds(Clock::time_point begin) {
    return std::chrono::duration<double>(Clock::now() - begin).count();
}
struct Edge {
    std::size_t a, b;
    double g;
};
class Synthetic final : public Backend {
    std::vector<Edge> edges_;
    std::vector<std::size_t> offsets_, columns_;
    std::vector<double> coefficients_, boundary_;
    Evidence evidence_;
    Clock::time_point start_;

    template <typename F>
    static void faces(const Case& c, F visit) {
        const auto [nx, ny, nz] = c.shape;
        const auto n = nx * ny * nz;
        const std::array<double, 3> widths{1. / static_cast<double>(nx),
                                           1. / static_cast<double>(ny),
                                           1. / static_cast<double>(nz)};
        for (std::size_t u = 0; u < n; ++u) {
            const auto k = u % nz;
            const auto i = (u / nz) % nx;
            const auto j = u / (nz * nx);
            if (i + 1 < nx)
                visit(u, u + nz, c.conductivity[0] * widths[1] * widths[2] / widths[0]);
            if (j + 1 < ny)
                visit(u, u + nx * nz, c.conductivity[1] * widths[0] * widths[2] / widths[1]);
            if (k + 1 < nz)
                visit(u, u + 1, c.conductivity[2] * widths[0] * widths[1] / widths[2]);
        }
    }
    void product(const Context& c, std::span<const double> x, std::span<double> y) const {
        const auto n = x.size();
        std::fill(y.begin(), y.end(), 0.);
        if (c.selection.op == Operator::csr) {
            for (std::size_t u = 0; u < n; ++u)
                for (auto p = offsets_[u]; p < offsets_[u + 1]; ++p)
                    y[u] += coefficients_[p] * x[columns_[p]];
            return;
        }
        for (std::size_t u = 0; u < n; ++u)
            y[u] = boundary_[u] * x[u];
        const auto face = [&](std::size_t a, std::size_t b, double g) {
            const auto flux = g * (x[a] - x[b]);
            y[a] += flux;
            y[b] -= flux;
        };
        if (c.selection.op == Operator::matrix_free)
            faces(c.input, face);
        else
            for (const auto& e : edges_)
                face(e.a, e.b, e.g);
    }
    static long double dot(std::span<const double> a, std::span<const double> b) {
        long double sum = 0;
        for (std::size_t i = 0; i < a.size(); ++i)
            sum += static_cast<long double>(a[i]) * b[i];
        return sum;
    }

public:
    std::string_view capabilities() const override {
        return "synthetic-cpu-tpfa/1; scalar,diag3; global_structured; jacobi; max=100000";
    }
    Context prepare(const Case& input, const Selection& selection) override {
        start_ = Clock::now();
        evidence_ = {};
        std::size_t n = 1;
        for (auto s : input.shape) {
            if (s == 0 || s > 100000 / n)
                throw std::invalid_argument("shape exceeds independent benchmark limit");
            n *= s;
        }
        if (selection.pc != "jacobi" || input.top_h <= 0 || !std::isfinite(input.top_h))
            throw std::invalid_argument("unsupported controls");
        for (auto k : input.conductivity)
            if (k <= 0 || !std::isfinite(k))
                throw std::invalid_argument("conductivity");
        Context c{input,
                  selection,
                  std::vector<double>(n),
                  std::vector<double>(n),
                  std::vector<double>(n)};
        edges_.clear();
        offsets_.clear();
        columns_.clear();
        coefficients_.clear();
        boundary_.assign(n, 0.);
        const auto [nx, ny, nz] = input.shape;
        const auto area = 1. / static_cast<double>(nx * ny);
        const auto dz = 1. / static_cast<double>(nz);
        for (std::size_t u = 0; u < n; ++u) {
            if (u % nz == 0)
                boundary_[u] += 2 * input.conductivity[2] * area / dz;
            if (u % nz == nz - 1) {
                boundary_[u] += area / (dz / (2 * input.conductivity[2]) + 1 / input.top_h);
                c.rhs[u] = input.top_power_W * area;
            }
            c.diagonal[u] = boundary_[u];
        }
        faces(input, [&](std::size_t a, std::size_t b, double g) {
            c.diagonal[a] += g;
            c.diagonal[b] += g;
            if (selection.op != Operator::matrix_free)
                edges_.push_back({a, b, g});
        });
        if (selection.op == Operator::csr) {
            std::vector<std::vector<std::pair<std::size_t, double>>> rows(n);
            for (std::size_t u = 0; u < n; ++u)
                rows[u].emplace_back(u, c.diagonal[u]);
            for (const auto& e : edges_) {
                rows[e.a].emplace_back(e.b, -e.g);
                rows[e.b].emplace_back(e.a, -e.g);
            }
            offsets_.push_back(0);
            for (auto& row : rows) {
                std::sort(row.begin(), row.end());
                for (auto [col, value] : row) {
                    columns_.push_back(col);
                    coefficients_.push_back(value);
                }
                offsets_.push_back(columns_.size());
            }
            edges_.clear();
            edges_.shrink_to_fit();
        }
        evidence_.setup_s = seconds(start_);
        return c;
    }
    void execute(Context& c, std::span<const double> rhs, std::span<double> x) override {
        if (evidence_.native_calls != 0 || rhs.size() != c.rhs.size() || x.size() != rhs.size())
            throw std::invalid_argument("call budget or array shape");
        ++evidence_.native_calls;
        const auto begin = Clock::now();
        const auto n = rhs.size();
        std::fill(x.begin(), x.end(), 0.);
        std::vector<double> r(rhs.begin(), rhs.end()), z(n), p(n), ap(n);
        const auto norm = dot(rhs, rhs);
        for (std::size_t i = 0; i < n; ++i)
            z[i] = p[i] = r[i] / c.diagonal[i];
        auto rz = dot(r, z);
        if (norm > 0) {
            for (std::size_t iteration = 0; iteration < 4000; ++iteration) {
                product(c, p, ap);
                const auto alpha = static_cast<double>(rz / dot(p, ap));
                for (std::size_t i = 0; i < n; ++i) {
                    x[i] += alpha * p[i];
                    r[i] -= alpha * ap[i];
                }
                evidence_.iterations = iteration + 1;
                if (dot(r, r) <= norm * 1e-26L)
                    break;
                for (std::size_t i = 0; i < n; ++i)
                    z[i] = r[i] / c.diagonal[i];
                const auto next = dot(r, z);
                const auto beta = static_cast<double>(next / rz);
                for (std::size_t i = 0; i < n; ++i)
                    p[i] = z[i] + beta * p[i];
                rz = next;
            }
        }
        evidence_.solve_s = seconds(begin);
        const auto recovery = Clock::now();
        product(c, x, ap);
        for (std::size_t i = 0; i < n; ++i)
            r[i] = ap[i] - rhs[i];
        evidence_.relative_residual =
            norm == 0 ? 0 : std::sqrt(static_cast<double>(dot(r, r) / norm));
        // Independent face audit, not an operator residual used as conservation evidence.
        std::fill(ap.begin(), ap.end(), 0.);
        faces(c.input, [&](std::size_t a, std::size_t b, double g) {
            const auto f = g * (x[a] - x[b]);
            ap[a] += f;
            ap[b] -= f;
        });
        long double total = 0;
        const auto ref = column_reference(c.input);
        for (std::size_t u = 0; u < n; ++u) {
            const auto out = boundary_[u] * x[u];
            total += static_cast<long double>(out) - rhs[u];
            evidence_.max_cell_W = std::max(evidence_.max_cell_W, std::abs(ap[u] + out - rhs[u]));
            evidence_.max_reference_error_K =
                std::max(evidence_.max_reference_error_K,
                         static_cast<double>(
                             std::abs(static_cast<long double>(x[u]) - ref[u % c.input.shape[2]])));
        }
        evidence_.global_W = static_cast<double>(total);
        evidence_.recovery_s = seconds(recovery);
        evidence_.wall_s = seconds(start_);
        rusage usage{};
        if (getrusage(RUSAGE_SELF, &usage) != 0)
            throw std::runtime_error("RSS measurement failed");
        evidence_.lifetime_rss_bytes = static_cast<std::size_t>(usage.ru_maxrss) * 1024;
        evidence_.exchange_bytes = (rhs.size() + x.size()) * sizeof(double);
    }
    Evidence collect_evidence() const override { return evidence_; }
};
} // namespace
} // namespace screen_benchmark::v1

int main() {
    using namespace screen_benchmark::v1;
    std::cout << std::setprecision(17) << "[";
    bool first = true;
    for (const auto shape :
         {std::array<std::size_t, 3>{10, 10, 50}, {25, 20, 100}, {40, 25, 100}}) {
        for (auto op : {Operator::csr, Operator::shared_face, Operator::matrix_free}) {
            Synthetic backend;
            auto context = backend.prepare(Case{shape}, Selection{op});
            backend.execute(context, context.rhs, context.field);
            const auto e = backend.collect_evidence();
            if (!first)
                std::cout << ',';
            first = false;
            std::cout << "{\"cells\":" << context.field.size()
                      << ",\"operator\":" << static_cast<int>(op)
                      << ",\"native_calls\":" << e.native_calls
                      << ",\"iterations\":" << e.iterations
                      << ",\"relative_residual\":" << e.relative_residual
                      << ",\"max_cell_W\":" << e.max_cell_W << ",\"global_W\":" << e.global_W
                      << ",\"max_reference_error_K\":" << e.max_reference_error_K
                      << ",\"wall_s\":" << e.wall_s << ",\"setup_s\":" << e.setup_s
                      << ",\"solve_s\":" << e.solve_s << ",\"recovery_s\":" << e.recovery_s
                      << ",\"lifetime_rss_bytes\":" << e.lifetime_rss_bytes
                      << ",\"exchange_bytes\":" << e.exchange_bytes << '}';
        }
    }
    std::cout << "]\n";
}
