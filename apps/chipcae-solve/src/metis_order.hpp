#pragma once

// Nested-dissection order shared by the product solver and its tests.
// Without MFEM_USE_METIS the product uses PETSc's own ND instead.

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#if defined(MFEM_USE_METIS)
#include <metis.h>
#endif

// Every off-diagonal CSR pair, after duplicate columns in a row are summed.
// Missing transposes count as zero.
// The absolute floor covers assembly roundoff in near-zero paired couplings
// of the diagonally scaled matrix; larger gaps refuse the supernodal factor
// so PETSc LU sees the same matrix.
inline bool csr_symmetric(int n, const int* row_ptr, const int* columns, const double* values) {
    if (n <= 0)
        return true;
    std::vector<char> sorted(static_cast<std::size_t>(n), 1);
    for (int row = 0; row < n; ++row) {
        const int begin = row_ptr[row];
        const int end = row_ptr[row + 1];
        for (int p = begin + 1; p < end; ++p)
            if (columns[p] < columns[p - 1]) {
                sorted[static_cast<std::size_t>(row)] = 0;
                break;
            }
    }
    auto summed = [&](int row, int column, double& total) {
        const int begin = row_ptr[row];
        const int end = row_ptr[row + 1];
        total = 0;
        bool found = false;
        if (sorted[static_cast<std::size_t>(row)]) {
            const int* first = std::lower_bound(columns + begin, columns + end, column);
            if (first == columns + end || *first != column)
                return false;
            for (const int* entry = first; entry != columns + end && *entry == column; ++entry) {
                total += values[static_cast<std::size_t>(entry - columns)];
                found = true;
            }
            return found;
        }
        for (int p = begin; p < end; ++p)
            if (columns[p] == column) {
                total += values[p];
                found = true;
            }
        return found;
    };
    for (int row = 0; row < n; ++row) {
        std::vector<std::pair<int, double>> entries;
        entries.reserve(static_cast<std::size_t>(std::max(0, row_ptr[row + 1] - row_ptr[row])));
        for (int p = row_ptr[row]; p < row_ptr[row + 1]; ++p)
            entries.emplace_back(columns[p], values[p]);
        std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
            return a.first < b.first;
        });
        for (std::size_t i = 0; i < entries.size();) {
            const int column = entries[i].first;
            double sum = 0;
            for (; i < entries.size() && entries[i].first == column; ++i)
                sum += entries[i].second;
            if (column == row)
                continue;
            double other = 0;
            // Missing means zero; the tolerance below still sends larger gaps to PETSc LU.
            (void)summed(column, row, other);
            const double scale = std::max(std::abs(sum), std::abs(other));
            if (std::abs(sum - other) > 1e-14 + 1e-8 * scale)
                return false;
        }
    }
    return true;
}

#if defined(MFEM_USE_METIS)
// perm[new] = old. block>1 orders the quotient graph and expands consecutive
// unknowns, which is the byVDIM layout of a vector element.
inline bool metis_permutation(
    int n, const int* row_ptr, const int* columns, std::vector<int>& perm, int block) {
    if (block < 1 || n % block != 0)
        block = 1;
    const int nodes = n / block;
    std::vector<int> stamp(static_cast<std::size_t>(nodes), -1);
    std::vector<idx_t> degree(static_cast<std::size_t>(nodes), 0);
    for (int row = 0; row < n; ++row) {
        const int node = row / block;
        for (int p = row_ptr[row]; p < row_ptr[row + 1]; ++p) {
            const int column = columns[p];
            if (column == row)
                continue;
            const int other = column / block;
            if (other == node || stamp[static_cast<std::size_t>(other)] == node)
                continue;
            stamp[static_cast<std::size_t>(other)] = node;
            ++degree[static_cast<std::size_t>(node)];
        }
    }
    std::vector<idx_t> xadj(static_cast<std::size_t>(nodes) + 1, 0);
    for (int node = 0; node < nodes; ++node)
        xadj[static_cast<std::size_t>(node) + 1] =
            xadj[static_cast<std::size_t>(node)] + degree[static_cast<std::size_t>(node)];
    std::vector<idx_t> adj(static_cast<std::size_t>(xadj.back()));
    std::fill(stamp.begin(), stamp.end(), -1);
    std::vector<idx_t> cursor = xadj;
    for (int row = 0; row < n; ++row) {
        const int node = row / block;
        for (int p = row_ptr[row]; p < row_ptr[row + 1]; ++p) {
            const int column = columns[p];
            if (column == row)
                continue;
            const int other = column / block;
            if (other == node || stamp[static_cast<std::size_t>(other)] == node)
                continue;
            stamp[static_cast<std::size_t>(other)] = node;
            adj[static_cast<std::size_t>(cursor[static_cast<std::size_t>(node)]++)] = other;
        }
    }
    idx_t nvtxs = nodes;
    idx_t options[METIS_NOPTIONS];
    METIS_SetDefaultOptions(options);
    options[METIS_OPTION_SEED] = 0;
    options[METIS_OPTION_NUMBERING] = 0;
    std::vector<idx_t> forward(static_cast<std::size_t>(nodes)),
        inverse(static_cast<std::size_t>(nodes));
    if (METIS_NodeND(
            &nvtxs, xadj.data(), adj.data(), nullptr, options, forward.data(), inverse.data()) !=
        METIS_OK)
        return false;
    // METIS: A'[i] = A[perm[i]], so perm[new] = old.
    perm.resize(static_cast<std::size_t>(n));
    for (int node = 0; node < nodes; ++node) {
        const int old_node = static_cast<int>(forward[static_cast<std::size_t>(node)]);
        for (int component = 0; component < block; ++component)
            perm[static_cast<std::size_t>(node * block + component)] = old_node * block + component;
    }
    return true;
}
#endif
