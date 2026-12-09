#pragma once

// Supernodal Cholesky (A = L L^T) for the direct solver's scaled SPD systems.
// PETSc's scalar numeric LU is the runtime once Q2 elasticity leaves the small
// demo range: nested dissection fill stays modest, but the kernel never calls
// BLAS. Fundamental supernodes use dpotrf/dtrsm/dsyrk; the triangular solves
// used by iterative refinement reuse the same factor.
//
// A is symmetric 0-based CSR storing both triangles. perm[new_index] = old index.

#include <algorithm>
#include <queue>
#include <utility>
#include <vector>

extern "C" {
void dpotrf_(const char* uplo, const int* n, double* a, const int* lda, int* info);
void dtrsm_(const char* side,
            const char* uplo,
            const char* trans,
            const char* diag,
            const int* m,
            const int* n,
            const double* alpha,
            const double* a,
            const int* lda,
            double* b,
            const int* ldb);
void dgemv_(const char* trans,
            const int* m,
            const int* n,
            const double* alpha,
            const double* a,
            const int* lda,
            const double* x,
            const int* incx,
            const double* beta,
            double* y,
            const int* incy);
void daxpy_(const int* n,
            const double* alpha,
            const double* x,
            const int* incx,
            double* y,
            const int* incy);
void dsyrk_(const char* uplo,
            const char* trans,
            const int* n,
            const int* k,
            const double* alpha,
            const double* a,
            const int* lda,
            const double* beta,
            double* c,
            const int* ldc);
}

namespace chipcae::solve {

class SupernodalSpd {
public:
    bool
    factor(int n, const int* row_ptr, const int* columns, const double* values, const int* perm) {
        n_ = n;
        if (n_ <= 0)
            return true;
        perm_.assign(perm, perm + n_);
        iperm_.assign(static_cast<std::size_t>(n_), 0);
        for (int i = 0; i < n_; ++i)
            iperm_[static_cast<std::size_t>(perm_[i])] = i;
        assemble_upper(row_ptr, columns, values);
        elimination_tree();
        release(upper_);
        column_pattern();
        release(below_);
        find_supernodes();
        release(pattern_);
        scatter_matrix();
        release(lower_);
        return factor_numeric();
    }

    void solve(const double* rhs, double* solution) const {
        std::vector<double> work(static_cast<std::size_t>(n_));
        for (int i = 0; i < n_; ++i)
            work[static_cast<std::size_t>(i)] = rhs[perm_[static_cast<std::size_t>(i)]];
        for (const auto& node : nodes_)
            forward(node, work.data());
        for (int s = static_cast<int>(nodes_.size()) - 1; s >= 0; --s)
            backward(nodes_[static_cast<std::size_t>(s)], work.data());
        for (int i = 0; i < n_; ++i)
            solution[perm_[static_cast<std::size_t>(i)]] = work[static_cast<std::size_t>(i)];
    }

private:
    struct Node {
        int start = 0;
        int width = 0;
        int height = 0;
        std::vector<int> rows;
        std::vector<double> value;
    };

    int n_ = 0;
    std::vector<int> perm_, iperm_, parent_;
    std::vector<std::vector<std::pair<int, double>>> upper_, lower_;
    std::vector<std::vector<int>> below_, pattern_;
    std::vector<Node> nodes_;
    std::vector<int> owner_;
    std::vector<int> row_slot_;
    std::vector<double> schur_;

    template <class T>
    static void release(std::vector<T>& values) {
        std::vector<T>().swap(values);
    }

