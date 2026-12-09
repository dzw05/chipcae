#include "cached_hex_load.hpp"
#include "chipcae/mesh/background/tensor_grid.hpp"
#include "chipcae/mesh/cut/plane_cut.hpp"
#include "chipcae/solvers/fem/cut_fem.hpp"
#include "supernodal_spd.hpp"

#include <cmath>
#include <petscksp.h>
#include <stdexcept>
#include <string>
#include <vector>

using namespace mfem;

namespace {
void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

double relative_max(const Vector& candidate, const Vector& reference) {
    double numerator = 0, denominator = 0;
    for (int i = 0; i < reference.Size(); ++i) {
        numerator = std::max(numerator, std::abs(candidate(i) - reference(i)));
        denominator = std::max(denominator, std::abs(reference(i)));
    }
    return denominator == 0 ? numerator : numerator / denominator;
}

void petsc_lu(const SparseMatrix& matrix, const Vector& rhs, Vector& solution) {
    const int n = matrix.Height();
    std::vector<PetscInt> rows(matrix.GetI(), matrix.GetI() + n + 1);
    std::vector<PetscInt> columns(matrix.GetJ(), matrix.GetJ() + matrix.GetI()[n]);
    std::vector<PetscScalar> values(matrix.GetData(), matrix.GetData() + matrix.GetI()[n]);
    Mat a = nullptr;
    Vec b = nullptr, x = nullptr;
    KSP ksp = nullptr;
    require(MatCreateSeqAIJ(PETSC_COMM_SELF, n, n, 0, nullptr, &a) == 0, "MatCreate");
    require(MatSeqAIJSetPreallocationCSR(a, rows.data(), columns.data(), values.data()) == 0,
            "CSR");
    require(VecCreateSeqWithArray(PETSC_COMM_SELF, 1, n, rhs.GetData(), &b) == 0, "rhs");
    solution.SetSize(n);
    solution = 0.0;
    require(VecCreateSeqWithArray(PETSC_COMM_SELF, 1, n, solution.GetData(), &x) == 0, "sol");
    require(KSPCreate(PETSC_COMM_SELF, &ksp) == 0, "KSP");
    require(KSPSetOperators(ksp, a, a) == 0, "operators");
    require(KSPSetType(ksp, KSPPREONLY) == 0, "type");
    PC pc = nullptr;
    require(KSPGetPC(ksp, &pc) == 0, "pc");
    require(PCSetType(pc, PCLU) == 0, "lu");
    require(PCFactorSetMatSolverType(pc, MATSOLVERPETSC) == 0, "solver");
    require(PCFactorSetMatOrderingType(pc, MATORDERINGND) == 0, "order");
    require(KSPSetUp(ksp) == 0, "setup");
    require(KSPSolve(ksp, b, x) == 0, "solve");
    KSPConvergedReason reason = KSP_CONVERGED_ITERATING;
    require(KSPGetConvergedReason(ksp, &reason) == 0 && reason >= 0, "LU failed");
    KSPDestroy(&ksp);
    VecDestroy(&b);
    VecDestroy(&x);
    MatDestroy(&a);
}

// (i) Same Q2 Poisson, order > 8000. Threshold 1e-8 is the product linear rtol.
// Both factorizations have backward error far below that. On this mesh the
// solution relative difference is about 1e-12; 1e-8 leaves room for cond(A)*eps.
void compare_q2_poisson() {
    Mesh mesh = Mesh::MakeCartesian3D(16, 14, 4, Element::HEXAHEDRON, 1.0, 1.0, 0.25);
    H1_FECollection collection(2, 3);
    FiniteElementSpace space(&mesh, &collection);
    BilinearForm form(&space);
    ConstantCoefficient one(1);
    form.AddDomainIntegrator(new DiffusionIntegrator(one));
    form.Assemble();
    form.Finalize();
    Array<int> essential, marker(mesh.bdr_attributes.Max());
    marker = 0;
    marker[0] = 1;
    space.GetEssentialTrueDofs(marker, essential);
    GridFunction field(&space);
    field = 0;
    LinearForm load(&space);
    load.AddDomainIntegrator(new DomainLFIntegrator(one));
    load.Assemble();
    OperatorPtr op;
    Vector x, b;
    form.FormLinearSystem(essential, field, load, op, x, b);
    auto* matrix = op.As<SparseMatrix>();
    require(matrix && matrix->Height() > kSupernodalMinOrder, "Q2 system must exceed 8000");
    Vector lu(b.Size());
    petsc_lu(*matrix, b, lu);
    std::vector<int> permutation(static_cast<std::size_t>(matrix->Height()));
    for (int i = 0; i < matrix->Height(); ++i)
        permutation[static_cast<std::size_t>(i)] = i;
    chipcae::solve::SupernodalSpd supernodal;
    require(supernodal.factor(matrix->Height(),
                              matrix->GetI(),
                              matrix->GetJ(),
                              matrix->GetData(),
                              permutation.data()),
            "supernodal factor");
    Vector direct(b.Size());
    supernodal.solve(b.GetData(), direct.GetData());
    const double gap = relative_max(direct, lu);
    // Measured on this 16x14x4 Q2 Poisson: about 1e-12. The gate is the product
    // rtol, not that tighter observation, so a mildly worse conditioned mesh
    // still passes.
    require(gap <= 1e-8, "supernodal vs PETSc LU relative difference " + std::to_string(gap));
}

// (ii) A negative pivot makes factor() fail. The product then logs petsc-lu
// with reason=not_positive_definite and solves with PETSc LU.
void indefinite_falls_back() {
    const int n = 4;
    const int rows[] = {0, 2, 4, 6, 8};
    const int columns[] = {0, 1, 0, 1, 2, 3, 2, 3};
    const double values[] = {1, 0, 0, 1, 1, 0, 0, -2};
    const int perm[] = {0, 1, 2, 3};
    chipcae::solve::SupernodalSpd supernodal;
    require(!supernodal.factor(n, rows, columns, values, perm), "indefinite factor must fail");
    require(std::string(supernodal.reject_reason()) == "not_positive_definite",
            supernodal.reject_reason());
    const auto line = format_direct_backend_event("petsc-lu", "not_positive_definite", n, 0, 0);
    require(
        line ==
            "direct backend=petsc-lu reason=not_positive_definite N=4 factor_nnz=0 peak_bytes=0",
        line);
}

double matrix_gap(const SparseMatrix& left, const SparseMatrix& right) {
    require(left.Height() == right.Height(), "height");
    double gap = 0;
    for (int row = 0; row < left.Height(); ++row) {
        for (int p = left.GetI()[row]; p < left.GetI()[row + 1]; ++p) {
            const int column = left.GetJ()[p];
            double other = 0;
            for (int q = right.GetI()[row]; q < right.GetI()[row + 1]; ++q)
                if (right.GetJ()[q] == column)
                    other = right.GetData()[q];
            gap = std::max(gap, std::abs(left.GetData()[p] - other));
        }
    }
    return gap;
}

// (iii) Marked-face assembly versus MFEM's interior-face walk.
void compare_ghost_assembly() {
    chipcae::mesh::StackModel stack;
    stack.outline.box = {0, 0, 1.5, 1};
    chipcae::mesh::Layer layer;
    layer.name = "solid";
    layer.material = "solid";
    layer.kind = "Explicit";
    layer.thickness = 0.2;
    layer.n_elem_min = 2;
    stack.layers = {layer};
    chipcae::mesh::GridOptions options;
    options.nx = 3;
    options.ny = 2;
    options.levels = 1;
    options.max_ratio = 100;
    auto arrays = chipcae::mesh::build_tensor_grid(stack, options).value();
    chipcae::mesh::cut::CutOptions cut_options;
    chipcae::mesh::cut::CutGeometry cut_geometry;
    for (const auto& body : arrays.attr_table.bodies) {
        cut_geometry.planes.push_back({body.second, {1, 0, 0}, 1.2});
        cut_geometry.planes.push_back({body.second, {-1, 0, 0}, -0.2});
    }
    auto cut = chipcae::mesh::cut::build_cut_layer(arrays, cut_geometry, cut_options).value();
    require(!cut.gp_face_gid.empty(), "expected ghost faces");
    Mesh mesh(arrays.vertices.data(),
              static_cast<int>(arrays.node_gid.size()),
              arrays.hex.data(),
              Geometry::CUBE,
              arrays.attribute.data(),
              static_cast<int>(arrays.attribute.size()),
              arrays.bdr_quad.data(),
              Geometry::SQUARE,
              arrays.bdr_attribute.data(),
              static_cast<int>(arrays.bdr_attribute.size()),
              3,
              3);
    mesh.Finalize(false, false);
    H1_FECollection collection(1, 3);
    FiniteElementSpace space(&mesh, &collection);
    std::vector<double> scale(arrays.attr_table.entries.size(), 1.0);
    auto walked = std::make_unique<chipcae::fem::GhostPenalty>(arrays, cut, scale, 0.1, 1);
    auto marked = std::make_unique<chipcae::fem::GhostPenalty>(arrays, cut, scale, 0.1, 1);
    ConstantCoefficient diffusion(1);
    BilinearForm full(&space);
    full.AddDomainIntegrator(new DiffusionIntegrator(diffusion));
    full.AddInteriorFaceIntegrator(walked.release());
    full.Assemble();
    full.Finalize();
    BilinearForm fast(&space);
    fast.AddDomainIntegrator(new DiffusionIntegrator(diffusion));
    fast.Assemble();
    marked->AssembleMarkedFaces(fast);
    fast.Finalize();
    const double gap = matrix_gap(full.SpMat(), fast.SpMat());
    require(gap == 0, "ghost assembly difference " + std::to_string(gap));
}

// (iv) The first element is integrated once and stored. A later element with the
// same Jacobian reuses that vector. The copy matches the fresh integral of the
// second element to a few ulps: both use the reference element and the same
// constant coefficient, and the only difference is how the equal edge lengths
// round. Relative 1e-12 is far under the product linear rtol of 1e-8.
void compare_load_cache() {
    Mesh mesh = Mesh::MakeCartesian3D(2, 1, 1, Element::HEXAHEDRON);
    H1_FECollection collection(2, 3);
    FiniteElementSpace space(&mesh, &collection, 3, Ordering::byVDIM);
    ConstantCoefficient stress(1.5);
    chipcae::solve::CachedHexLoad cached(stress);
    chipcae::solve::ThermalForce plain(stress);
    const auto& element = *space.GetFE(0);
    Vector cached0, plain0, cached1, plain1;
    cached.AssembleRHSElementVect(element, *mesh.GetElementTransformation(0), cached0);
    plain.AssembleRHSElementVect(element, *mesh.GetElementTransformation(0), plain0);
    cached.AssembleRHSElementVect(element, *mesh.GetElementTransformation(1), cached1);
    plain.AssembleRHSElementVect(element, *mesh.GetElementTransformation(1), plain1);
    require(relative_max(cached0, plain0) == 0, "cache miss must copy the integrator output");
    const double gap = relative_max(cached1, plain1);
    require(gap <= 1e-12, "cached load relative difference " + std::to_string(gap));
}
} // namespace

int main(int argc, char** argv) {
    PetscInitialize(&argc, &argv, nullptr, nullptr);
    try {
        compare_q2_poisson();
        indefinite_falls_back();
        compare_ghost_assembly();
        compare_load_cache();
    } catch (const std::exception& error) {
        PetscFinalize();
        throw;
    }
    PetscFinalize();
    return 0;
}
