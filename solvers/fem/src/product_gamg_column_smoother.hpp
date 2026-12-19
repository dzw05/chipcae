#pragma once

#include "batched_dense_lu.hpp"
#include "chipcae/solvers/fem/product_thermoelastic.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <exception>
#include <iterator>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <petscksp.h>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace chipcae::solvers::fem::product::internal {

struct ColumnPartition {
    std::vector<IS> blocks;
    PetscInt begin{}, end{};
    std::size_t split_columns{};
    const char* inapplicable{};

    ColumnPartition() = default;
    ColumnPartition(const ColumnPartition&) = delete;
    ColumnPartition(ColumnPartition&&) = default;
    ~ColumnPartition() {
        for (auto& block : blocks)
            ISDestroy(&block);
    }
};

namespace column {
using Components = std::map<std::size_t, std::vector<std::size_t>>;
using Indices = std::vector<std::size_t>;
inline constexpr char shell_name[] = "Hex27 thickness columns";

inline void check(PetscErrorCode code, const char* operation) {
    if (code) {
        const char* message{};
        PetscErrorMessage(code, &message, nullptr);
        throw std::runtime_error(std::string(operation) + " PETSc error " + std::to_string(code) +
                                 " " + (message ? message : ""));
    }
}

template <class To, class From>
To index(From value) {
    if (!std::in_range<To>(value))
        throw std::overflow_error("column index overflow");
    return static_cast<To>(value);
}

// Use 2^38 bins per unit up to 1, then per octave [2^k,2^(k+1)). Adjacent octaves
// share a boundary. Even at its narrowest the bin width is greater than the
// representative's tolerance, so a match is in this bin or a direct neighbor.
inline std::int64_t bin(double x) {
    constexpr std::int64_t scale = 1LL << 38;
    const auto magnitude = std::abs(x);
    if (magnitude < 1)
        return static_cast<std::int64_t>(x * scale);
    int exponent{};
    const double fraction = std::frexp(magnitude, &exponent);
    const auto id = (exponent - 1) * scale + static_cast<std::int64_t>(fraction * (2 * scale));
    return x < 0 ? -id : id;
}

inline Indices component_ids(const Components& components, std::size_t count) {
    Indices ids(count);
    for (const auto& [id, members] : components)
        for (auto n : members)
            ids.at(n) = id;
    return ids;
}

inline std::vector<Indices> group(std::span<const Point> nodes,
                                  std::span<const std::size_t> masters,
                                  const Indices& component) {
    using Bucket = std::tuple<std::size_t, std::int64_t, std::int64_t>;
    std::map<Bucket, Indices> buckets;
    std::vector<Indices> columns;
    std::vector<bool> seen(nodes.size());
    // A repeated visit consumes no equations. Number the first occurrences
    // consecutively, just as the product assembler numbers its unique masters.
    Indices numbered;
    numbered.reserve(masters.size());
    auto matches = [](double value, double representative) {
        return std::abs(value - representative) <= 1e-12 * std::max(1., std::abs(representative));
    };
    for (std::size_t visit = 0; visit < masters.size(); ++visit) {
        const auto master = masters[visit];
        if (seen.at(master))
            continue;
        seen[master] = true;
        const auto n = numbered.size();
        numbered.push_back(master);
        const auto body = component[visit];
        const auto& p = nodes[master];
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]))
            throw std::invalid_argument("nonfinite column coordinates");
        const auto x = bin(p[0]), y = bin(p[1]);
        auto selected = columns.size();
        for (auto i = x - 1; i <= x + 1; ++i)
            for (auto j = y - 1; j <= y + 1; ++j) {
                auto it = buckets.find({body, i, j});
                if (it == buckets.end())
                    continue;
                for (auto id : it->second) {
                    const auto& rep = nodes[numbered[columns[id].front()]];
                    if (id < selected && matches(p[0], rep[0]) && matches(p[1], rep[1]))
                        selected = id;
                }
            }
        if (selected == columns.size()) {
            buckets[{body, x, y}].push_back(selected);
            columns.emplace_back();
        }
        columns[selected].push_back(n);
    }
    for (auto& members : columns)
        std::sort(members.begin(), members.end(), [&](auto i, auto j) {
            return std::tie(nodes[numbered[i]][2], i) < std::tie(nodes[numbered[j]][2], j);
        });
    return columns;
}

