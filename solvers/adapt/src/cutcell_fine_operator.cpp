#include "cutcell_fine_operator.hpp"

#include "cutcell_apply_profile.hpp"
#include "cutcell_memory_ledger.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace cutcell_memory = chipcae::adapt::cutcell::detail;
namespace chipcae::adapt::cutcell::k2::detail {
namespace {
constexpr auto absent = std::numeric_limits<std::size_t>::max();
struct PackedOwner {
    std::shared_ptr<AmgSpace> space;
    std::shared_ptr<PackedData> data;
    void operator()(AmgSpace*) const {} // space owns the pointee
};
Matrix product(const Matrix& a, const Matrix& b) {
    Matrix c(a.rows, b.cols);
    for (std::size_t i = 0; i < a.rows; ++i)
        for (std::size_t j = 0; j < b.cols; ++j) {
            long double s = 0;
            for (std::size_t k = 0; k < a.cols; ++k)
                s += static_cast<long double>(a(i, k)) * b(k, j);
            c(i, j) = static_cast<double>(s);
        }
    return c;
}
void validate(const System& s, const PackedData& data) {
    if (s.components != 3 || s.cells.empty() || data.cells.size() != s.cells.size())
        throw std::runtime_error("CellPacked missing cell operators");
    for (std::size_t e = 0; e < s.cells.size(); ++e) {
        const auto& op = s.cells[e];
        const auto& c = data.cells[e];
        const auto n = 3 * op.ids.size();
        if (!n || c.indices.size() != n || op.projection.rows != 30 || op.projection.cols != n ||
            op.projection.entries.size() != 30 * n || op.polynomial_dofs.rows != n ||
            op.polynomial_dofs.cols != 30 || op.polynomial_dofs.entries.size() != 30 * n ||
            (!data.recompute && c.upper.size() != n * (n + 1) / 2) ||
            (data.recompute &&
             (c.energy.rows != 30 || c.energy.cols != 30 || c.energy.entries.size() != 900)))
            throw std::runtime_error("CellPacked malformed cell operator");
        for (std::size_t i = 0; i < n; ++i) {
            if (op.ids[i / 3] >= s.points.size())
                throw std::runtime_error("CellPacked invalid cell entity");
            const auto row = c.indices[i];
            if (row != absent &&
                (row >= s.free_indices.size() || s.free_indices[row] != 3 * op.ids[i / 3] + i % 3))
                throw std::runtime_error("CellPacked invalid reduced index");
        }
    }
}
std::vector<double> upper_values(const System& s, const PackedData& data, std::size_t e) {
    double scale = 0;
    const auto k = cell_stiffness(s.cells[e], data.cells[e].energy, scale);
    std::vector<double> upper;
    for (std::size_t i = 0; i < k.rows; ++i)
        for (std::size_t j = i; j < k.cols; ++j)
            upper.push_back(k(i, j));
    return upper;
}
template <class T>
std::vector<long double> apply(const System& s, const PackedData& data, std::span<const T> x) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::KrylovVectors);
    if (x.size() != s.free_indices.size())
        throw std::runtime_error("CellPacked vector dimension mismatch");
    std::vector<long double> sums(x.size());
    for (std::size_t e = 0; e < data.cells.size(); ++e) {
        const auto& c = data.cells[e];
        const auto scratch = data.recompute ? upper_values(s, data, e) : std::vector<double>{};
        const auto& values = data.recompute ? scratch : c.upper;
        std::size_t k = 0;
        for (std::size_t i = 0; i < c.indices.size(); ++i)
            for (std::size_t j = i; j < c.indices.size(); ++j, ++k) {
                const auto a = c.indices[i], b = c.indices[j];
                if (a == absent || b == absent)
                    continue;
                sums[a] += static_cast<long double>(values[k]) * x[b];
                if (a != b)
                    sums[b] += static_cast<long double>(values[k]) * x[a];
            }
    }
    return {sums.begin(), sums.end()};
}
} // namespace
Matrix cell_stiffness(const CellOperator& op, const Matrix& energy, double& scale) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::CellOperators);
    const auto& pi = op.projection;
    const auto nd = pi.cols;
    const auto gp = product(energy, pi), projected = product(op.polynomial_dofs, pi);
    Matrix k(nd, nd), remainder(nd, nd);
    double trace = 0;
    for (std::size_t i = 0; i < nd; ++i)
        for (std::size_t j = 0; j < nd; ++j) {
            long double sum = 0;
            for (std::size_t p = 0; p < pi.rows; ++p)
                sum += static_cast<long double>(pi(p, i)) * gp(p, j);
            k(i, j) = static_cast<double>(sum);
            remainder(i, j) = (i == j ? 1. : 0.) - projected(i, j);
            if (i == j)
                trace += k(i, j);
        }
    scale = trace / static_cast<double>(nd);
    if (!(scale > 0 && std::isfinite(scale)))
        throw std::runtime_error("invalid quadratic stabilization scale");
    for (std::size_t i = 0; i < nd; ++i)
        for (std::size_t j = i; j < nd; ++j) {
            long double sum = 0;
            for (std::size_t p = 0; p < nd; ++p)
                sum += static_cast<long double>(remainder(p, i)) * remainder(p, j);
            const double value = .5 * (k(i, j) + k(j, i)) + scale * static_cast<double>(sum);
            k(i, j) = k(j, i) = value;
        }
    return k;
}
void attach_packed(System& s, std::shared_ptr<PackedData> data) {
    auto original = s.solver_space.vertex_space;
    if (!original)
        throw std::runtime_error("CellPacked requires the vertex auxiliary space");
    s.solver_space.vertex_space =
        std::shared_ptr<AmgSpace>(original.get(), PackedOwner{original, std::move(data)});
}
std::shared_ptr<const PackedData> packed_data(const System& s) {
    const auto* owner = std::get_deleter<PackedOwner>(s.solver_space.vertex_space);
    return owner ? owner->data : nullptr;
}
Result<std::vector<double>> apply_cell_packed(const System& s, std::span<const double> x) {
    try {
        const auto data = packed_data(s);
        if (!data)
            throw std::runtime_error("CellPacked storage missing");
        validate(s, *data);
        const auto y = apply(s, *data, x);
        return {std::vector<double>(y.begin(), y.end()), {}};
    } catch (const std::exception& e) {
        return {std::nullopt, e.what()};
    }
}
FineAction fine_action(const System& s) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::PmgCoarse);
    const auto data = packed_data(s);
    if (!data)
        throw std::runtime_error("CellPacked storage missing");
    validate(s, *data);
    const auto n = s.free_indices.size();
    const auto& p = s.solver_space.vertex_prolongation;
    const auto nc = s.solver_space.vertex_space->node.size();
    // On-demand solves discard this cell cache before CG. Building l1 rows
    // must not rebuild an entire local matrix once for every incident row.
    std::vector<std::vector<double>> setup_upper;
    if (data->recompute) {
        setup_upper.reserve(data->cells.size());
        for (std::size_t e = 0; e < data->cells.size(); ++e)
            setup_upper.push_back(upper_values(s, *data, e));
    }
    FineAction out;
    out.setup_entry_budget = data->setup_entry_budget;
    out.diagonal.resize(n);
    // Incidence, one row accumulator, and coarse rows only: no fine CSR.
    std::vector<std::vector<std::pair<std::size_t, std::size_t>>> incidence(n);
    std::vector<std::map<std::size_t, long double>> coarse(nc);
    std::size_t packed_bytes = 0;
    for (std::size_t e = 0; e < data->cells.size(); ++e) {
        const auto& cell = data->cells[e];
        const auto& values = data->recompute ? setup_upper[e] : cell.upper;
        const auto nd = cell.indices.size();
        out.local_entries += nd * nd;
        packed_bytes += sizeof(double) * (cell.upper.capacity() + cell.energy.entries.capacity()) +
                        sizeof(std::size_t) * cell.indices.capacity();
        std::vector<std::size_t> columns;
        for (std::size_t i = 0; i < nd; ++i) {
            const auto row = cell.indices[i];
            if (row == absent)
                continue;
            incidence[row].push_back({e, i});
            out.diagonal[row] += values[i * nd - i * (i - 1) / 2];
            for (auto k = p.offsets[row]; k < p.offsets[row + 1]; ++k)
                columns.push_back(p.columns[k]);
        }
        std::sort(columns.begin(), columns.end());
        columns.erase(std::unique(columns.begin(), columns.end()), columns.end());
        std::vector<long double> kp(nd * columns.size());
        std::size_t index = 0;
        for (std::size_t i = 0; i < nd; ++i)
            for (std::size_t j = i; j < nd; ++j, ++index) {
                const auto a = cell.indices[i], b = cell.indices[j];
                if (a == absent || b == absent)
                    continue;
                for (auto k = p.offsets[b]; k < p.offsets[b + 1]; ++k) {
                    const auto col =
                        std::lower_bound(columns.begin(), columns.end(), p.columns[k]) -
                        columns.begin();
                    kp[i * columns.size() + static_cast<std::size_t>(col)] +=
                        static_cast<long double>(values[index]) * p.values[k];
                }
                if (i != j)
                    for (auto k = p.offsets[a]; k < p.offsets[a + 1]; ++k) {
                        const auto col =
                            std::lower_bound(columns.begin(), columns.end(), p.columns[k]) -
                            columns.begin();
                        kp[j * columns.size() + static_cast<std::size_t>(col)] +=
                            static_cast<long double>(values[index]) * p.values[k];
                    }
            }
        for (std::size_t i = 0; i < nd; ++i) {
            const auto row = cell.indices[i];
            if (row == absent)
                continue;
            for (auto k = p.offsets[row]; k < p.offsets[row + 1]; ++k)
                for (std::size_t j = 0; j < columns.size(); ++j)
                    coarse[p.columns[k]][columns[j]] += p.values[k] * kp[i * columns.size() + j];
        }
    }
    out.vertex_matrix.offsets.push_back(0);
    for (const auto& row : coarse) {
        for (const auto& [j, v] : row) {
            out.vertex_matrix.columns.push_back(j);
            out.vertex_matrix.values.push_back(static_cast<double>(v));
        }
        out.vertex_matrix.offsets.push_back(out.vertex_matrix.values.size());
    }
    coarse.clear();
    for (double d : out.diagonal)
        if (!(d > 0 && std::isfinite(d)))
            throw std::runtime_error("CellPacked nonpositive diagonal");
    out.scaled_l1.resize(n);
    std::vector<double> sums(n);
    std::vector<std::size_t> touched, stamp(n, n);
    // The l1 norm is of the assembled row (cancellations included), evaluated
    // transiently one row at a time. It matches the existing p-MG smoother.
    for (std::size_t row = 0; row < n; ++row) {
        touched.clear();
        for (const auto& [e, i] : incidence[row]) {
            const auto& cell = data->cells[e];
            const auto& values = data->recompute ? setup_upper[e] : cell.upper;
            const auto nd = cell.indices.size();
            for (std::size_t j = 0; j < nd; ++j) {
                const auto col = cell.indices[j];
                if (col == absent)
                    continue;
                if (stamp[col] != row) {
                    sums[col] = 0;
                    stamp[col] = row;
                    touched.push_back(col);
                }
                const auto a = std::min(i, j), b = std::max(i, j);
                sums[col] += values[a * nd - a * (a - 1) / 2 + b - a];
            }
        }
        std::sort(touched.begin(), touched.end());
        for (auto col : touched)
            out.scaled_l1[row] +=
                std::abs(sums[col] / std::sqrt(out.diagonal[row] * out.diagonal[col]));
    }
    out.multiply = [&s, data](std::span<const double> x) {
        const auto y = apply(s, *data, x);
        return std::vector<double>(y.begin(), y.end());
    };
    out.multiply_extended = [&s, data](std::span<const long double> x) {
        return apply(s, *data, x);
    };
    if (std::getenv("CHIPCAE_CUTCELL_AMG_TRACE"))
        std::cerr << "cell_packed_storage bytes=" << packed_bytes << " coarse_csr_bytes="
                  << (out.vertex_matrix.offsets.capacity() + out.vertex_matrix.columns.capacity()) *
                             sizeof(std::size_t) +
                         out.vertex_matrix.values.capacity() * sizeof(double)
                  << " fine_CSR_bytes=0 recompute=" << data->recompute << '\n';
    return out;
}
} // namespace chipcae::adapt::cutcell::k2::detail

