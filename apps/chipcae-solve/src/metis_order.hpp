#pragma once

// Nested-dissection order shared by the product solver and its tests.
// Without MFEM_USE_METIS the product uses PETSc's own ND instead.

#include <algorithm>
#include <vector>

#if defined(MFEM_USE_METIS)
#include <metis.h>
#endif

inline bool spot_symmetric(int n, const int* row_ptr, const int* columns, const double* values) {
    int checked = 0;
    for (int row = 0; row < n && checked < 32; ++row) {
        for (int p = row_ptr[row]; p < row_ptr[row + 1] && checked < 32; ++p) {
            const int column = columns[p];
            if (column <= row)
                continue;
            const double above = values[p];
            double below = 0;
            bool found = false;
            for (int q = row_ptr[column]; q < row_ptr[column + 1]; ++q)
                if (columns[q] == row) {
                    below = values[q];
                    found = true;
                    break;
                }
            if (!found)
                return false;
            const double scale = std::max(std::abs(above), std::abs(below));
            if (scale > 0 && std::abs(above - below) > 1e-8 * scale)
                return false;
            ++checked;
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