    void assemble_upper(const int* row_ptr, const int* columns, const double* values) {
        upper_.assign(static_cast<std::size_t>(n_), {});
        lower_.assign(static_cast<std::size_t>(n_), {});
        below_.assign(static_cast<std::size_t>(n_), {});
        std::vector<int> upper_count(static_cast<std::size_t>(n_), 0),
            lower_count(static_cast<std::size_t>(n_), 0);
        for (int row = 0; row < n_; ++row) {
            const int new_row = iperm_[static_cast<std::size_t>(row)];
            for (int p = row_ptr[row]; p < row_ptr[row + 1]; ++p) {
                const int new_col = iperm_[static_cast<std::size_t>(columns[p])];
                if (new_row <= new_col)
                    ++upper_count[static_cast<std::size_t>(new_col)];
                if (new_row >= new_col)
                    ++lower_count[static_cast<std::size_t>(new_col)];
            }
        }
        for (int column = 0; column < n_; ++column) {
            upper_[static_cast<std::size_t>(column)].reserve(
                static_cast<std::size_t>(upper_count[static_cast<std::size_t>(column)]));
            lower_[static_cast<std::size_t>(column)].reserve(
                static_cast<std::size_t>(lower_count[static_cast<std::size_t>(column)]));
        }
        for (int row = 0; row < n_; ++row) {
            const int new_row = iperm_[static_cast<std::size_t>(row)];
            for (int p = row_ptr[row]; p < row_ptr[row + 1]; ++p) {
                const int new_col = iperm_[static_cast<std::size_t>(columns[p])];
                // Both triangles are stored. Keep one copy of each unordered pair.
                if (new_row <= new_col)
                    upper_[static_cast<std::size_t>(new_col)].push_back({new_row, values[p]});
                if (new_row >= new_col)
                    lower_[static_cast<std::size_t>(new_col)].push_back({new_row, values[p]});
            }
        }
        for (int column = 0; column < n_; ++column) {
            auto& entries = upper_[static_cast<std::size_t>(column)];
            std::sort(
                entries.begin(), entries.end(), [](auto a, auto b) { return a.first < b.first; });
            std::size_t kept = 0;
            for (std::size_t i = 0; i < entries.size();) {
                const int row = entries[i].first;
                double sum = 0.;
                for (; i < entries.size() && entries[i].first == row; ++i)
                    sum += entries[i].second;
                entries[kept++] = {row, sum};
            }
            entries.resize(kept);
            auto& lower = lower_[static_cast<std::size_t>(column)];
            std::sort(lower.begin(), lower.end(), [](auto a, auto b) { return a.first < b.first; });
            std::size_t kept_lower = 0;
            for (std::size_t i = 0; i < lower.size();) {
                const int row = lower[i].first;
                double sum = 0.;
                for (; i < lower.size() && lower[i].first == row; ++i)
                    sum += lower[i].second;
                lower[kept_lower++] = {row, sum};
                if (row > column)
                    below_[static_cast<std::size_t>(column)].push_back(row);
            }
            lower.resize(kept_lower);
        }
    }

    void elimination_tree() {
        parent_.assign(static_cast<std::size_t>(n_), -1);
        std::vector<int> ancestor(static_cast<std::size_t>(n_), -1);
        for (int column = 0; column < n_; ++column) {
            for (const auto& entry : upper_[static_cast<std::size_t>(column)]) {
                int row = entry.first;
                if (row >= column)
                    continue;
                while (row != -1 && row < column) {
                    const int next = ancestor[static_cast<std::size_t>(row)];
                    ancestor[static_cast<std::size_t>(row)] = column;
                    if (next == -1) {
                        parent_[static_cast<std::size_t>(row)] = column;
                        break;
                    }
                    row = next;
                }
            }
        }
    }

    void column_pattern() {
        pattern_.assign(static_cast<std::size_t>(n_), {});
        std::vector<std::vector<int>> children(static_cast<std::size_t>(n_));
        for (int column = 0; column < n_; ++column)
            if (parent_[static_cast<std::size_t>(column)] >= 0)
                children[static_cast<std::size_t>(parent_[static_cast<std::size_t>(column)])]
                    .push_back(column);
        // Child patterns and the original lower triangle are sorted. A k-way merge
        // writes the sorted column pattern without a hash mark or a fresh sort.
        struct Cursor {
            const int* it = nullptr;
            const int* end = nullptr;
            bool operator>(const Cursor& other) const { return *it > *other.it; }
        };
        for (int column = 0; column < n_; ++column) {
            std::priority_queue<Cursor, std::vector<Cursor>, std::greater<Cursor>> heap;
            std::size_t need = 1;
            auto push_range = [&](const std::vector<int>& rows) {
                const auto first = std::upper_bound(rows.begin(), rows.end(), column);
                if (first == rows.end())
                    return;
                need += static_cast<std::size_t>(rows.end() - first);
                heap.push(Cursor{&*first, rows.data() + rows.size()});
            };
            push_range(below_[static_cast<std::size_t>(column)]);
            for (int child : children[static_cast<std::size_t>(column)])
                push_range(pattern_[static_cast<std::size_t>(child)]);
            auto& rows = pattern_[static_cast<std::size_t>(column)];
            rows.reserve(need);
            rows.push_back(column);
            while (!heap.empty()) {
                auto cursor = heap.top();
                heap.pop();
                const int row = *cursor.it;
                if (rows.back() != row)
                    rows.push_back(row);
                ++cursor.it;
                if (cursor.it != cursor.end)
                    heap.push(cursor);
            }
        }
    }