inline ColumnPartition
intersect(const std::vector<Indices>& columns, PetscInt begin, PetscInt end) {
    ColumnPartition result;
    result.begin = begin;
    result.end = end;
    std::vector<PetscInt> rows;
    for (const auto& members : columns) {
        rows.clear();
        for (auto n : members) {
            if (n > (std::numeric_limits<PetscInt>::max() - 2) / 3)
                throw std::overflow_error("column DOF overflow");
            for (PetscInt d = 0; d < 3; ++d) {
                const auto row = 3 * static_cast<PetscInt>(n) + d;
                if (row >= begin && row < end)
                    rows.push_back(row);
            }
        }
        if (rows.empty())
            continue;
        if (rows.size() != 3 * members.size())
            ++result.split_columns;
        // An IS describes a local list of global rows, including essential unit rows.
        auto& block = result.blocks.emplace_back(nullptr);
        check(ISCreateGeneral(PETSC_COMM_SELF,
                              index<PetscInt>(rows.size()),
                              rows.data(),
                              PETSC_COPY_VALUES,
                              &block),
              "ISCreateGeneral");
    }
    return result;
}

inline ColumnPartition skip(const char* why) {
    ColumnPartition result;
    result.inapplicable = why;
    return result;
}
} // namespace column

inline ColumnPartition group_columns(std::span<const Point> nodes,
                                     std::span<const std::size_t> masters,
                                     const column::Components& components,
                                     PetscInt begin,
                                     PetscInt end) {
    const auto ids = column::component_ids(components, masters.size());
    return column::intersect(column::group(nodes, masters, ids), begin, end);
}

inline ColumnPartition build_columns(Mat a,
                                     const Problem& problem,
                                     const Result& result,
                                     std::span<const std::size_t> masters,
                                     const column::Components& components) {
    // geometry() has already checked every Hex27 box, and trace assembly rejects
    // hanging faces. Without slaves the full-node and master indices coincide.
    if (std::any_of(problem.cells.begin(), problem.cells.end(), [](const Cell& c) {
            return c.kind != Kind::Hex27;
        }))
        return column::skip("non_hex27");
    if (masters.size() != result.nodes.size())
        return column::skip("trace_constraints");
    const auto ids = column::component_ids(components, masters.size());
    using Interval = std::pair<double, double>;
    using Footprint = std::array<double, 4>;
    std::map<std::size_t, std::map<Interval, std::set<Footprint>>> layers;
    // The finest PC covers the whole mesh. Require z to be thin relative to
    // both in-plane axes in every cell. The 4:1 disconnected stacks are the
    // least anisotropic supported case (16:1 squared gradient scaling).
    constexpr double min_thickness_aspect_ratio = 4.0;
    for (std::size_t i = 0; i < problem.cells.size(); ++i) {
        const auto& c = problem.cells[i];
        const auto& xy = c.footprint;
        const double dx = xy[2][0] - xy[0][0], dy = xy[2][1] - xy[0][1];
        if (std::min(dx, dy) < min_thickness_aspect_ratio * (c.z1 - c.z0))
            return column::skip("not_thin");
        auto& layer = layers[ids[result.cell_nodes[i].front()]][{c.z0, c.z1}];
        if (!layer.insert({xy[0][0], xy[0][1], xy[2][0], xy[2][1]}).second)
            return column::skip("duplicate_footprint");
    }
    for (const auto& layer : layers) {
        const auto& stack = layer.second;
        auto previous = stack.begin();
        for (auto it = std::next(previous); it != stack.end(); ++it) {
            // Exact interface keys match the assembler's point identity.
            if (previous->first.second != it->first.first || previous->second != it->second)
                return column::skip("irregular_extrusion");
            previous = it;
        }
    }
    // Repeated Q2 footprints supply two more distinct heights per interval.
    // Reject merged planar sites or a missing interface before clipping by ownership.
    const auto columns = column::group(result.nodes, masters, ids);
    for (const auto& members : columns) {
        const auto& stack = layers.at(ids[members.front()]);
        if (members.size() != 2 * stack.size() + 1)
            return column::skip("incomplete_column");
        for (std::size_t i = 1; i < members.size(); ++i)
            if (!(result.nodes[masters[members[i - 1]]][2] < result.nodes[masters[members[i]]][2]))
                return column::skip("ambiguous_column");
    }
    PetscInt begin{}, end{};
    column::check(MatGetOwnershipRange(a, &begin, &end), "MatGetOwnershipRange");
    return column::intersect(columns, begin, end);
}

