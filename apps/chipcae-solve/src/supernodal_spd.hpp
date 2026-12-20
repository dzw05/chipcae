#pragma once

// Supernodal Cholesky (A = L L^T) for the direct solver's scaled SPD systems.
// PETSc's scalar numeric LU is the runtime once Q2 elasticity leaves the small
// demo range: nested dissection fill stays modest, but the kernel never calls
// BLAS. Fundamental supernodes use dpotrf/dtrsm/dsyrk; the triangular solves
// used by iterative refinement reuse the same factor.
//
// A is symmetric 0-based CSR storing both triangles. perm[new_index] = old index.

#include <algorithm>
#include <cstdint>
#include <limits>
#include <petscblaslapack.h>
#include <queue>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// Cylinder n=8 is 46131 DOFs and scalar LU numeric is about 10s. The
// cut-pipeline demo stays at 7803 mechanical / 2601 thermal DOFs and must keep
// PETSc LU rounding. 8000 is the gap between those two.
inline constexpr int kSupernodalMinOrder = 8000;

inline std::string format_direct_backend_event(std::string_view backend,
                                               std::string_view reason,
                                               int n,
                                               std::int64_t factor_nnz,
                                               std::int64_t peak_bytes) {
    std::ostringstream line;
    line << "direct backend=" << backend << " reason=" << reason << " N=" << n
         << " factor_nnz=" << factor_nnz << " peak_bytes=" << peak_bytes;
    return line.str();
}

namespace chipcae::solve {

class SupernodalSpd {
public:
    static_assert(std::is_same_v<PetscScalar, double>);

    // Empty when the last factor() succeeded. Otherwise not_positive_definite,
    // memory_limit, or dimension_overflow.
    const char* reject_reason() const { return reject_; }
    std::int64_t factor_nnz() const { return factor_nnz_; }
    std::int64_t peak_bytes() const { return peak_bytes_; }

    bool
    factor(int n, const int* row_ptr, const int* columns, const double* values, const int* perm) {
        reject_ = "";
        factor_nnz_ = 0;
        peak_bytes_ = 0;
        seen_clock_ = 1;
        n_ = n;
        if (n_ <= 0)
            return true;
        perm_.assign(perm, perm + n_);
        iperm_.assign(static_cast<std::size_t>(n_), 0);
        for (int i = 0; i < n_; ++i)
            iperm_[static_cast<std::size_t>(perm_[i])] = i;
        assemble_upper(row_ptr, columns);
        elimination_tree();
        release(upper_);
        column_pattern();
        find_supernodes();
        release(pattern_);
        scatter_matrix(values);
        release(lower_);
        if (reject_ != nullptr && reject_[0] != '\0')
            return false;
        note_peak();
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
    std::vector<std::vector<int>> upper_, pattern_;
    // Sorted (permuted row, original CSR offset), without a second value array.
    std::vector<std::vector<std::pair<int, int>>> lower_;
    std::vector<Node> nodes_;
    std::vector<int> owner_;
    std::vector<int> row_slot_;
    std::vector<int> seen_stamp_;
    int seen_clock_ = 1;
    std::vector<double> schur_;
    const char* reject_ = "";
    std::int64_t factor_nnz_ = 0;
    std::int64_t peak_bytes_ = 0;

    static bool fits_blas(int value, PetscBLASInt& out) {
        if (!std::in_range<PetscBLASInt>(value))
            return false;
        out = static_cast<PetscBLASInt>(value);
        return true;
    }

    // height * width in size_t. False when the product does not fit.
    static bool panel_count(int height, int width, std::size_t& count) {
        if (height < 0 || width < 0)
            return false;
        const auto h = static_cast<std::size_t>(height);
        const auto w = static_cast<std::size_t>(width);
        if (w != 0 && h > std::numeric_limits<std::size_t>::max() / w)
            return false;
        count = h * w;
        return true;
    }

    void note_peak() {
        std::size_t bytes = schur_.capacity() * sizeof(double);
        for (const auto& node : nodes_)
            bytes += node.value.capacity() * sizeof(double) + node.rows.capacity() * sizeof(int);
        if (bytes > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max()))
            peak_bytes_ = std::numeric_limits<std::int64_t>::max();
        else
            peak_bytes_ = std::max(peak_bytes_, static_cast<std::int64_t>(bytes));
    }

