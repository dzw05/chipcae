#pragma once
#include "colgmg_highar.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <mfem.hpp>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace chipcae::solve {

struct ColgmgHighArStack {
    double max_element_ar = 0;
    int max_elems_per_layer = 0;
    bool highar = false;
    bool thin = false;
    std::string stack_class;
};

namespace colgmg_highar_wire_detail {
struct IntervalKey {
    int layer;
    std::int64_t lo, hi;
    bool operator==(const IntervalKey&) const = default;
};
struct IntervalHash {
    inline std::size_t operator()(const IntervalKey& key) const {
        auto hash = std::hash<int>{}(key.layer);
        for (auto endpoint : {key.lo, key.hi})
            hash ^= std::hash<std::int64_t>{}(endpoint) + std::size_t{0x9e3779b9} + (hash << 6) +
                    (hash >> 2);
        return hash;
    }
};

inline std::string number(double value) {
    std::array<char, 64> buffer{};
    std::snprintf(buffer.data(), buffer.size(), "%.17g", value);
    return buffer.data();
}

inline void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::invalid_argument("colgmg_highar adapter: " + message);
}
inline void check(PetscErrorCode code) {
    if (code)
        throw std::runtime_error("colgmg_highar adapter: PETSc error " + std::to_string(code));
}

template <typename T, PetscErrorCode (*Destroy)(T*)>
struct Owner {
    T value = nullptr;
    Owner() = default;
    Owner(const Owner&) = delete;
    Owner& operator=(const Owner&) = delete;
    inline ~Owner() { Destroy(&value); }
};
} // namespace colgmg_highar_wire_detail

// Input domain: finite, positive-thickness hexes. Empty/degenerate/nonhex
// classification semantics are left to the subsequent caller contract.
inline ColgmgHighArStack classify_colgmg_highar_stack(const mfem::Mesh& mesh,
                                                      const std::vector<int>& element_layer) {
    using namespace colgmg_highar_wire_detail;
    if (element_layer.size() != static_cast<std::size_t>(mesh.GetNE()))
        throw std::invalid_argument(
            "colgmg_highar stack: element_layer size must equal mesh.GetNE()");
    ColgmgHighArStack result;
    std::vector<std::array<double, 2>> intervals;
    intervals.reserve(element_layer.size());
    double bottom = std::numeric_limits<double>::infinity();
    double top = -std::numeric_limits<double>::infinity();
    for (int e = 0; e < mesh.GetNE(); ++e) {
        mfem::Array<int> vertices;
        mesh.GetElementVertices(e, vertices);
        std::array<double, 3> lo, hi;
        lo.fill(std::numeric_limits<double>::infinity());
        hi.fill(-std::numeric_limits<double>::infinity());
        for (int j = 0; j < 8; ++j) {
            const double* point = mesh.GetVertex(vertices[j]);
            for (std::size_t c = 0; c < 3; ++c) {
                lo[c] = std::min(lo[c], point[c]);
                hi[c] = std::max(hi[c], point[c]);
            }
        }
        result.max_element_ar = std::max(result.max_element_ar,
                                         std::max(hi[0] - lo[0], hi[1] - lo[1]) / (hi[2] - lo[2]));
        intervals.push_back({lo[2], hi[2]});
        bottom = std::min(bottom, lo[2]);
        top = std::max(top, hi[2]);
    }
    const double tolerance = 1e-12 * (top - bottom);
    // Expected O(elements): normalized endpoint bins are bounded by 1e12.
    // Search adjacent bins and compare BOTH endpoints. Each bin can contain
    // at most one representative; representatives are retained in element order,
    // never moved/merged (tolerance equality is not transitive).
    std::unordered_map<IntervalKey, std::array<double, 2>, IntervalHash> representatives;
    std::unordered_map<int, int> counts;
    for (std::size_t e = 0; e < intervals.size(); ++e) {
        const auto& interval = intervals[e];
        const IntervalKey key{
            element_layer[e],
            static_cast<std::int64_t>(std::floor((interval[0] - bottom) / tolerance)),
            static_cast<std::int64_t>(std::floor((interval[1] - bottom) / tolerance))};
        bool found = false;
        for (int a = -1; a <= 1 && !found; ++a)
            for (int b = -1; b <= 1 && !found; ++b) {
                const auto it = representatives.find({key.layer, key.lo + a, key.hi + b});
                found = it != representatives.end() &&
                        std::abs(interval[0] - it->second[0]) <= tolerance &&
                        std::abs(interval[1] - it->second[1]) <= tolerance;
            }
        if (!found) {
            representatives.emplace(key, interval);
            result.max_elems_per_layer = std::max(result.max_elems_per_layer, ++counts[key.layer]);
        }
    }
    result.highar = result.max_element_ar >= 33;
    result.thin = result.max_elems_per_layer <= 2;
    result.stack_class =
        result.highar ? (result.thin ? "highar+thin" : "highar") : (result.thin ? "thin" : "other");
    return result;
}

