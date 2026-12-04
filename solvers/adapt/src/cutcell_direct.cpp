#include "chipcae/adapt/cutcell/direct.hpp"
#include "chipcae/adapt/stop.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <sstream>
#include <stdexcept>

namespace chipcae::adapt::cutcell {
namespace {
using Graph = std::vector<std::vector<std::size_t>>;
// Graph-distance nested dissection: remove a balanced BFS level, recursively
// eliminate the disconnected interiors, then the separator. No coordinates or
// external ordering library are needed. Small leaves use exact minimum degree.
class Dissection {
    const Graph& graph;
    std::span<const Vec3> points;
    std::vector<unsigned> side;
    std::vector<std::size_t> membership, distance;
    std::size_t generation{};
    std::vector<std::size_t> order;
    std::vector<std::size_t> bfs(std::size_t root, std::size_t tag) {
        std::vector<std::size_t> queue{root};
        distance[root] = 0;
        membership[root] = tag + 1;
        for (std::size_t k = 0; k < queue.size(); ++k)
            for (auto j : graph[queue[k]])
                if (membership[j] == tag) {
                    membership[j] = tag + 1;
                    distance[j] = distance[queue[k]] + 1;
                    queue.push_back(j);
                }
        return queue;
    }
    void leaf(const std::vector<std::size_t>& nodes) {
        const auto n = nodes.size();
        std::vector<bool> edges(n * n), live(n, true);
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = 0; j < n; ++j)
                edges[i * n + j] =
                    std::binary_search(graph[nodes[i]].begin(), graph[nodes[i]].end(), nodes[j]);
        for (std::size_t step = 0; step < n; ++step) {
            std::size_t best = n, degree = n + 1;
            for (std::size_t i = 0; i < n; ++i)
                if (live[i]) {
                    std::size_t d = 0;
                    for (std::size_t j = 0; j < n; ++j)
                        d += live[j] && edges[i * n + j];
                    if (d < degree) {
                        best = i;
                        degree = d;
                    }
                }
            live[best] = false;
            for (std::size_t i = 0; i < n; ++i)
                if (live[i] && edges[best * n + i])
                    for (std::size_t j = 0; j < n; ++j)
                        if (live[j] && edges[best * n + j] && i != j)
                            edges[i * n + j] = true;
            order.push_back(nodes[best]);
        }
    }
    void split(const std::vector<std::size_t>& nodes) {
        if (nodes.empty())
            return;
        if (nodes.size() <= 48) {
            leaf(nodes);
            return;
        }
        const auto tag = generation += 2;
        for (auto i : nodes)
            membership[i] = tag;
        if (!points.empty()) {
            std::size_t best_axis = 3, best_width = nodes.size() + 1;
            double best_cut = 0;
            for (std::size_t axis = 0; axis < 3; ++axis) {
                std::vector<double> coordinates;
                for (auto i : nodes)
                    coordinates.push_back(points[i][axis]);
                auto middle =
                    coordinates.begin() + static_cast<std::ptrdiff_t>(coordinates.size() / 2);
                std::nth_element(coordinates.begin(), middle, coordinates.end());
                const double cut = *middle;
                std::size_t left = 0, width = 0;
                for (auto i : nodes) {
                    side[i] = points[i][axis] < cut ? 1U : 2U;
                    left += side[i] == 1;
                }
                for (auto i : nodes)
                    if (side[i] == 1) {
                        bool boundary = false;
                        for (auto j : graph[i])
                            boundary = boundary || (membership[j] == tag && side[j] == 2);
                        width += boundary;
                    }
                if (left >= width + nodes.size() / 5 && nodes.size() - left >= nodes.size() / 5 &&
                    width < best_width) {
                    best_axis = axis;
                    best_cut = cut;
                    best_width = width;
                }
            }
            if (best_axis < 3) {
                std::vector<std::size_t> left, right, separator;
                for (auto i : nodes)
                    side[i] = points[i][best_axis] < best_cut ? 1U : 2U;
                for (auto i : nodes) {
                    if (side[i] == 2) {
                        right.push_back(i);
                        continue;
                    }
                    bool boundary = false;
                    for (auto j : graph[i])
                        boundary = boundary || (membership[j] == tag && side[j] == 2);
                    if (boundary)
                        separator.push_back(i);
                    else
                        left.push_back(i);
                }
                split(left);
                split(right);
                split(separator);
                return;
            }
        }
        auto queue = bfs(nodes.front(), tag);
        if (queue.size() != nodes.size()) {
            std::vector<std::size_t> rest;
            for (auto i : nodes)
                if (membership[i] == tag)
                    rest.push_back(i);
            split(queue);
            split(rest);
            return;
        }
        // Two sweeps approach a peripheral vertex and avoid central root bias.
        for (unsigned sweep = 0; sweep < 2; ++sweep) {
            const auto root = queue.back();
            for (auto i : nodes)
                membership[i] = tag;
            queue = bfs(root, tag);
        }
        std::vector<std::size_t> count(distance[queue.back()] + 1);
        for (auto i : nodes)
            ++count[distance[i]];
        std::size_t cut = count.size(), width = nodes.size() + 1, left_count = 0;
        for (std::size_t l = 0; l < count.size(); ++l) {
            const auto right_count = nodes.size() - left_count - count[l];
            if (left_count >= nodes.size() / 5 && right_count >= nodes.size() / 5 &&
                count[l] < width) {
                cut = l;
                width = count[l];
            }
            left_count += count[l];
        }
        if (cut == count.size()) {
            // Dense subgraphs have no useful distance separator; a deterministic
            // degree order terminates without constructing a dense fill graph.
            auto dense = nodes;
            std::stable_sort(dense.begin(), dense.end(), [&](auto a, auto b) {
                return graph[a].size() < graph[b].size();
            });
            order.insert(order.end(), dense.begin(), dense.end());
            return;
        }
        std::vector<std::size_t> left, right, separator;
        for (auto i : nodes) {
            if (distance[i] < cut)
                left.push_back(i);
            else if (distance[i] > cut)
                right.push_back(i);
            else
                separator.push_back(i);
        }
        split(left);
        split(right);
        split(separator);
    }

public:
    explicit Dissection(const Graph& g, std::span<const Vec3> p)
        : graph(g), points(p), side(g.size()), membership(g.size()), distance(g.size()) {}
    std::vector<std::size_t> run() {
        std::vector<std::size_t> nodes(graph.size());
        std::iota(nodes.begin(), nodes.end(), 0);
        split(nodes);
        return std::move(order);
    }
};
struct Column {
    std::vector<std::size_t> rows;
    std::vector<double> values;
    std::size_t used{};
};
struct Factor {
    std::vector<std::size_t> permutation;
    std::vector<double> scale;
    std::vector<long double> diagonal;
    std::vector<Column> lower;
    std::size_t nnz{};
    std::vector<long double> solve(std::span<const double> rhs) const {
        const auto n = rhs.size();
        std::vector<long double> work(n);
        for (std::size_t i = 0; i < n; ++i)
            work[i] = static_cast<long double>(rhs[permutation[i]]) / scale[permutation[i]];
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t k = 0; k < lower[i].rows.size(); ++k)
                work[lower[i].rows[k]] -= lower[i].values[k] * work[i];
        for (std::size_t i = 0; i < n; ++i)
            work[i] /= diagonal[i];
        for (std::size_t i = n; i-- > 0;)
            for (std::size_t k = 0; k < lower[i].rows.size(); ++k)
                work[i] -= lower[i].values[k] * work[lower[i].rows[k]];
        std::vector<long double> x(n);
        for (std::size_t i = 0; i < n; ++i)
            x[permutation[i]] = work[i] / scale[permutation[i]];
        return x;
    }
};
Factor factorize(const CsrMatrix& a, std::span<const Vec3> points) {
    const auto factor_start = std::chrono::steady_clock::now();
    const auto n = a.size();
    if (a.offsets.size() != n + 1 || a.offsets.front() != 0 ||
        a.offsets.back() != a.values.size() || a.values.size() != a.columns.size())
        throw std::runtime_error("invalid direct CSR storage");
    Factor f;
    f.scale.resize(n);
    Graph graph(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (a.offsets[i] > a.offsets[i + 1])
            throw std::runtime_error("invalid direct CSR offsets");
        for (auto k = a.offsets[i]; k < a.offsets[i + 1]; ++k) {
            const auto j = a.columns[k];
            if (j >= n || !std::isfinite(a.values[k]) ||
                (k > a.offsets[i] && j <= a.columns[k - 1]))
                throw std::runtime_error("invalid direct CSR entry/order");
            if (i == j)
                f.scale[i] = a.values[k];
            else
                graph[i].push_back(j);
        }
        if (!(f.scale[i] > 0))
            throw std::runtime_error("direct requires positive finite diagonal");
        f.scale[i] = std::sqrt(f.scale[i]);
    }
    for (std::size_t i = 0; i < n; ++i)
        for (auto k = a.offsets[i]; k < a.offsets[i + 1]; ++k) {
            const auto j = a.columns[k];
            const auto begin = a.columns.begin() + static_cast<std::ptrdiff_t>(a.offsets[j]);
            const auto end = a.columns.begin() + static_cast<std::ptrdiff_t>(a.offsets[j + 1]);
            const auto other = std::lower_bound(begin, end, i);
            if (other == end || *other != i ||
                std::abs(a.values[k] -
                         a.values[static_cast<std::size_t>(other - a.columns.begin())]) >
                    1e-12 * f.scale[i] * f.scale[j])
                throw std::runtime_error("direct requires symmetric matrix");
        }
    f.permutation = Dissection(graph, points).run();
    graph.clear();
    std::vector<std::size_t> inverse(n);
    for (std::size_t i = 0; i < n; ++i)
        inverse[f.permutation[i]] = i;
    std::vector<std::vector<std::pair<std::size_t, double>>> upper(n);
    for (std::size_t i = 0; i < n; ++i)
        for (auto k = a.offsets[i]; k < a.offsets[i + 1]; ++k) {
            const auto j = a.columns[k], pi = inverse[i], pj = inverse[j];
            if (pi <= pj)
                upper[pj].emplace_back(pi, a.values[k] / (f.scale[i] * f.scale[j]));
        }
    // Elimination tree from upper-triangular edges. Ancestor path compression
    // discovers each column's first later filled neighbour without clique fill.
    std::vector<std::size_t> parent(n, n), ancestor(n, n);
    for (std::size_t k = 0; k < n; ++k)
        for (const auto& [row, value] : upper[k]) {
            (void)value;
            auto i = row;
            while (i < k) {
                const auto next = ancestor[i];
                ancestor[i] = k;
                if (next == n)
                    parent[i] = k;
                i = next;
            }
        }
    std::vector<std::size_t> mark(n, n), path, reach, count(n);
    const auto pattern = [&](std::size_t k) {
        reach.clear();
        mark[k] = k;
        for (const auto& [row, value] : upper[k]) {
            (void)value;
            path.clear();
            for (auto i = row; i != n && mark[i] != k; i = parent[i]) {
                path.push_back(i);
                mark[i] = k;
            }
            // Each new branch precedes its already visited ancestors.
            reach.insert(reach.begin(), path.begin(), path.end());
        }
    };
    for (std::size_t k = 0; k < n; ++k) {
        pattern(k);
        for (auto i : reach)
            ++count[i];
    }
    f.nnz = n + std::accumulate(count.begin(), count.end(), std::size_t{});
    if (f.nnz > (std::size_t{3} * 1024 * 1024 * 1024) / (sizeof(double) + sizeof(std::size_t)))
        throw std::runtime_error("direct factor exceeds 3 GiB storage ceiling");
    f.lower.resize(n);
    f.diagonal.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        f.lower[i].rows.resize(count[i]);
        f.lower[i].values.resize(count[i]);
    }
    std::fill(mark.begin(), mark.end(), n);
    std::vector<long double> work(n);
    for (std::size_t k = 0; k < n; ++k) {
        if (std::chrono::duration<double>(std::chrono::steady_clock::now() - factor_start).count() >
            300) {
            const auto rss = process_peak_rss_mib();
            std::cerr << "direct factor time ceiling n=" << n << " factor_nnz=" << f.nnz
                      << " peakMiB=" << (rss ? *rss.value : 0) << " completed_columns=" << k
                      << std::endl;
            throw std::runtime_error("direct factorization exceeds 300-second verification budget");
        }
        pattern(k);
        for (const auto& [row, value] : upper[k])
            work[row] = value;
        long double pivot = work[k];
        work[k] = 0;
        for (auto i : reach) {
            const auto yi = work[i];
            work[i] = 0;
            auto& col = f.lower[i];
            for (std::size_t j = 0; j < col.used; ++j)
                work[col.rows[j]] -= col.values[j] * yi;
            const auto coefficient = yi / f.diagonal[i];
            pivot -= coefficient * yi;
            col.rows[col.used] = k;
            col.values[col.used++] = static_cast<double>(coefficient);
        }
        if (!(pivot > 0) || !std::isfinite(pivot))
            throw std::runtime_error("direct nonpositive LDL pivot (not SPD)");
        f.diagonal[k] = pivot;
    }
    return f;
}
} // namespace
Result<DirectSolve> sparse_direct(const CsrMatrix& a,
                                  std::span<const double> b,
                                  double tolerance,
                                  std::span<const Vec3> points) {
    try {
        if (a.size() > 20000)
            return {std::nullopt, "sparse direct is limited to verification cases <=20000 DOF"};
        if ((!points.empty() &&
             (points.size() != a.size() ||
              !std::all_of(points.begin(),
                           points.end(),
                           [](const Vec3& x) { return std::isfinite(norm(x)); }))) ||
            b.size() != a.size() || !(tolerance > 0) || !std::isfinite(tolerance) ||
            !std::all_of(b.begin(), b.end(), [](double x) { return std::isfinite(x); }))
            return {std::nullopt, "invalid direct dimensions/rhs/tolerance"};
        if (a.size() == 0)
            return {DirectSolve{}, {}};
        if (a.size() >= 10000) {
            std::ifstream memory("/proc/meminfo");
            std::string key, line;
            while (std::getline(memory, line)) {
                std::istringstream input(line);
                std::uint64_t kb{};
                if (input >> key >> kb && key == "MemAvailable:" && kb < 4 * 1024 * 1024)
                    return {std::nullopt, "direct MemAvailable below 4 GiB"};
            }
        }
        const auto start = std::chrono::steady_clock::now();
        const auto factor = factorize(a, points);
        DirectSolve out;
        out.x = factor.solve(b);
        long double norm_b = 0;
        for (double value : b)
            norm_b += static_cast<long double>(value) * value;
        const auto scale = norm_b > 0 ? std::sqrt(norm_b) : 1;
        bool accepted = false;
        for (std::size_t refinement = 0; refinement <= 12; ++refinement) {
            std::vector<double> residual(b.size());
            long double squared = 0;
            for (std::size_t i = 0; i < b.size(); ++i) {
                // True residual of the retained iterate, with compensated
                // extended products/sums. No factor or recursive residual here.
                long double sum = 0, correction = 0;
                for (auto k = a.offsets[i]; k < a.offsets[i + 1]; ++k) {
                    const long double value = a.values[k], x = out.x[a.columns[k]];
                    const auto product = value * x, next = sum + product;
                    correction += (std::abs(sum) >= std::abs(product) ? (sum - next) + product
                                                                      : (product - next) + sum) +
                                  std::fma(value, x, -product);
                    sum = next;
                }
                const auto r = (static_cast<long double>(b[i]) - sum) - correction;
                residual[i] = static_cast<double>(r);
                squared += r * r;
            }
            out.relative_residual = static_cast<double>(std::sqrt(squared) / scale);
            out.iterations = refinement;
            if (out.relative_residual <= 8 * tolerance) {
                accepted = true;
                break;
            }
            if (refinement == 12)
                break;
            const auto correction = factor.solve(residual);
            for (std::size_t i = 0; i < b.size(); ++i) {
                out.x[i] += correction[i];
            }
        }
        const auto rss = process_peak_rss_mib();
        if (!rss)
            return {std::nullopt, rss.error};
        std::cerr << std::setprecision(17) << "direct n=" << a.size()
                  << " ordering=nested_dissection factor_nnz=" << factor.nnz
                  << " peakMiB=" << *rss.value << " refinement=" << out.iterations
                  << " true_relative_residual=" << out.relative_residual << " seconds="
                  << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
                  << " accepted=" << accepted << std::endl;
        if (!accepted)
            return {std::nullopt, "direct true residual exceeds unchanged requirement"};
        return {std::move(out), {}};
    } catch (const std::exception& e) {
        return {std::nullopt, e.what()};
    }
}
} // namespace chipcae::adapt::cutcell