    void find_supernodes() {
        owner_.assign(static_cast<std::size_t>(n_), 0);
        for (int column = 0; column < n_;) {
            int end = column + 1;
            while (end < n_ && parent_[static_cast<std::size_t>(end - 1)] == end) {
                const auto& previous = pattern_[static_cast<std::size_t>(end - 1)];
                const auto& current = pattern_[static_cast<std::size_t>(end)];
                if (previous.size() != current.size() + 1 || previous.empty() ||
                    previous[0] != end - 1)
                    break;
                bool same = true;
                for (std::size_t i = 0; i < current.size(); ++i)
                    if (previous[i + 1] != current[i]) {
                        same = false;
                        break;
                    }
                if (!same)
                    break;
                ++end;
            }
            Node node;
            node.start = column;
            node.rows = pattern_[static_cast<std::size_t>(column)];
            node.width = end - column;
            node.height = static_cast<int>(node.rows.size());
            bool pivot_ok = node.height >= node.width;
            for (int i = 0; i < node.width && pivot_ok; ++i)
                pivot_ok = node.rows[static_cast<std::size_t>(i)] == column + i;
            if (!pivot_ok) {
                end = column + 1;
                node.width = 1;
                node.rows = pattern_[static_cast<std::size_t>(column)];
                node.height = static_cast<int>(node.rows.size());
            }
            node.value.assign(static_cast<std::size_t>(node.height * node.width), 0.);
            const int id = static_cast<int>(nodes_.size());
            for (int j = column; j < end; ++j)
                owner_[static_cast<std::size_t>(j)] = id;
            nodes_.push_back(std::move(node));
            column = end;
        }
    }

    void scatter_matrix() {
        if (row_slot_.size() != static_cast<std::size_t>(n_))
            row_slot_.assign(static_cast<std::size_t>(n_), -1);
        for (auto& node : nodes_) {
            for (int i = 0; i < node.height; ++i)
                row_slot_[static_cast<std::size_t>(node.rows[static_cast<std::size_t>(i)])] = i;
            for (int local = 0; local < node.width; ++local) {
                const int column = node.start + local;
                for (const auto& entry : lower_[static_cast<std::size_t>(column)]) {
                    const int slot = row_slot_[static_cast<std::size_t>(entry.first)];
                    if (slot >= 0)
                        node.value[static_cast<std::size_t>(local * node.height + slot)] +=
                            entry.second;
                }
            }
            for (int i = 0; i < node.height; ++i)
                row_slot_[static_cast<std::size_t>(node.rows[static_cast<std::size_t>(i)])] = -1;
        }
    }

    bool factor_numeric() {
        for (auto& node : nodes_) {
            if (!factor_panel(node))
                return false;
            subtract_schur(node);
        }
        return true;
    }

    static bool factor_panel(Node& node) {
        int info = 0;
        const char lower = 'L';
        dpotrf_(&lower, &node.width, node.value.data(), &node.height, &info);
        if (info != 0)
            return false;
        const int below = node.height - node.width;
        if (below > 0) {
            const char side = 'R', uplo = 'L', trans = 'T', diag = 'N';
            const double alpha = 1.;
            dtrsm_(&side,
                   &uplo,
                   &trans,
                   &diag,
                   &below,
                   &node.width,
                   &alpha,
                   node.value.data(),
                   &node.height,
                   node.value.data() + node.width,
                   &node.height);
        }
        return true;
    }

