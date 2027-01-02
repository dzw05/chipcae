#include "operator.hpp"

#include <Kokkos_Core.hpp>
namespace chipcae::mesh::screen_layer_resolution::v1 {
Expected<Solution> solve_candidate(const Mesh& m, const Interfaces& f, const ThermalInput& t) {
    if (!Kokkos::is_initialized())
        return Error{"thermal", "Kokkos runtime not initialized"};
    try {
        const auto op = detail::assemble(m, f, t);
        const auto n = m.cells;
        using Vector = Kokkos::View<long double*>;
        using Index = Kokkos::View<std::size_t*>;
        // CSR includes symmetric negative off-diagonals; the diagonal is separate.
        std::vector<std::vector<std::pair<std::size_t, double>>> rows(n);
        std::vector<long double> diagonal(n), rhs(n);
        for (const auto& e : op.edges) {
            diagonal[e.a] += e.g;
            diagonal[e.b] += e.g;
            rows[e.a].push_back({e.b, -e.g});
            rows[e.b].push_back({e.a, -e.g});
        }
        for (const auto& b : op.boundaries) {
            diagonal[b.cell] += b.g;
            rhs[b.cell] += static_cast<long double>(b.g) * (b.t - t.bottom_K);
        }
        std::size_t nnz = 0;
        for (std::size_t c = 0; c < n; ++c) {
            if (!t.source_W.empty())
                rhs[c] += t.source_W[c];
            if (diagonal[c] <= 0)
                return Error{"thermal", "unanchored cell"};
            nnz += rows[c].size();
        }
        Index offsets("offsets", n + 1), columns("columns", nnz);
        Vector values("values", nnz), diag("diag", n), x("rise", n), r("residual", n),
            p("direction", n), z("preconditioned", n), ap("product", n);
        auto oh = Kokkos::create_mirror_view(offsets);
        auto ch = Kokkos::create_mirror_view(columns);
        auto vh = Kokkos::create_mirror_view(values);
        auto dh = Kokkos::create_mirror_view(diag);
        auto rh = Kokkos::create_mirror_view(r);
        std::size_t cursor = 0;
        for (std::size_t c = 0; c < n; ++c) {
            oh(c) = cursor;
            dh(c) = diagonal[c];
            rh(c) = rhs[c];
            for (const auto& [col, v] : rows[c]) {
                ch(cursor) = col;
                vh(cursor) = v;
                ++cursor;
            }
        }
        oh(n) = cursor;
        Kokkos::deep_copy(offsets, oh);
        Kokkos::deep_copy(columns, ch);
        Kokkos::deep_copy(values, vh);
        Kokkos::deep_copy(diag, dh);
        Kokkos::deep_copy(r, rh);
        const Kokkos::RangePolicy<Kokkos::IndexType<std::size_t>> range(0, n);
        Kokkos::parallel_for(
            "initialize PCG", range, KOKKOS_LAMBDA(std::size_t c) {
                z(c) = r(c) / diag(c);
                p(c) = z(c);
            });
        auto dot = [&](Vector a, Vector b) {
            long double result = 0;
            Kokkos::parallel_reduce(
                "PCG dot",
                range,
                KOKKOS_LAMBDA(std::size_t c, long double& sum) { sum += a(c) * b(c); },
                result);
            return result;
        };
        long double rz = dot(r, z);
        const long double residual_scale = dot(r, r);
        bool converged = false;
        for (std::size_t it = 0; it < 10000; ++it) {
            if (dot(r, r) <= residual_scale * 1e-28L) {
                converged = true;
                break;
            }
            Kokkos::parallel_for(
                "CSR matvec", range, KOKKOS_LAMBDA(std::size_t c) {
                    long double value = diag(c) * p(c);
                    for (auto j = offsets(c); j < offsets(c + 1); ++j)
                        value += values(j) * p(columns(j));
                    ap(c) = value;
                });
            auto denominator = dot(p, ap);
            if (denominator <= 0)
                return Error{"thermal", "nonpositive operator"};
            auto alpha = rz / denominator;
            Kokkos::parallel_for(
                "PCG update", range, KOKKOS_LAMBDA(std::size_t c) {
                    x(c) += alpha * p(c);
                    r(c) -= alpha * ap(c);
                    z(c) = r(c) / diag(c);
                });
            auto next = dot(r, z);
            auto beta = next / rz;
            Kokkos::parallel_for(
                "PCG direction", range, KOKKOS_LAMBDA(std::size_t c) {
                    p(c) = z(c) + beta * p(c);
                });
            rz = next;
        }
        if (!converged)
            return Error{"thermal", "iteration limit"};
        auto result = Kokkos::create_mirror_view_and_copy(Kokkos::HostSpace{}, x);
        Solution s;
        s.temperature_K.resize(n);
        for (std::size_t c = 0; c < n; ++c) {
            const double rise = static_cast<double>(result(c));
            const double sum = t.bottom_K + rise;
            const double part = sum - t.bottom_K;
            const double residual = (t.bottom_K - (sum - part)) + (rise - part);
            s.temperature_K[c] = Temperature{sum, residual};
        }
        s.lateral_face_K.resize(n);
        for (std::size_t c = 0; c < n; ++c)
            s.lateral_face_K[c].fill(s.temperature_K[c]);
        s.powers = detail::recover(f, op, s.temperature_K);
        return s;
    } catch (const std::exception& e) {
        return Error{"thermal", e.what()};
    }
}
} // namespace chipcae::mesh::screen_layer_resolution::v1