namespace chipcae::adapt::cutcell::k2::detail {
Result<std::vector<double>> profile_cell_packed(const System& s,
                                                std::span<const double> x,
                                                std::span<const std::uint8_t> regular) {
    try {
        using Clock = std::chrono::steady_clock;
        const auto started = Clock::now();
        auto& profile = cutcell_memory::apply_profile();
        const auto data = packed_data(s);
        if (!data || x.size() != s.free_indices.size() || regular.size() != s.cells.size())
            throw std::runtime_error("phase apply probe dimension/storage mismatch");
        validate(s, *data);
        std::vector<long double> sums(x.size()), local_y;
        std::vector<double> local_x;
        profile.bytes_written += x.size() * sizeof(long double);
        for (std::size_t e = 0; e < data->cells.size(); ++e) {
            const auto& cell = data->cells[e];
            const auto n = cell.indices.size();
            std::vector<double> scratch;
            if (data->recompute) {
                const auto before = Clock::now();
                scratch = upper_values(s, *data, e);
                profile.seconds_recompute +=
                    std::chrono::duration<double>(Clock::now() - before).count();
            }
            const auto& values = data->recompute ? scratch : cell.upper;
            auto before = Clock::now();
            local_x.resize(n);
            local_y.assign(n, 0);
            std::size_t active = 0;
            for (std::size_t i = 0; i < n; ++i) {
                const auto row = cell.indices[i];
                local_x[i] = row == absent ? 0 : x[row];
                active += row != absent;
            }
            profile.seconds_gather_scatter +=
                std::chrono::duration<double>(Clock::now() - before).count();
            before = Clock::now();
            std::size_t k = 0;
            for (std::size_t i = 0; i < n; ++i)
                for (std::size_t j = i; j < n; ++j, ++k) {
                    local_y[i] += static_cast<long double>(values[k]) * local_x[j];
                    if (i != j)
                        local_y[j] += static_cast<long double>(values[k]) * local_x[i];
                }
            profile.seconds_local_gemv +=
                std::chrono::duration<double>(Clock::now() - before).count();
            before = Clock::now();
            for (std::size_t i = 0; i < n; ++i)
                if (cell.indices[i] != absent)
                    sums[cell.indices[i]] += local_y[i];
            profile.seconds_gather_scatter +=
                std::chrono::duration<double>(Clock::now() - before).count();
            profile.cells_regular += regular[e] != 0;
            profile.cells_cut += regular[e] == 0;
            // Logical accesses of this diagnostic kernel, not measured DRAM traffic.
            profile.bytes_read += 2 * n * sizeof(std::size_t) + active * sizeof(double) +
                                  values.size() * sizeof(double) +
                                  n * n * (sizeof(double) + sizeof(long double)) +
                                  2 * active * sizeof(long double);
            profile.bytes_written +=
                n * (sizeof(double) + sizeof(long double)) + (n * n + active) * sizeof(long double);
        }
        std::vector<double> result(sums.begin(), sums.end());
        profile.bytes_read += x.size() * sizeof(long double);
        profile.bytes_written += x.size() * sizeof(double);
        profile.seconds_total += std::chrono::duration<double>(Clock::now() - started).count();
        ++profile.applies;
        return {std::move(result), {}};
    } catch (const std::exception& error) {
        return {std::nullopt, error.what()};
    }
}
} // namespace chipcae::adapt::cutcell::k2::detail
