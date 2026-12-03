#include "chipcae/adapt/cutcell/amg.hpp"
#include "chipcae/adapt/stop.hpp"
#include "cutcell_apply_profile.hpp"
#include "cutcell_fine_operator.hpp"
#include "cutcell_memory_ledger.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numbers>
#include <numeric>
#include <queue>
#include <sstream>
#include <stdexcept>
#include <thread>

#if defined(__APPLE__)
#include <mach/mach.h>
#endif

namespace cutcell_memory = chipcae::adapt::cutcell::detail;
namespace chipcae::adapt::cutcell {
AmgSpace
amg_space(std::span<const Vec3> points, std::span<const std::size_t> free, std::size_t components) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::PmgCoarse);
    if (components != 1 && components != 3)
        throw std::runtime_error("AMG requires scalar or three-component nodes");
    AmgSpace space;
    space.modes.assign(components == 1 ? 1 : 6, std::vector<double>(free.size()));
    Vec3 center{};
    for (const auto& x : points)
        center = center + x;
    if (!points.empty())
        center = center / static_cast<double>(points.size());
    double length = 0;
    for (const auto& x : points)
        length = std::max(length, norm(x - center));
    length = length > 0 ? length : 1;
    std::map<std::size_t, std::size_t> nodes;
    for (auto full : free) {
        if (full / components >= points.size())
            throw std::runtime_error("AMG full DOF outside point layout");
        nodes.emplace(full / components, 0);
    }
    std::size_t next = 0;
    for (auto& [key, value] : nodes) {
        (void)key;
        value = next++;
    }
    for (std::size_t i = 0; i < free.size(); ++i) {
        const auto node = free[i] / components, d = free[i] % components;
        space.node.push_back(nodes.at(node));
        space.modes[d][i] = 1;
        if (components == 3) {
            const auto x = (points[node] - center) / length;
            for (std::size_t axis = 0; axis < 3; ++axis) {
                Vec3 unit{};
                unit[axis] = 1;
                space.modes[3 + axis][i] = cross(unit, x)[d];
            }
        }
    }
    return space;
}
namespace {
using Clock = std::chrono::steady_clock;
using Vector = std::vector<double>;
long double inner(std::span<const double> a, std::span<const double> b) {
    long double sum = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        sum += static_cast<long double>(a[i]) * b[i];
    return sum;
}
Vector multiply(const CsrMatrix& a, std::span<const double> x) {
    Vector y(a.size());
    for (std::size_t i = 0; i < y.size(); ++i) {
        long double sum = 0;
        for (auto k = a.offsets[i]; k < a.offsets[i + 1]; ++k)
            sum += static_cast<long double>(a.values[k]) * x[a.columns[k]];
        y[i] = static_cast<double>(sum);
    }
    return y;
}
Vector diagonal(const CsrMatrix& a) {
    Vector d(a.size());
    for (std::size_t i = 0; i < a.size(); ++i)
        for (auto k = a.offsets[i]; k < a.offsets[i + 1]; ++k)
            if (a.columns[k] == i)
                d[i] = a.values[k];
    for (double v : d)
        if (!(v > 0) || !std::isfinite(v))
            throw std::runtime_error("AMG requires positive finite diagonal");
    return d;
}
CsrMatrix transpose(const CsrMatrix& a, std::size_t columns) {
    CsrMatrix out;
    out.offsets.resize(columns + 1);
    out.columns.resize(a.columns.size());
    out.values.resize(a.values.size());
    for (auto c : a.columns)
        ++out.offsets[c + 1];
    std::partial_sum(out.offsets.begin(), out.offsets.end(), out.offsets.begin());
    auto cursor = out.offsets;
    for (std::size_t i = 0; i < a.size(); ++i)
        for (auto k = a.offsets[i]; k < a.offsets[i + 1]; ++k) {
            const auto slot = cursor[a.columns[k]]++;
            out.columns[slot] = i;
            out.values[slot] = a.values[k];
        }
    return out;
}
CsrMatrix product(const CsrMatrix& a, const CsrMatrix& b, std::size_t columns) {
    CsrMatrix out;
    out.offsets.push_back(0);
    std::vector<long double> sums(columns);
    std::vector<std::size_t> stamp(columns, a.size()), touched;
    for (std::size_t i = 0; i < a.size(); ++i) {
        touched.clear();
        for (auto k = a.offsets[i]; k < a.offsets[i + 1]; ++k) {
            const auto row = a.columns[k];
            for (auto l = b.offsets[row]; l < b.offsets[row + 1]; ++l) {
                const auto j = b.columns[l];
                if (stamp[j] != i) {
                    stamp[j] = i;
                    sums[j] = 0;
                    touched.push_back(j);
                }
                sums[j] += static_cast<long double>(a.values[k]) * b.values[l];
            }
        }
        std::sort(touched.begin(), touched.end());
        for (auto j : touched) {
            out.columns.push_back(j);
            out.values.push_back(static_cast<double>(sums[j]));
        }
        out.offsets.push_back(out.values.size());
        if (out.values.size() > 40000000)
            throw std::runtime_error("AMG sparse product memory budget exceeded");
    }
    return out;
}
void symmetrize(CsrMatrix& a) {
    for (std::size_t i = 0; i < a.size(); ++i)
        for (auto k = a.offsets[i]; k < a.offsets[i + 1]; ++k) {
            const auto j = a.columns[k];
            if (j <= i)
                continue;
            const auto first = a.columns.begin() + static_cast<std::ptrdiff_t>(a.offsets[j]),
                       last = a.columns.begin() + static_cast<std::ptrdiff_t>(a.offsets[j + 1]);
            const auto it = std::lower_bound(first, last, i);
            if (it == last || *it != i)
                throw std::runtime_error("AMG asymmetric sparsity");
            const auto l = static_cast<std::size_t>(it - a.columns.begin());
            const double value = .5 * (a.values[k] + a.values[l]);
            a.values[k] = value;
            a.values[l] = value;
        }
}
struct Level {
    CsrMatrix a, p, pt;
    Vector diagonal;
    double chebyshev_bound{};
    Vector chebyshev_diagonal;
    std::function<Vector(std::span<const double>)> action;
};
struct Hierarchy {
    std::vector<Level> levels;
    Vector scaling;
    std::vector<long double> coarse_factor;
    double complexity{};