namespace column {
// Each nonempty intersection I contributes R_I^T A[I,I]^{-1} R_I, with no
// overlap or remote rows. Both Chebyshev sweeps share this one set of factors.
struct Context {
    ColumnPartition partition;
    chipcae::fem::detail::BatchedDenseLU factors;
    Indices gather;
    std::vector<double> work;
    std::exception_ptr failure;

    Context(Mat a, ColumnPartition columns) : partition(std::move(columns)) {
        const auto& p = partition;
        PetscInt begin{}, end{};
        check(MatGetOwnershipRange(a, &begin, &end), "MatGetOwnershipRange");
        if (begin != p.begin || end != p.end)
            throw std::invalid_argument("column ownership mismatch");
        const auto owned = index<std::size_t>(end - begin);
        struct Position {
            std::size_t block, offset;
        };
        std::vector<Position> position(owned, {p.blocks.size(), 0});
        std::vector<std::int64_t> first;
        std::vector<int> sizes;
        gather.reserve(owned);
        for (std::size_t b = 0; b < p.blocks.size(); ++b) {
            IS is = p.blocks[b];
            PetscInt count{};
            check(ISGetLocalSize(is, &count), "ISGetLocalSize");
            first.push_back(index<std::int64_t>(gather.size()));
            sizes.push_back(index<int>(count));
            const PetscInt* rows{};
            check(ISGetIndices(is, &rows), "ISGetIndices");
            bool valid = count > 0;
            for (PetscInt j = 0; j < count; ++j) {
                if (rows[j] < begin || rows[j] >= end) {
                    valid = false;
                    break;
                }
                const auto local = static_cast<std::size_t>(rows[j] - begin);
                if (position[local].block != p.blocks.size()) {
                    valid = false;
                    break;
                }
                position[local] = {b, static_cast<std::size_t>(j)};
                gather.push_back(local);
            }
            check(ISRestoreIndices(is, &rows), "ISRestoreIndices");
            if (!valid)
                throw std::invalid_argument("invalid column block " + std::to_string(b));
        }
        if (gather.size() != owned)
            throw std::invalid_argument("incomplete column row coverage");
        work.resize(owned);
        // resize checks packed ranges, LAPACK dimensions and sum of squared sizes.
        factors.resize(std::move(first), std::move(sizes));
        for (PetscInt row = begin; row < end; ++row) {
            const auto [b, r] = position[static_cast<std::size_t>(row - begin)];
            const auto n = static_cast<std::size_t>(factors.size(b));
            auto* block = factors.block(b);
            PetscInt nnz{};
            const PetscInt* cols{};
            const PetscScalar* values{};
            check(MatGetRow(a, row, &nnz, &cols, &values), "MatGetRow");
            for (PetscInt j = 0; j < nnz; ++j) {
                if (cols[j] < begin || cols[j] >= end)
                    continue;
                const auto col = position[static_cast<std::size_t>(cols[j] - begin)];
                if (col.block == b)
                    block[col.offset * n + r] = values[j];
            }
            check(MatRestoreRow(a, row, &nnz, &cols, &values), "MatRestoreRow");
        }
        const auto failed = factors.factor();
        if (failed >= 0)
            throw std::runtime_error("BatchedDenseLU factor failed at column block " +
                                     std::to_string(failed));
    }

    std::string summary(Mat a) const {
        const auto comm = PetscObjectComm(reinterpret_cast<PetscObject>(a));
        int rank{}, size{};
        if (MPI_Comm_rank(comm, &rank) || MPI_Comm_size(comm, &size))
            throw std::runtime_error("column communicator query failed");
        std::map<int, std::size_t> lengths;
        for (std::size_t b = 0; b < factors.blocks(); ++b)
            ++lengths[factors.size(b)];
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << " column_pc=hex27 column_rank=" << rank << " comm_size=" << size << " ownership=["
            << partition.begin << ',' << partition.end << ")"
            << " blocks=" << factors.blocks() << " local_splits=" << partition.split_columns
            << " dense_factor_entries=" << factors.dense_size() << " block_lengths=";
        const char* separator = "";
        for (const auto& [length, count] : lengths) {
            out << separator << length << 'x' << count;
            separator = ",";
        }
        return out.str();
    }

