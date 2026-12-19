#include "../../apps/chipcae-solve/src/kokkos_session.hpp"
#include "cached_hex_elasticity.hpp"
#include "cached_hex_load.hpp"
#include "chipcae/mesh/background/tensor_grid.hpp"
#include "chipcae/mesh/cut/plane_cut.hpp"
#include "chipcae/solvers/fem/cut_fem.hpp"
#include "direct_route.hpp"
#include "metis_order.hpp"
#include "supernodal_spd.hpp"

#include <cmath>
#include <iostream>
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

// METIS order, vector Q2 elasticity. Threshold 1e-8 is the product linear rtol.
// The two direct solvers agree much more tightly on this mesh; 1e-8 covers the
// condition-number amplification of roundoff.
void compare_vector_q2_metis() {
#if !defined(MFEM_USE_METIS)
    throw std::runtime_error("this build has no METIS; the product would use PETSc ND");
#else
    Mesh mesh = Mesh::MakeCartesian3D(10, 10, 4, Element::HEXAHEDRON, 1.0, 1.0, 0.2);
    H1_FECollection collection(2, 3);
    FiniteElementSpace space(&mesh, &collection, 3, Ordering::byVDIM);
    require(space.GetOrdering() == Ordering::byVDIM, "byVDIM");
    BilinearForm form(&space);
    ConstantCoefficient lambda(1.0), mu(1.0);
    form.AddDomainIntegrator(new ElasticityIntegrator(lambda, mu));
    form.Assemble();
    form.Finalize();
    // A unit shift removes the rigid-body kernel without eliminating rows, so
    // both solvers see one unchanged SPD operator.
    SparseMatrix& shifted = form.SpMat();
    for (int i = 0; i < shifted.Height(); ++i)
        shifted.Add(i, i, 1.0);
    Vector rhs(shifted.Height());
    rhs = 1.0;
    auto* matrix = &shifted;
    require(matrix->Height() > kSupernodalMinOrder && matrix->Height() % 3 == 0, "vector Q2 order");
    std::vector<int> permutation;
    require(metis_permutation(matrix->Height(), matrix->GetI(), matrix->GetJ(), permutation, 3),
            "METIS order");
    chipcae::solve::SupernodalSpd supernodal;
    require(supernodal.factor(matrix->Height(),
                              matrix->GetI(),
                              matrix->GetJ(),
                              matrix->GetData(),
                              permutation.data()),
            "vector supernodal factor");
    Vector direct(rhs.Size()), lu(rhs.Size());
    supernodal.solve(rhs.GetData(), direct.GetData());
    petsc_lu(*matrix, rhs, lu);
    const double gap = relative_max(direct, lu);
    std::cout << "vector Q2 METIS vs PETSc LU relative " << gap
              << " threshold 1e-8 N=" << matrix->Height() << '\n';
    require(gap <= 1e-8, "METIS vector Q2 relative difference " + std::to_string(gap));
#endif
}

// Product route: a positive diagonal with a negative eigenvalue is not SPD.
// Cholesky rejects it and the same DirectRoute the solver uses falls back to LU.
void product_fallback_not_spd() {
    const int n = kSupernodalMinOrder + 1;
    SparseMatrix matrix(n);
    Vector rhs(n);
    for (int i = 0; i < n; ++i) {
        matrix.Add(i, i, 1.0);
        rhs(i) = 1.0;
    }
    matrix.Add(0, 1, 3.0);
    matrix.Add(1, 0, 3.0);
    matrix.Finalize();
    Vector reference(n);
    petsc_lu(matrix, rhs, reference);
    std::vector<double> solution(static_cast<std::size_t>(n), 0.0);
    chipcae::solve::DirectRoute route;
    route.run(n,
              matrix.GetI(),
              matrix.GetJ(),
              matrix.GetData(),
              rhs.GetData(),
              solution.data(),
              "T",
              false);
    require(!route.used_super, "indefinite matrix must not keep the Cholesky factor");
    require(route.reason == "not_positive_definite", route.reason);
    require(route.event.find("backend=petsc-lu") != std::string::npos, route.event);
    require(route.event.find("reason=not_positive_definite") != std::string::npos, route.event);
    Vector recovered(n);
    for (int i = 0; i < n; ++i)
        recovered(i) = solution[static_cast<std::size_t>(i)];
    const double gap = relative_max(recovered, reference);
    std::cout << "product fallback " << route.event << " relative " << gap << '\n';
    require(gap <= 1e-12, "fallback LU relative difference " + std::to_string(gap));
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
    const double copied = relative_max(cached1, cached0);
    std::cout << "load cache miss 0 hit relative " << gap << " copy " << copied << '\n';
    require(gap <= 1e-12, "cached load relative difference " + std::to_string(gap));
    require(copied == 0, "load cache hit must copy the first integral");
    ConstantCoefficient lambda(1.0), mu(0.5);
    chipcae::solve::CachedHexElasticity cached_stiffness(lambda, mu);
    ElasticityIntegrator plain_stiffness(lambda, mu);
    DenseMatrix cached_m0, plain_m0, cached_m1, plain_m1;
    cached_stiffness.AssembleElementMatrix(element, *mesh.GetElementTransformation(0), cached_m0);
    plain_stiffness.AssembleElementMatrix(element, *mesh.GetElementTransformation(0), plain_m0);
    cached_stiffness.AssembleElementMatrix(element, *mesh.GetElementTransformation(1), cached_m1);
    plain_stiffness.AssembleElementMatrix(element, *mesh.GetElementTransformation(1), plain_m1);
    double miss = 0, hit = 0, scale = 0;
    for (int i = 0; i < plain_m0.Height(); ++i)
        for (int j = 0; j < plain_m0.Width(); ++j) {
            miss = std::max(miss, std::abs(cached_m0(i, j) - plain_m0(i, j)));
            hit = std::max(hit, std::abs(cached_m1(i, j) - plain_m1(i, j)));
            scale = std::max(scale, std::abs(plain_m1(i, j)));
        }
    double stiffness_copy = 0;
    for (int i = 0; i < cached_m0.Height(); ++i)
        for (int j = 0; j < cached_m0.Width(); ++j)
            stiffness_copy = std::max(stiffness_copy, std::abs(cached_m1(i, j) - cached_m0(i, j)));
    std::cout << "stiffness cache miss " << miss << " hit " << hit << " scale " << scale << " copy "
              << stiffness_copy << '\n';
    require(miss == 0, "stiffness cache miss must copy the integrator output");
    require(scale > 0 && hit / scale <= 1e-12, "cached stiffness relative difference");
    require(stiffness_copy == 0, "stiffness cache hit must copy the first integral");
}
} // namespace

int main(int argc, char** argv) {
    PetscInitialize(&argc, &argv, nullptr, nullptr);
    try {
        chipcae::solve::detail::KokkosSession kokkos;
        compare_q2_poisson();
        compare_vector_q2_metis();
        indefinite_falls_back();
        product_fallback_not_spd();
        compare_ghost_assembly();
        compare_load_cache();
    } catch (const std::exception& error) {
        PetscFinalize();
        throw;
    }
    PetscFinalize();
    return 0;
}