    Hierarchy(const CsrMatrix& original,
              AmgSpace space,
              const k2::detail::FineAction* fine = nullptr) {
        cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::AmgLevels);
        const auto started = Clock::now();
        scaling = fine ? fine->diagonal : diagonal(original);
        CsrMatrix a = original;
        a.coarse_modes.clear();
        for (auto& v : scaling)
            v = std::sqrt(v);
        for (std::size_t i = 0; i < a.size(); ++i)
            for (auto k = a.offsets[i]; k < a.offsets[i + 1]; ++k)
                a.values[k] /= scaling[i] * scaling[a.columns[k]];
        symmetrize(a);
        for (auto& b : space.modes)
            for (std::size_t i = 0; i < b.size(); ++i)
                b[i] *= scaling[i];
        const auto original_nnz = fine ? fine->local_entries : original.values.size();
        std::size_t total_nnz = 0;
        for (std::size_t depth = 0;; ++depth) {
            Level level;
            level.a = std::move(a);
            level.diagonal = fine && depth == 0 ? Vector(scaling.size(), 1) : diagonal(level.a);
            if (fine && depth == 0) {
                level.action = [this, fine](std::span<const double> x) {
                    Vector scaled(x.size());
                    for (std::size_t i = 0; i < x.size(); ++i)
                        scaled[i] = x[i] / scaling[i];
                    auto y = fine->multiply(scaled);
                    for (std::size_t i = 0; i < x.size(); ++i)
                        y[i] /= scaling[i];
                    return y;
                };
            }
            total_nnz += fine && depth == 0 ? fine->local_entries : level.a.values.size();
            if (fine && depth == 0 && space.vertex_space->node.empty()) {
                // Prescribed boundary traces can leave only cell moments.
                // With no vertex correction use a positive diagonal action;
                // never manufacture a fine CSR or factor an empty matrix.
                level.chebyshev_diagonal = fine->scaled_l1;
                levels.push_back(std::move(level));
                break;
            }
            if (depth == 0 && space.vertex_space &&
                space.vertex_prolongation.size() == level.a.size() &&
                !space.vertex_space->node.empty() &&
                (fine || space.vertex_space->node.size() < level.a.size())) {
                space.vertex_space = std::make_shared<AmgSpace>(*space.vertex_space);
                // Physical k1 -> k2 injection, normalized on both levels. The
                // Galerkin vertex operator is SPD with the same eliminated gauge.
                level.p = std::move(space.vertex_prolongation);
                for (std::size_t i = 0; i < level.p.size(); ++i)
                    for (auto k = level.p.offsets[i]; k < level.p.offsets[i + 1]; ++k)
                        level.p.values[k] *= scaling[i];
                level.pt = transpose(level.p, space.vertex_space->node.size());
                a = fine ? fine->vertex_matrix
                         : product(level.pt,
                                   product(level.a, level.p, space.vertex_space->node.size()),
                                   space.vertex_space->node.size());
                auto coarse_scale = diagonal(a);
                for (auto& v : coarse_scale)
                    v = std::sqrt(v);
                for (std::size_t i = 0; i < a.size(); ++i)
                    for (auto k = a.offsets[i]; k < a.offsets[i + 1]; ++k)
                        a.values[k] /= coarse_scale[i] * coarse_scale[a.columns[k]];
                for (auto& mode : space.vertex_space->modes)
                    for (std::size_t i = 0; i < mode.size(); ++i)
                        mode[i] *= coarse_scale[i];
                for (std::size_t i = 0; i < level.p.size(); ++i)
                    for (auto k = level.p.offsets[i]; k < level.p.offsets[i + 1]; ++k)
                        level.p.values[k] /= coarse_scale[level.p.columns[k]];
                level.pt = transpose(level.p, a.size());
                if (fine)
                    level.chebyshev_diagonal = fine->scaled_l1;
                else
                    for (std::size_t i = 0; i < level.a.size(); ++i) {
                        double sum = 0;
                        for (auto k = level.a.offsets[i]; k < level.a.offsets[i + 1]; ++k)
                            sum += std::abs(level.a.values[k]);
                        level.chebyshev_diagonal.push_back(sum);
                    }
                // M=diag(sum_j |A_ij|): rho(M^-1 A)<=1 by the row norm.
                // M^-1 A is similar to an SPD matrix, so [0,1] is a safe
                // spectral enclosure without a global worst-row damping factor.
                level.chebyshev_bound = 1;
                symmetrize(a);
                if (std::getenv("CHIPCAE_CUTCELL_AMG_TRACE"))
                    std::cerr << "amg_p_level n=" << level.a.size()
                              << " nnz=" << level.a.values.size() << " vertex_n=" << a.size()
                              << " vertex_nnz=" << a.values.size()
                              << " P_nnz=" << level.p.values.size()
                              << " smoother=l1-Chebyshev chebyshev_degree=6 bound="
                              << level.chebyshev_bound << std::endl;
                auto vertex_space = std::move(*space.vertex_space);
                space = std::move(vertex_space);
                levels.push_back(std::move(level));
                continue;
            }
            if (level.a.size() <= 128 || depth == 9) {
                if (level.a.size() > 2000)
                    throw std::runtime_error("AMG failed to coarsen below dense solve limit");
                levels.push_back(std::move(level));
                break;
            }
            // Strength is the Frobenius norm of each nodal block, normalized
            // by its diagonal block norms. Partial essential blocks stay intact.
            const auto blocks = *std::max_element(space.node.begin(), space.node.end()) + 1;
            std::vector<std::map<std::size_t, double>> graph(blocks);
            for (std::size_t i = 0; i < level.a.size(); ++i)
                for (auto k = level.a.offsets[i]; k < level.a.offsets[i + 1]; ++k)
                    graph[space.node[i]][space.node[level.a.columns[k]]] +=
                        level.a.values[k] * level.a.values[k];
            Vector norm(blocks);
            for (std::size_t i = 0; i < blocks; ++i)
                norm[i] = std::sqrt(graph[i][i]);
            std::vector<std::vector<std::pair<double, std::size_t>>> strong(blocks);
            for (std::size_t i = 0; i < blocks; ++i) {
                double maximum = 0;
                for (const auto& [j, squared] : graph[i])
                    if (j != i)
                        maximum = std::max(maximum, std::sqrt(squared / (norm[i] * norm[j])));
                for (const auto& [j, squared] : graph[i])
                    if (j != i) {
                        const double strength = std::sqrt(squared / (norm[i] * norm[j]));
                        if (strength >= .08 * maximum)
                            strong[i].push_back({-strength, j});
                    }
                std::sort(strong[i].begin(), strong[i].end());
            }
            graph.clear();
            graph.shrink_to_fit();
            const auto absent = blocks;
            std::vector<std::size_t> aggregate(blocks, absent), order(blocks);
            std::iota(order.begin(), order.end(), 0);
            std::stable_sort(order.begin(), order.end(), [&](auto i, auto j) {
                return strong[i].size() > strong[j].size();
            });
            std::size_t aggregates = 0;
            for (auto seed : order) {
                if (aggregate[seed] != absent)
                    continue;
                aggregate[seed] = aggregates;
                std::size_t count = 1;
                // Grow through strong neighbours, rather than leaving many
                // singleton aggregates around a high-degree seed's first ring.
                std::priority_queue<std::pair<double, std::size_t>,
                                    std::vector<std::pair<double, std::size_t>>,
                                    std::greater<>>
                    frontier;
                for (const auto& edge : strong[seed])
                    frontier.push(edge);
                while (!frontier.empty() && count < 32) {
                    const auto [strength, j] = frontier.top();
                    (void)strength;
                    frontier.pop();
                    if (aggregate[j] != absent)
                        continue;
                    aggregate[j] = aggregates;
                    ++count;
                    for (const auto& edge : strong[j])
                        if (aggregate[edge.second] == absent)
                            frontier.push(edge);
                }
                ++aggregates;
            }
            if (std::getenv("CHIPCAE_CUTCELL_AMG_TRACE")) {
                std::vector<std::size_t> sizes(aggregates);
                for (auto id : aggregate)
                    ++sizes[id];
                const auto [smallest, largest] = std::minmax_element(sizes.begin(), sizes.end());
                std::cerr << "amg_aggregates depth=" << depth << " blocks=" << blocks
                          << " count=" << aggregates << " min=" << *smallest
                          << " mean=" << double(blocks) / double(aggregates) << " max=" << *largest
                          << " strength=0.08 smoother=symmetric-GS" << std::endl;
            }
            strong.clear();
            strong.shrink_to_fit();
            std::vector<std::vector<std::size_t>> rows(aggregates);
            for (std::size_t i = 0; i < space.node.size(); ++i)
                rows[aggregate[space.node[i]]].push_back(i);
            // Local rank-revealing QR: T*Bc=B (including rotations), with
            // dependent columns removed only from the interpolation basis.
            std::vector<std::vector<std::pair<std::size_t, double>>> tentative(level.a.size());
            AmgSpace coarse;
            coarse.modes.resize(space.modes.size());
            for (std::size_t g = 0; g < rows.size(); ++g) {
                std::vector<Vector> q;
                std::vector<std::vector<double>> coefficients(space.modes.size());
                for (std::size_t m = 0; m < space.modes.size(); ++m) {
                    Vector v;
                    for (auto i : rows[g])
                        v.push_back(space.modes[m][i]);
                    const auto original_norm = inner(v, v);
                    coefficients[m].resize(q.size());
                    for (unsigned pass = 0; pass < 2; ++pass)
                        for (std::size_t j = 0; j < q.size(); ++j) {
                            const double c = static_cast<double>(inner(q[j], v));
                            coefficients[m][j] += c;
                            for (std::size_t i = 0; i < v.size(); ++i)
                                v[i] -= c * q[j][i];
                        }
                    const auto squared = inner(v, v);
                    if (squared > 1e-24L * original_norm && squared > 0) {
                        const double length = static_cast<double>(std::sqrt(squared));
                        for (auto& value : v)
                            value /= length;
                        q.push_back(std::move(v));
                        coefficients[m].push_back(length);
                    }
                }
                if (q.empty())
                    throw std::runtime_error("AMG aggregate has empty near-nullspace");
                const auto offset = coarse.node.size();
                for (std::size_t j = 0; j < q.size(); ++j) {
                    coarse.node.push_back(g);
                    for (std::size_t m = 0; m < space.modes.size(); ++m)
                        coarse.modes[m].push_back(j < coefficients[m].size() ? coefficients[m][j]
                                                                             : 0);
                    for (std::size_t i = 0; i < rows[g].size(); ++i)
                        tentative[rows[g][i]].push_back({offset + j, q[j][i]});
                }
            }
            if (coarse.node.size() >= level.a.size() * 9 / 10)
                throw std::runtime_error("AMG insufficient aggregation reduction");
            CsrMatrix t;
            t.offsets.push_back(0);
            for (const auto& row : tentative) {
                for (const auto& [j, v] : row) {
                    t.columns.push_back(j);
                    t.values.push_back(v);
                }
                t.offsets.push_back(t.values.size());
            }
            tentative.clear();
            tentative.shrink_to_fit();
            rows.clear();
            rows.shrink_to_fit();
            // Jacobi smoothing of interpolation. A row-sum spectral bound is
            // deterministic; no operator entries or physical modes are altered.
            double bound = 0;
            for (std::size_t i = 0; i < level.a.size(); ++i) {
                double sum = 0;
                for (auto k = level.a.offsets[i]; k < level.a.offsets[i + 1]; ++k)
                    sum += std::abs(level.a.values[k]);
                bound = std::max(bound, sum / level.diagonal[i]);
            }
            auto jacobi = level.a;
            for (std::size_t i = 0; i < jacobi.size(); ++i)
                for (auto k = jacobi.offsets[i]; k < jacobi.offsets[i + 1]; ++k)
                    jacobi.values[k] = (jacobi.columns[k] == i ? 1. : 0.) -
                                       (4. / (3 * bound)) * jacobi.values[k] / level.diagonal[i];
            level.p = product(jacobi, t, coarse.node.size());
            jacobi = CsrMatrix{};
            t = CsrMatrix{};
            level.pt = transpose(level.p, coarse.node.size());
            a = product(
                level.pt, product(level.a, level.p, coarse.node.size()), coarse.node.size());
            symmetrize(a);
            if (std::getenv("CHIPCAE_CUTCELL_AMG_TRACE"))
                std::cerr << "amg_level depth=" << depth << " n=" << level.a.size()
                          << " nnz=" << level.a.values.size() << " next_n=" << a.size()
                          << " next_nnz=" << a.values.size() << " P_nnz=" << level.p.values.size()
                          << " elapsed_s="
                          << std::chrono::duration<double>(Clock::now() - started).count()
                          << std::endl;
            space = std::move(coarse);
            levels.push_back(std::move(level));
            const auto entry_budget = fine ? fine->setup_entry_budget : std::size_t{40000000};
            if (fine && entry_budget > 40000000) {
                const auto rss = process_peak_rss_mib();
                if (!rss || *rss.value >= 8192)
                    throw std::runtime_error("L3 diagnostic AMG setup peak exceeds8GiB");
            }
            if (total_nnz > entry_budget ||
                std::chrono::duration<double>(Clock::now() - started).count() > 90) {
                const auto rss = process_peak_rss_mib();
                std::ostringstream reason;
                reason << "AMG setup resource budget exceeded: n=" << original.size()
                       << " depth=" << depth << " total_operator_nnz=" << total_nnz << " elapsed_s="
                       << std::chrono::duration<double>(Clock::now() - started).count()
                       << " peakMiB=" << (rss ? *rss.value : 0);
                throw std::runtime_error(reason.str());
            }
        }
        complexity = static_cast<double>(total_nnz) / static_cast<double>(original_nnz);
        if (levels.back().action)
            return;
        const auto& last = levels.back().a;
        const auto n = last.size();
        coarse_factor.resize(n * n);
        for (std::size_t i = 0; i < n; ++i)
            for (auto k = last.offsets[i]; k < last.offsets[i + 1]; ++k)
                coarse_factor[i * n + last.columns[k]] = last.values[k];
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = 0; j <= i; ++j) {
                auto v = coarse_factor[i * n + j];
                for (std::size_t k = 0; k < j; ++k)
                    v -= coarse_factor[i * n + k] * coarse_factor[j * n + k];
                if (i == j) {
                    if (!(v > 0) || !std::isfinite(v))
                        throw std::runtime_error("AMG coarsest operator is not SPD");
                    coarse_factor[i * n + j] = std::sqrt(v);
                } else
                    coarse_factor[i * n + j] = v / coarse_factor[j * n + j];
            }
    }
    void sweep(const Level& level, std::span<const double> b, Vector& x, bool forward) const {
        if (level.chebyshev_bound > 0) {
            // A Chebyshev error polynomial on [lambda_max/30,lambda_max].
            // Reverse the roots for the adjoint post-sweep; no matrix changes.
            constexpr unsigned degree = 6;
            const double upper = level.chebyshev_bound, lower = upper / 30;
            for (unsigned k = 0; k < degree; ++k) {
                const auto j = forward ? k : degree - 1 - k;
                const double omega =
                    1 /
                    ((upper + lower) / 2 -
                     (upper - lower) / 2 * std::cos(std::numbers::pi * (2 * j + 1) / (2 * degree)));
                const auto ax = level.action ? level.action(x) : multiply(level.a, x);
                for (std::size_t i = 0; i < x.size(); ++i)
                    x[i] += omega * (b[i] - ax[i]) / level.chebyshev_diagonal[i];
            }
            return;
        }
        for (std::size_t step = 0; step < b.size(); ++step) {
            const auto i = forward ? step : b.size() - 1 - step;
            long double residual = b[i];
            for (auto k = level.a.offsets[i]; k < level.a.offsets[i + 1]; ++k)
                residual -= static_cast<long double>(level.a.values[k]) * x[level.a.columns[k]];
            x[i] += static_cast<double>(residual) / level.diagonal[i];
        }
    }
    Vector cycle(std::size_t depth, std::span<const double> b) const {
        const auto& level = levels[depth];
        Vector x(b.size());
        if (depth + 1 == levels.size()) {
            if (level.action) {
                for (std::size_t i = 0; i < b.size(); ++i)
                    x[i] = b[i] / level.chebyshev_diagonal[i];
                return x;
            }
            std::vector<long double> work(b.begin(), b.end());
            const auto n = b.size();
            for (std::size_t i = 0; i < n; ++i) {
                for (std::size_t j = 0; j < i; ++j)
                    work[i] -= coarse_factor[i * n + j] * work[j];
                work[i] /= coarse_factor[i * n + i];
            }
            for (std::size_t i = n; i-- > 0;) {
                for (std::size_t j = i + 1; j < n; ++j)
                    work[i] -= coarse_factor[j * n + i] * work[j];
                work[i] /= coarse_factor[i * n + i];
                x[i] = static_cast<double>(work[i]);
            }
            return x;
        }
        // Forward and reverse sweeps are adjoints. Together with Galerkin
        // restriction and positive coarsest Cholesky this V-cycle is SPD.
        for (unsigned i = 0; i < 2; ++i)
            sweep(level, b, x, true);
        auto r = level.action ? level.action(x) : multiply(level.a, x);
        for (std::size_t i = 0; i < b.size(); ++i)
            r[i] = b[i] - r[i];
        const auto coarse = cycle(depth + 1, multiply(level.pt, r));
        const auto correction = multiply(level.p, coarse);
        for (std::size_t i = 0; i < b.size(); ++i)
            x[i] += correction[i];
        for (unsigned i = 0; i < 2; ++i)
            sweep(level, b, x, false);
        return x;
    }
    Vector apply(std::span<const double> b) const {
        Vector scaled(b.size());
        for (std::size_t i = 0; i < b.size(); ++i)
            scaled[i] = b[i] / scaling[i];
        auto x = cycle(0, scaled);
        for (std::size_t i = 0; i < b.size(); ++i)
            x[i] /= scaling[i];
        return x;
    }
};
// Same original-CSR, compensated extended residual as direct verification.
Vector
true_residual(const CsrMatrix& a, std::span<const double> b, std::span<const long double> x) {
    Vector r(b.size());
    for (std::size_t i = 0; i < b.size(); ++i) {
        long double sum = 0, correction = 0;
        for (auto k = a.offsets[i]; k < a.offsets[i + 1]; ++k) {
            const long double v = a.values[k], u = x[a.columns[k]], p = v * u, next = sum + p;
            correction += (std::abs(sum) >= std::abs(p) ? (sum - next) + p : (p - next) + sum) +
                          std::fma(v, u, -p);
            sum = next;
        }
        r[i] = static_cast<double>((static_cast<long double>(b[i]) - sum) - correction);
    }
    return r;
}
} // namespace
static Result<AmgSolve> cg_impl(const CsrMatrix& a,
                                std::span<const double> b,
                                const AmgSpace& space,
                                std::span<const double> initial,
                                double tolerance,
                                const k2::detail::FineAction* fine = nullptr) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::KrylovVectors);
    AmgSolve out;
    out.solver = "amg-cg";
    const auto started = Clock::now();
    try {
        const auto n = a.size();
        if (b.size() != n || space.node.size() != n || space.modes.empty() ||
            (!initial.empty() && initial.size() != n) || !(tolerance > 0) ||
            !std::isfinite(tolerance))
            throw std::runtime_error("invalid AMG dimensions/tolerance/near-nullspace");
        for (const auto& m : space.modes)
            if (m.size() != n ||
                !std::all_of(m.begin(), m.end(), [](double v) { return std::isfinite(v); }))
                throw std::runtime_error("invalid AMG near-nullspace");
        out.x.assign(n, 0);
        if (!initial.empty())
            std::copy(initial.begin(), initial.end(), out.x.begin());
        if (!n)
            return {std::move(out), {}};
#if defined(__linux__)
        std::ifstream memory("/proc/meminfo");
        std::string line;
        while (std::getline(memory, line)) {
            std::istringstream input(line);
            std::string key;
            std::uint64_t kb{};
            if (input >> key >> kb && key == "MemAvailable:" && kb < 4 * 1024 * 1024)
                throw std::runtime_error("AMG MemAvailable below 4 GiB");
        }
#endif
        const Hierarchy hierarchy(a, space, fine);
        const auto residual = [&](std::span<const long double> x) {
            if (!fine)
                return true_residual(a, b, x);
            const auto ax = fine->multiply_extended(x);
            Vector r(ax.size());
            for (std::size_t i = 0; i < ax.size(); ++i)
                r[i] = static_cast<double>(static_cast<long double>(b[i]) - ax[i]);
            return r;
        };
        if (std::getenv("CHIPCAE_CUTCELL_AMG_TRACE")) {
            std::size_t csr = 0, vectors = hierarchy.scaling.capacity() * sizeof(double) +
                                           hierarchy.coarse_factor.capacity() * sizeof(long double);
            for (const auto& l : hierarchy.levels) {
                for (const auto* m : {&l.a, &l.p, &l.pt})
                    csr += (m->offsets.capacity() + m->columns.capacity()) * sizeof(std::size_t) +
                           m->values.capacity() * sizeof(double);
                vectors +=
                    (l.diagonal.capacity() + l.chebyshev_diagonal.capacity()) * sizeof(double);
            }
            vectors += n * (8 * sizeof(double) + sizeof(long double));
            std::cerr << "amg_storage hierarchy_CSR_bytes=" << csr
                      << " vectors_and_factor_bytes=" << vectors << " matrix_free=" << bool(fine)
                      << '\n';
        }
        const auto solve_started = Clock::now();
        out.setup_seconds = std::chrono::duration<double>(solve_started - started).count();
        out.levels = hierarchy.levels.size();
        out.operator_complexity = hierarchy.complexity;
        auto r = residual(out.x);
        const auto bnorm = std::sqrt(inner(b, b));
        const auto scale = bnorm > 0 ? bnorm : 1;
        auto z = hierarchy.apply(r), p = z;
        auto rz = inner(r, z);
        constexpr std::size_t maximum = 2000;
        bool accepted = false;
        for (std::size_t iteration = 0; iteration <= maximum; ++iteration) {
            out.iterations = iteration;
            if (std::sqrt(inner(r, r)) / scale <= tolerance || iteration == maximum) {
                r = residual(out.x);
                out.relative_residual = static_cast<double>(std::sqrt(inner(r, r)) / scale);
                if (out.relative_residual <= 8 * tolerance) {
                    accepted = true;
                    break;
                }
                z = hierarchy.apply(r);
                p = z;
                rz = inner(r, z);
            }
            if (iteration > 0 && iteration % 100 == 0 && std::getenv("CHIPCAE_CUTCELL_AMG_TRACE"))
                std::cerr << "amg_progress n=" << n << " iterations=" << iteration
                          << " recursive_relative_residual="
                          << static_cast<double>(std::sqrt(inner(r, r)) / scale) << std::endl;
            if (iteration == maximum ||
                std::chrono::duration<double>(Clock::now() - started).count() > 480)
                break;
            const auto ap = fine ? fine->multiply(p) : multiply(a, p);
            const auto pap = inner(p, ap);
            if (!(pap > 0) || !(rz > 0) || !std::isfinite(pap) || !std::isfinite(rz))
                throw std::runtime_error("AMG-CG SPD breakdown");
            const auto alpha = rz / pap;
            for (std::size_t i = 0; i < n; ++i) {
                out.x[i] += alpha * p[i];
                r[i] -= static_cast<double>(alpha * ap[i]);
            }
            z = hierarchy.apply(r);
            const auto next = inner(r, z), beta = next / rz;
            for (std::size_t i = 0; i < n; ++i)
                p[i] = z[i] + static_cast<double>(beta * p[i]);
            rz = next;
        }
        r = residual(out.x);
        out.relative_residual = static_cast<double>(std::sqrt(inner(r, r)) / scale);
        out.solve_seconds = std::chrono::duration<double>(Clock::now() - solve_started).count();
        const auto rss = process_peak_rss_mib();
        if (!rss)
            throw std::runtime_error(rss.error);
        out.peak_rss_mib = *rss.value;
        std::ostringstream record;
        record << std::setprecision(17) << "solver=amg-cg n=" << n
               << " iterations=" << out.iterations
               << " true_relative_residual=" << out.relative_residual
               << " setup_s=" << out.setup_seconds << " solve_s=" << out.solve_seconds
               << " operator_complexity=" << out.operator_complexity << " levels=" << out.levels
               << " peakMiB=" << out.peak_rss_mib << " accepted=" << accepted;
        std::cerr << record.str() << std::endl;
        if (!accepted)
            return {std::nullopt, "AMG-CG budget exhausted: " + record.str()};
        return {std::move(out), {}};
    } catch (const std::exception& e) {
        return {std::nullopt, e.what()};
    }
}
Result<AmgSolve> amg_cg(const CsrMatrix& a,
                        std::span<const double> b,
                        const AmgSpace& space,
                        std::span<const double> initial,
                        double tolerance) {
    return cg_impl(a, b, space, initial, tolerance);
}
Result<AmgSolve> k2::detail::amg_cg_cell(const System& system,
                                         std::span<const double> b,
                                         std::span<const double> initial,
                                         double tolerance) {
    cutcell_memory::MemScope memory_scope(cutcell_memory::MemCategory::KrylovVectors);
    try {
        const auto started = Clock::now();
        auto action = fine_action(system);
        CsrMatrix shape;
        shape.offsets.resize(b.size() + 1);
        const auto setup_seconds = std::chrono::duration<double>(Clock::now() - started).count();
        if (std::getenv("CHIPCAE_CUTCELL_AMG_TRACE"))
            std::cerr << "cell_packed_setup seconds=" << setup_seconds << '\n';
        if (action.setup_entry_budget > 40000000) {
            const auto wait_started = Clock::now();
            bool waited = false;
            for (;;) {
                const auto available = available_memory_mib();
                if (!available)
                    return {std::nullopt, available.error};
                if (*available.value >= 4096)
                    break;
                if (!waited)
                    std::cerr << "L3 diagnostic waiting for4GiB MemAvailable, current_MiB="
                              << *available.value << std::endl;
                waited = true;
                if (std::chrono::duration<double>(Clock::now() - wait_started).count() >= 120)
                    return {std::nullopt, "L3 diagnostic4GiB memory wait expired after120s"};
                std::this_thread::sleep_for(std::chrono::seconds(1));
            }
            if (waited)
                std::cerr << "L3 diagnostic memory wait_seconds="
                          << std::chrono::duration<double>(Clock::now() - wait_started).count()
                          << std::endl;
        }
        auto result = cg_impl(shape, b, system.solver_space, initial, tolerance, &action);
        if (result)
            result.value->setup_seconds += setup_seconds;
        return result;
    } catch (const std::exception& e) {
        return {std::nullopt, e.what()};
    }
}
} // namespace chipcae::adapt::cutcell