    // One Schur triangle above this is refused so a bad ordering cannot allocate
    // without bound. 2 GiB holds a below of about 16384.
    static constexpr std::size_t kSchurByteCap = std::size_t{2} << 30;

    template <class T>
    static void release(std::vector<T>& values) {
        std::vector<T>().swap(values);
    }

    void assemble_upper(const int* row_ptr, const int* columns) {
        upper_.assign(static_cast<std::size_t>(n_), {});
        lower_.assign(static_cast<std::size_t>(n_), {});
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
                    upper_[static_cast<std::size_t>(new_col)].push_back(new_row);
                if (new_row >= new_col)
                    lower_[static_cast<std::size_t>(new_col)].push_back({new_row, p});
            }
        }
        for (int column = 0; column < n_; ++column) {
            auto& entries = upper_[static_cast<std::size_t>(column)];
            std::sort(entries.begin(), entries.end());
            entries.erase(std::unique(entries.begin(), entries.end()), entries.end());
            auto& lower = lower_[static_cast<std::size_t>(column)];
            // Insertion order and the row-only comparison match the former
            // (row, value) sort, including its order among duplicate rows.
            std::sort(lower.begin(), lower.end(), [](auto a, auto b) { return a.first < b.first; });
        }
    }

    void elimination_tree() {
        parent_.assign(static_cast<std::size_t>(n_), -1);
        std::vector<int> ancestor(static_cast<std::size_t>(n_), -1);
        for (int column = 0; column < n_; ++column) {
            for (int row : upper_[static_cast<std::size_t>(column)]) {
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
            const std::pair<int, int>* ref = nullptr;
            const std::pair<int, int>* ref_end = nullptr;
            int row() const { return ref ? ref->first : *it; }
            bool advance() {
                if (ref)
                    return ++ref != ref_end;
                return ++it != end;
            }
            bool operator>(const Cursor& other) const { return row() > other.row(); }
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
            const auto& lower = lower_[static_cast<std::size_t>(column)];
            const auto first = std::upper_bound(
                lower.begin(), lower.end(), column, [](int row, const auto& entry) {
                    return row < entry.first;
                });
            if (first != lower.end()) {
                need += static_cast<std::size_t>(lower.end() - first);
                heap.push(Cursor{nullptr, nullptr, &*first, lower.data() + lower.size()});
            }
            for (int child : children[static_cast<std::size_t>(column)])
                push_range(pattern_[static_cast<std::size_t>(child)]);
            auto& rows = pattern_[static_cast<std::size_t>(column)];
            rows.reserve(need);
            rows.push_back(column);
            while (!heap.empty()) {
                auto cursor = heap.top();
                heap.pop();
                const int row = cursor.row();
                if (rows.back() != row)
                    rows.push_back(row);
                if (cursor.advance())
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
            std::size_t entries = 0;
            if (!panel_count(node.height, node.width, entries)) {
                reject_ = "dimension_overflow";
                return;
            }
            node.value.assign(entries, 0.);
            if (factor_nnz_ >
                std::numeric_limits<std::int64_t>::max() - static_cast<std::int64_t>(entries))
                factor_nnz_ = std::numeric_limits<std::int64_t>::max();
            else
                factor_nnz_ += static_cast<std::int64_t>(entries);
            const int id = static_cast<int>(nodes_.size());
            for (int j = column; j < end; ++j)
                owner_[static_cast<std::size_t>(j)] = id;
            nodes_.push_back(std::move(node));
            column = end;
        }
    }

    void scatter_matrix(const double* values) {
        if (row_slot_.size() != static_cast<std::size_t>(n_))
            row_slot_.assign(static_cast<std::size_t>(n_), -1);
        for (auto& node : nodes_) {
            for (int i = 0; i < node.height; ++i)
                row_slot_[static_cast<std::size_t>(node.rows[static_cast<std::size_t>(i)])] = i;
            for (int local = 0; local < node.width; ++local) {
                const int column = node.start + local;
                const auto& entries = lower_[static_cast<std::size_t>(column)];
                for (std::size_t i = 0; i < entries.size();) {
                    const int row = entries[i].first;
                    // Preserve the old duplicate reduction from 0.0, followed
                    // by one scatter, in the same node/column/row order.
                    double sum = 0.;
                    for (; i < entries.size() && entries[i].first == row; ++i)
                        sum += values[entries[i].second];
                    const int slot = row_slot_[static_cast<std::size_t>(row)];
                    if (slot >= 0) {
                        const auto index = static_cast<std::size_t>(local) *
                                               static_cast<std::size_t>(node.height) +
                                           static_cast<std::size_t>(slot);
                        node.value[index] += sum;
                    }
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
            if (reject_ != nullptr && reject_[0] != '\0')
                return false;
        }
        note_peak();
        return true;
    }

    bool factor_panel(Node& node) {
        PetscBLASInt width = 0, height = 0, info = 0;
        if (!fits_blas(node.width, width) || !fits_blas(node.height, height)) {
            reject_ = "dimension_overflow";
            return false;
        }
        const char lower = 'L';
        LAPACKpotrf_(&lower, &width, node.value.data(), &height, &info);
        if (info != 0) {
            reject_ = info > 0 ? "not_positive_definite" : "dimension_overflow";
            return false;
        }
        const int below_i = node.height - node.width;
        if (below_i > 0) {
            PetscBLASInt below = 0;
            if (!fits_blas(below_i, below)) {
                reject_ = "dimension_overflow";
                return false;
            }
            const char side = 'R', uplo = 'L', trans = 'T', diag = 'N';
            const double alpha = 1.;
            BLAStrsm_(&side,
                      &uplo,
                      &trans,
                      &diag,
                      &below,
                      &width,
                      &alpha,
                      node.value.data(),
                      &height,
                      node.value.data() + node.width,
                      &height);
        }
        return true;
    }

    void subtract_schur(const Node& node) {
        const int below = node.height - node.width;
        if (below <= 0)
            return;
        const char uplo = 'L', trans = 'N';
        const double alpha = 1., beta = 0.;
        const auto below_u = static_cast<std::size_t>(below);
        if (below_u > std::numeric_limits<std::size_t>::max() / below_u) {
            reject_ = "dimension_overflow";
            return;
        }
        const auto schur_n = below_u * below_u;
        if (schur_n > kSchurByteCap / sizeof(double)) {
            reject_ = "memory_limit";
            return;
        }
        if (schur_.size() < schur_n)
            schur_.resize(schur_n);
        note_peak();
        // Lower triangle of L21 L21^T. The scatter below reads only that triangle,
        // so the unused upper half is left uninitialized.
        PetscBLASInt below_b = 0, width_b = 0, height_b = 0;
        if (!fits_blas(below, below_b) || !fits_blas(node.width, width_b) ||
            !fits_blas(node.height, height_b)) {
            reject_ = "dimension_overflow";
            return;
        }
        BLASsyrk_(&uplo,
                  &trans,
                  &below_b,
                  &width_b,
                  &alpha,
                  node.value.data() + node.width,
                  &height_b,
                  &beta,
                  schur_.data(),
                  &below_b);
        // Reused stamp of which destination supernodes this update touches.
        // Allocating a fresh zeroed array per supernode was quadratic in the
        // supernode count.
        if (seen_stamp_.size() != nodes_.size())
            seen_stamp_.assign(nodes_.size(), 0);
        if (seen_clock_ == std::numeric_limits<int>::max()) {
            std::fill(seen_stamp_.begin(), seen_stamp_.end(), 0);
            seen_clock_ = 1;
        }
        const int stamp = seen_clock_++;
        std::vector<int> dests;
        dests.reserve(64);
        for (int col = 0; col < below; ++col) {
            const int id = owner_[static_cast<std::size_t>(
                node.rows[static_cast<std::size_t>(node.width + col)])];
            if (seen_stamp_[static_cast<std::size_t>(id)] != stamp) {
                seen_stamp_[static_cast<std::size_t>(id)] = stamp;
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
                const PetscBLASInt one = 1;
                for (int col = 0; col < below; ++col) {
                    const int global_col = node.rows[static_cast<std::size_t>(node.width + col)];
                    if (owner_[static_cast<std::size_t>(global_col)] != id)
                        continue;
                    const int count_i = below - col;
                    PetscBLASInt count = 0;
                    if (!fits_blas(count_i, count)) {
                        reject_ = "dimension_overflow";
                        return;
                    }
                    const auto col_u = static_cast<std::size_t>(col);
                    const auto slot = static_cast<std::size_t>(slot_base) + col_u;
                    double* column =
                        dest.value.data() + (static_cast<std::size_t>(global_col - dest.start) *
                                                 static_cast<std::size_t>(dest.height) +
                                             slot);
                    BLASaxpy_(&count,
                              &minus,
                              schur_.data() + (col_u * below_u + col_u),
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
                        dest.value.data() + static_cast<std::size_t>(global_col - dest.start) *
                                                static_cast<std::size_t>(dest.height);
                    const double* schur_col =
                        schur_.data() + static_cast<std::size_t>(col) * below_u;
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
        const PetscBLASInt w = node.width;
        const PetscBLASInt height = node.height;
        const PetscBLASInt below = node.height - node.width;
        const char side = 'L', uplo = 'L', trans = 'N', diag = 'N';
        const double alpha = 1.;
        const PetscBLASInt one = 1;
        BLAStrsm_(&side,
                  &uplo,
                  &trans,
                  &diag,
                  &w,
                  &one,
                  &alpha,
                  node.value.data(),
                  &height,
                  unknown + node.start,
                  &w);
        if (below <= 0)
            return;
        std::vector<double> tail(static_cast<std::size_t>(below), 0.);
        const double minus = -1., beta = 0.;
        BLASgemv_(&trans,
                  &below,
                  &w,
                  &minus,
                  node.value.data() + node.width,
                  &height,
                  unknown + node.start,
                  &one,
                  &beta,
                  tail.data(),
                  &one);
        for (int i = 0; i < below; ++i)
            unknown[node.rows[static_cast<std::size_t>(node.width + i)]] +=
                tail[static_cast<std::size_t>(i)];
    }

    static void backward(const Node& node, double* unknown) {
        const PetscBLASInt w = node.width;
        const PetscBLASInt height = node.height;
        const PetscBLASInt below = node.height - node.width;
        const PetscBLASInt one = 1;
        if (below > 0) {
            std::vector<double> tail(static_cast<std::size_t>(below));
            for (int i = 0; i < below; ++i)
                tail[static_cast<std::size_t>(i)] =
                    unknown[node.rows[static_cast<std::size_t>(node.width + i)]];
            const char trans = 'T';
            const double minus = -1., beta = 1.;
            BLASgemv_(&trans,
                      &below,
                      &w,
                      &minus,
                      node.value.data() + node.width,
                      &height,
                      tail.data(),
                      &one,
                      &beta,
                      unknown + node.start,
                      &one);
        }
        const char side = 'L', uplo = 'L', trans = 'T', diag = 'N';
        const double alpha = 1.;
        BLAStrsm_(&side,
                  &uplo,
                  &trans,
                  &diag,
                  &w,
                  &one,
                  &alpha,
                  node.value.data(),
                  &height,
                  unknown + node.start,
                  &w);
    }
};

} // namespace chipcae::solve