    void apply(Vec x, Vec y) {
        if (gather.empty())
            return;
        const PetscScalar* input{};
        check(VecGetArrayRead(x, &input), "VecGetArrayRead");
        for (std::size_t i = 0; i < gather.size(); ++i)
            work[i] = input[gather[i]];
        check(VecRestoreArrayRead(x, &input), "VecRestoreArrayRead");
        if (!factors.solve(work.data()))
            throw std::runtime_error("BatchedDenseLU column solve failed");
        PetscScalar* output{};
        check(VecGetArrayWrite(y, &output), "VecGetArrayWrite");
        for (std::size_t i = 0; i < gather.size(); ++i)
            output[gather[i]] = work[i];
        check(VecRestoreArrayWrite(y, &output), "VecRestoreArrayWrite");
    }
};

inline PetscErrorCode apply(PC pc, Vec x, Vec y) noexcept {
    Context* ctx{};
    if (auto code = PCShellGetContext(pc, &ctx))
        return code;
    try {
        ctx->apply(x, y);
        return PETSC_SUCCESS;
    } catch (...) {
        ctx->failure = std::current_exception();
        return PETSC_ERR_LIB;
    }
}

inline PetscErrorCode destroy(PC pc) noexcept {
    Context* ctx{};
    if (auto code = PCShellGetContext(pc, &ctx))
        return code;
    delete ctx;
    return PETSC_SUCCESS;
}
} // namespace column

// Borrowed from the finest PC for the lifetime of the observer callback.
inline const ColumnPartition* column_partition(PC pc) {
    PetscBool shell{};
    column::check(PetscObjectTypeCompare(reinterpret_cast<PetscObject>(pc), PCSHELL, &shell),
                  "PetscObjectTypeCompare");
    if (!shell)
        return nullptr;
    const char* name{};
    column::check(PCShellGetName(pc, &name), "PCShellGetName");
    if (!name || std::string_view(name) != column::shell_name)
        return nullptr;
    column::Context* ctx{};
    column::check(PCShellGetContext(pc, &ctx), "PCShellGetContext");
    return ctx ? &ctx->partition : nullptr;
}

// true = configured, false = inapplicable, Error = setup failed.
inline mesh::Expected<bool> configure_finest_column_pc(
    PC mg, ColumnPartition partition, const column::Context** installed = nullptr) {
    try {
        PetscInt levels{};
        column::check(PCMGGetLevels(mg, &levels), "PCMGGetLevels");
        if (levels <= 1 || partition.inapplicable)
            return false;
        KSP smoother{};
        PC pc{};
        Mat a{};
        column::check(PCMGGetSmoother(mg, levels - 1, &smoother), "PCMGGetSmoother");
        column::check(KSPGetPC(smoother, &pc), "KSPGetPC");
        column::check(KSPGetOperators(smoother, nullptr, &a), "KSPGetOperators");
        auto ctx = std::make_unique<column::Context>(a, std::move(partition));
        // Leave the existing KSP, its operators and spectral estimate intact.
        column::check(PCSetType(pc, PCSHELL), "PCSetType");
        column::check(PCShellSetDestroy(pc, column::destroy), "PCShellSetDestroy");
        column::check(PCShellSetContext(pc, ctx.get()), "PCShellSetContext");
        const auto* borrowed = ctx.release();
        column::check(PCShellSetName(pc, column::shell_name), "PCShellSetName");
        column::check(PCShellSetApply(pc, column::apply), "PCShellSetApply");
        column::check(PCSetUp(pc), "PCSetUp");
        PCFailedReason failed{};
        column::check(PCGetFailedReason(pc, &failed), "PCGetFailedReason");
        if (failed != PC_NOERROR)
            throw std::runtime_error("column PCSetUp failure reason " + std::to_string(failed));
        if (installed)
            *installed = borrowed;
        return true;
    } catch (const std::exception& e) {
        return mesh::Error{"vem/solver", std::string("GAMG column setup: ") + e.what()};
    }
}
} // namespace chipcae::solvers::fem::product::internal