namespace chipcae::adapt::cutcell::detail {
Result<std::vector<double>> cg_direction_apply(const CsrMatrix& matrix, std::span<const double> x) {
    if (x.size() != matrix.size())
        return {std::nullopt, "CG profile vector dimension mismatch"};
    return {multiply(matrix, x), {}};
}
} // namespace chipcae::adapt::cutcell::detail

namespace chipcae::adapt::cutcell::k2::detail {
Result<std::uint64_t> available_memory_mib() {
#if defined(__linux__)
    std::ifstream memory("/proc/meminfo");
    std::string line;
    while (std::getline(memory, line)) {
        std::istringstream input(line);
        std::string key;
        std::uint64_t kb{};
        if (input >> key >> kb && key == "MemAvailable:")
            return {kb / 1024, {}};
    }
    return {std::nullopt, "cannot read diagnostic MemAvailable"};
#elif defined(__APPLE__)
    const auto host = mach_host_self();
    vm_size_t page_size{};
    vm_statistics64_data_t statistics{};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    const auto page_status = host_page_size(host, &page_size);
    const auto memory_status = host_statistics64(
        host, HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&statistics), &count);
    mach_port_deallocate(mach_task_self(), host);
    if (page_status != KERN_SUCCESS || memory_status != KERN_SUCCESS || page_size == 0)
        return {std::nullopt, "cannot query diagnostic available pages"};
    // XNU's free_count already includes speculative pages.
    const std::uint64_t pages =
        static_cast<std::uint64_t>(statistics.free_count) + statistics.inactive_count;
    if (pages > std::numeric_limits<std::uint64_t>::max() / page_size)
        return {std::nullopt, "available page count overflow"};
    return {pages * page_size / 1048576, {}};
#else
    return {std::nullopt, "diagnostic available memory unavailable on this platform"};
#endif
}
} // namespace chipcae::adapt::cutcell::k2::detail