    void subtract_schur(const Node& node) {
        const int below = node.height - node.width;
        if (below <= 0)
            return;
        const char uplo = 'L', trans = 'N';
        const double alpha = 1., beta = 0.;
        const auto schur_n = static_cast<std::size_t>(below) * static_cast<std::size_t>(below);
        if (schur_.size() < schur_n)
            schur_.resize(schur_n);
        // Lower triangle of L21 L21^T. The scatter below reads only that triangle,
        // so the unused upper half is left uninitialized.
        dsyrk_(&uplo,
               &trans,
               &below,
               &node.width,
               &alpha,
               node.value.data() + node.width,
               &node.height,
               &beta,
               schur_.data(),
               &below);
        // One dense row map per destination supernode. The previous binary search
        // over each destination column dominated numeric time (n=181743: 5.8e8 pairs).
        std::vector<int> seen(nodes_.size(), 0);
        std::vector<int> dests;
        dests.reserve(64);
        for (int col = 0; col < below; ++col) {
            const int id = owner_[static_cast<std::size_t>(
                node.rows[static_cast<std::size_t>(node.width + col)])];
            if (!seen[static_cast<std::size_t>(id)]) {
                seen[static_cast<std::size_t>(id)] = 1;
                dests.push_back(id);
            }
        }
        if (row_slot_.size() != static_cast<std::size_t>(n_))
            row_slot_.assign(static_cast<std::size_t>(n_), -1);
        for (int id : dests) {
            Node& dest = nodes_[static_cast<std::size_t>(id)];
            for (int i = 0; i < dest.height; ++i)
                row_slot_[static_cast<std::size_t>(dest.rows[static_cast<std::size_t>(i)])] = i;
            const int head = node.rows[static_cast<std::size_t>(node.width)];
            const int slot_base = row_slot_[static_cast<std::size_t>(head)];
            bool aligned = slot_base >= 0 && slot_base + below <= dest.height;
            for (int k = 0; k < below && aligned; ++k)
                aligned = dest.rows[static_cast<std::size_t>(slot_base + k)] ==
                          node.rows[static_cast<std::size_t>(node.width + k)];
            if (aligned) {
                const double minus = -1.;
                const int one = 1;
                for (int col = 0; col < below; ++col) {
                    const int global_col = node.rows[static_cast<std::size_t>(node.width + col)];
                    if (owner_[static_cast<std::size_t>(global_col)] != id)
                        continue;
                    const int count = below - col;
                    double* column = dest.value.data() +
                                     static_cast<std::size_t>(
                                         (global_col - dest.start) * dest.height + slot_base + col);
                    daxpy_(&count,
                           &minus,
                           schur_.data() + static_cast<std::size_t>(col * below + col),
                           &one,
                           column,
                           &one);
                }
            } else {
                for (int col = 0; col < below; ++col) {
                    const int global_col = node.rows[static_cast<std::size_t>(node.width + col)];
                    if (owner_[static_cast<std::size_t>(global_col)] != id)
                        continue;
                    double* column =
                        dest.value.data() +
                        static_cast<std::size_t>((global_col - dest.start) * dest.height);
                    const double* schur_col = schur_.data() + static_cast<std::size_t>(col * below);
                    for (int row = col; row < below; ++row) {
                        const int slot = row_slot_[static_cast<std::size_t>(
                            node.rows[static_cast<std::size_t>(node.width + row)])];
                        if (slot >= 0)
                            column[slot] -= schur_col[row];
                    }
                }
            }
            for (int i = 0; i < dest.height; ++i)
                row_slot_[static_cast<std::size_t>(dest.rows[static_cast<std::size_t>(i)])] = -1;
        }
    }

    static void forward(const Node& node, double* unknown) {
        const int w = node.width;
        const int below = node.height - w;
        const char side = 'L', uplo = 'L', trans = 'N', diag = 'N';
        const double alpha = 1.;
        const int one = 1;
        dtrsm_(&side,
               &uplo,
               &trans,
               &diag,
               &w,
               &one,
               &alpha,
               node.value.data(),
               &node.height,
               unknown + node.start,
               &w);
        if (below <= 0)
            return;
        std::vector<double> tail(static_cast<std::size_t>(below), 0.);
        const double minus = -1., beta = 0.;
        dgemv_(&trans,
               &below,
               &w,
               &minus,
               node.value.data() + w,
               &node.height,
               unknown + node.start,
               &one,
               &beta,
               tail.data(),
               &one);
        for (int i = 0; i < below; ++i)
            unknown[node.rows[static_cast<std::size_t>(w + i)]] +=
                tail[static_cast<std::size_t>(i)];
    }

    static void backward(const Node& node, double* unknown) {
        const int w = node.width;
        const int below = node.height - w;
        const int one = 1;
        if (below > 0) {
            std::vector<double> tail(static_cast<std::size_t>(below));
            for (int i = 0; i < below; ++i)
                tail[static_cast<std::size_t>(i)] =
                    unknown[node.rows[static_cast<std::size_t>(w + i)]];
            const char trans = 'T';
            const double minus = -1., beta = 1.;
            dgemv_(&trans,
                   &below,
                   &w,
                   &minus,
                   node.value.data() + w,
                   &node.height,
                   tail.data(),
                   &one,
                   &beta,
                   unknown + node.start,
                   &one);
        }
        const char side = 'L', uplo = 'L', trans = 'T', diag = 'N';
        const double alpha = 1.;
        dtrsm_(&side,
               &uplo,
               &trans,
               &diag,
               &w,
               &one,
               &alpha,
               node.value.data(),
               &node.height,
               unknown + node.start,
               &w);
    }
};

} // namespace chipcae::solve