inline std::optional<std::string> colgmg_highar_unsupported(int np,
                                                            bool has_cut,
                                                            bool pending_cut,
                                                            bool fixed_constraints,
                                                            bool nonconforming,
                                                            double rtol) {
    if (np != 1)
        return "np=" + std::to_string(np);
    if (has_cut || pending_cut)
        return "cut mesh";
    if (fixed_constraints)
        return "constraints.fixed (requires rigid 3-2-1)";
    if (nonconforming)
        return "nonconforming mesh";
    if (!(rtol >= 1e-12))
        return "rtol=" + colgmg_highar_wire_detail::number(rtol) + " below 1e-12";
    return std::nullopt;
}

struct ColgmgHighArProductResult {
    fem::detail::ColgmgHighArRecord record;
    double residual = 0;
};

inline ColgmgHighArProductResult
solve_colgmg_highar_product(const mfem::FiniteElementSpace& vector_q2,
                            const mfem::SparseMatrix& A,
                            const mfem::Array<int>& essential,
                            const mfem::Vector& b,
                            mfem::Vector& x,
                            double rtol,
                            int max_iter) {
    using namespace colgmg_highar_wire_detail;
    require(dynamic_cast<const mfem::H1_FECollection*>(vector_q2.FEColl()) != nullptr,
            "requires H1 order two");
    for (int e = 0; e < vector_q2.GetNE(); ++e)
        require(vector_q2.GetElementOrder(e) == 2, "requires H1 order two");
    require(vector_q2.GetVDim() == 3, "requires vdim three");
    require(vector_q2.GetOrdering() == mfem::Ordering::byVDIM, "requires byVDIM ordering");
    require(A.Height() == A.Width() && A.Height() == vector_q2.GetVSize() &&
                A.Height() == b.Size() && A.Height() == x.Size(),
            "matrix, space and vector sizes must match and matrix must be square");
    const std::less<const double*> before;
    require(&b != &x && (b.Size() == 0 || !before(b.GetData(), x.GetData() + x.Size()) ||
                         !before(x.GetData(), b.GetData() + b.Size())),
            "RHS and solution must be distinct vectors with nonoverlapping buffers");
    require(essential.Size() == 6, "requires exactly six essential DOFs");
    require(rtol >= 1e-12, "rtol must be at least 1e-12");
    require(max_iter >= 1, "max_iter must be positive");
    if (b.Normlinf() == 0.0) {
        x = 0.0;
        return {};
    }
    const double rhs_norm = b.Norml2();

    // MFEM's projection API is non-const; projection only reads the supplied space.
    mfem::GridFunction coordinates(const_cast<mfem::FiniteElementSpace*>(&vector_q2));
    mfem::VectorFunctionCoefficient identity(3,
                                             [](const mfem::Vector& p, mfem::Vector& v) { v = p; });
    coordinates.ProjectCoefficient(identity);
    fem::detail::ColgmgHighArInput input;
    const auto n = static_cast<std::size_t>(vector_q2.GetNDofs());
    input.x.resize(n);
    input.y.resize(n);
    input.z.resize(n);
    input.column_id.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const int dof = 3 * static_cast<int>(i);
        input.x[i] = coordinates[dof];
        input.y[i] = coordinates[dof + 1];
        input.z[i] = coordinates[dof + 2];
    }
    std::vector<std::size_t> nodes(n);
    std::iota(nodes.begin(), nodes.end(), std::size_t{0});
    std::sort(nodes.begin(), nodes.end(), [&](std::size_t i, std::size_t j) {
        return std::tie(input.x[i], input.y[i], i) < std::tie(input.x[j], input.y[j], j);
    });
    const auto [xmin, xmax] = std::minmax_element(input.x.begin(), input.x.end());
    const auto [ymin, ymax] = std::minmax_element(input.y.begin(), input.y.end());
    const double tolerance = 1e-12 * std::max({1.0, *xmax - *xmin, *ymax - *ymin});
    int column = 0;
    for (std::size_t j = 0; j < n; ++j) {
        if (j > 0 && (std::abs(input.x[nodes[j]] - input.x[nodes[j - 1]]) > tolerance ||
                      std::abs(input.y[nodes[j]] - input.y[nodes[j - 1]]) > tolerance))
            ++column;
        input.column_id[nodes[j]] = column;
    }
    for (int dof : essential)
        input.essential_dofs.push_back(static_cast<PetscInt>(dof));
    std::sort(input.essential_dofs.begin(), input.essential_dofs.end());

    Owner<Mat, MatDestroy> matrix;
    Owner<Vec, VecDestroy> rhs, solution;
    Owner<KSP, KSPDestroy> solver;
    const auto size = static_cast<PetscInt>(A.Height());
    {
        // Unscaled CSR copy, following Direct::solve in pipeline.cpp:103-121.
        // PETSc copies these arrays; release the temporary CSR before hierarchy setup.
        std::vector<PetscInt> rows(static_cast<std::size_t>(A.Height()) + 1);
        std::vector<PetscInt> columns(static_cast<std::size_t>(A.GetI()[A.Height()]));
        std::vector<PetscScalar> values(columns.size());
        for (int i = 0; i <= A.Height(); ++i)
            rows[static_cast<std::size_t>(i)] = static_cast<PetscInt>(A.GetI()[i]);
        for (std::size_t i = 0; i < columns.size(); ++i) {
            columns[i] = static_cast<PetscInt>(A.GetJ()[i]);
            values[i] = A.GetData()[i];
        }
        check(MatCreateSeqAIJ(PETSC_COMM_SELF, size, size, 0, nullptr, &matrix.value));
        check(
            MatSeqAIJSetPreallocationCSR(matrix.value, rows.data(), columns.data(), values.data()));
    }
    input.A = matrix.value;
    check(VecCreateSeqWithArray(PETSC_COMM_SELF, 1, size, b.GetData(), &rhs.value));
    check(VecCreateSeqWithArray(PETSC_COMM_SELF, 1, size, x.GetData(), &solution.value));
    check(KSPCreate(PETSC_COMM_SELF, &solver.value));
    ColgmgHighArProductResult result{};
    result.record =
        fem::detail::solve_colgmg_highar(solver.value, rhs.value, solution.value, input, {});
    const auto& r = result.record;
    if (!(r.converged && r.iterations <= max_iter))
        throw std::runtime_error(
            "colgmg_highar failed: ksp_reason=" + std::to_string(r.ksp_reason) + " iterations=" +
            std::to_string(r.iterations) + " restarts=" + std::to_string(r.restarts) +
            " true_rel_residual=" + number(r.true_rel_residual) +
            " (gate=1e-12, rtol=" + number(rtol) + ", max_iter=" + std::to_string(max_iter) + ")");
    mfem::Vector residual(b.Size());
    A.Mult(x, residual);
    residual -= b;
    result.residual = residual.Norml2() / std::max(rhs_norm, 1.0);
    return result;
}

