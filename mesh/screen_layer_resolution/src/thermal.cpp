#include "operator.hpp"

#include <algorithm>
#include <numeric>
namespace chipcae::mesh::screen_layer_resolution::v1 {
Expected<Solution> solve_candidate(const Mesh& m, const Interfaces& f, const ThermalInput& t) {
    try {
        const auto op = detail::assemble(m, f, t);
        const auto n = m.cells;
        std::vector<long double> diag(n), rhs(n), x(n), r(n), p(n), z(n), ap(n);
        for (const auto& e : op.edges) {
            diag[e.a] += e.g;
            diag[e.b] += e.g;
        }
        for (const auto& b : op.boundaries) {
            diag[b.cell] += b.g;
            rhs[b.cell] += static_cast<long double>(b.g) * (b.t - t.bottom_K);
        }
        for (std::size_t c = 0; c < n; ++c) {
            if (!t.source_W.empty())
                rhs[c] += t.source_W[c];
            if (diag[c] <= 0)
                return Error{"thermal", "unanchored cell"};
            r[c] = rhs[c];
            z[c] = r[c] / diag[c];
            p[c] = z[c];
        }
        auto dot = [](const auto& a, const auto& b) {
            return std::inner_product(a.begin(), a.end(), b.begin(), 0.L);
        };
        auto multiply = [&](const auto& v, auto& out) {
            std::fill(out.begin(), out.end(), 0.L);
            for (const auto& e : op.edges) {
                auto q = e.g * (v[e.a] - v[e.b]);
                out[e.a] += q;
                out[e.b] -= q;
            }
            for (const auto& b : op.boundaries)
                out[b.cell] += b.g * v[b.cell];
        };
        long double rz = dot(r, z);
        bool converged = false;
        for (std::size_t it = 0; it < 10000; ++it) {
            if (dot(r, r) < 1e-28L) {
                converged = true;
                break;
            }
            multiply(p, ap);
            auto denom = dot(p, ap);
            if (denom <= 0)
                return Error{"thermal", "nonpositive operator"};
            auto alpha = rz / denom;
            for (std::size_t c = 0; c < n; ++c) {
                x[c] += alpha * p[c];
                r[c] -= alpha * ap[c];
                z[c] = r[c] / diag[c];
            }
            auto next = dot(r, z);
            auto beta = next / rz;
            for (std::size_t c = 0; c < n; ++c)
                p[c] = z[c] + beta * p[c];
            rz = next;
        }
        if (!converged)
            return Error{"thermal", "iteration limit"};
        Solution s;
        s.temperature_K.resize(n);
        for (std::size_t c = 0; c < n; ++c)
            s.temperature_K[c] = Temperature{t.bottom_K, static_cast<double>(x[c])};
        s.powers = detail::recover(f, op, s.temperature_K);
        return s;
    } catch (const std::exception& e) {
        return Error{"thermal", e.what()};
    }
}
} // namespace chipcae::mesh::screen_layer_resolution::v1