inline std::string format_colgmg_highar_log(const ColgmgHighArProductResult& result,
                                            const ColgmgHighArStack& stack) {
    using colgmg_highar_wire_detail::number;
    const auto& r = result.record;
    return "U colgmg_highar iterations=" + std::to_string(r.iterations) +
           " restarts=" + std::to_string(r.restarts) +
           " ksp_reason=" + std::to_string(r.ksp_reason) +
           " true_rel_residual=" + number(r.true_rel_residual) +
           " setup_seconds=" + number(r.setup_seconds) +
           " solve_seconds=" + number(r.solve_seconds) + " wu_seconds=" + number(r.wu_seconds) +
           " wu_per_digit=" + number(r.wu_per_digit) + " e_count=" + number(r.e_count) +
           " peak_rss_mib=" + number(r.peak_rss_mib) + " coarse_n=" + std::to_string(r.coarse_n) +
           " coarse_nnz=" + std::to_string(r.coarse_nnz) +
           " coarse_factor_nnz=" + number(r.coarse_factor_nnz) +
           " coarse_factor_seconds=" + number(r.coarse_factor_seconds) +
           " omega_inf=" + number(r.omega_inf) + " floor_theory=" + number(r.floor_theory) +
           " max_element_ar=" + number(stack.max_element_ar) +
           " max_elems_per_layer=" + std::to_string(stack.max_elems_per_layer) +
           " stack_class=" + stack.stack_class;
}

} // namespace chipcae::solve
