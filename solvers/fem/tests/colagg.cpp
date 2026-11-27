#include "colagg.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <mfem.hpp>
#include <numeric>
#include <petscblaslapack.h>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <sys/resource.h>
#include <utility>
#include <vector>

namespace {
using namespace chipcae::fem;

struct Failure : std::runtime_error {
    int code;
    explicit Failure(const std::string& message, int exit_code = 5)
        : std::runtime_error(message), code(exit_code) {}
};

void require(bool value, const std::string& message, int code = 5) {
    if (!value)
        throw Failure(message, code);
}

void check(PetscErrorCode error, const std::string& operation, int code = 5) {
    require(error == PETSC_SUCCESS, operation + " PETSc error " + std::to_string(error), code);
}

template <typename T, PetscErrorCode (*Destroy)(T*)>
struct Owner {
    T value = nullptr;
    Owner() = default;
    ~Owner() { Destroy(&value); }
    Owner(const Owner&) = delete;
    Owner& operator=(const Owner&) = delete;
    Owner(Owner&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
    Owner& operator=(Owner&& other) noexcept {
        std::swap(value, other.value);
        return *this;
    }
    operator T() const { return value; }
    T* out() { return &value; }
};
using Matrix = Owner<Mat, MatDestroy>;
using Vector = Owner<Vec, VecDestroy>;
using Solver = Owner<KSP, KSPDestroy>;
using Preconditioner = Owner<PC, PCDestroy>;

struct Case {
    std::string group;
    int nx, ny, nlayers, kz;
    double ly, ar, e_ratio;
    double height() const { return static_cast<double>(nlayers * kz) / (nx * ar); }
};
const Case small{"S", 8, 6, 2, 2, .75, 3.3, 1};

struct Arguments {
    std::string command;
    std::filesystem::path out;
};

Arguments parse(const std::vector<std::string>& args) {
    require(!args.empty(), "missing subcommand", 2);
    const std::set<std::string> names{
        "maps", "rbm", "rap-spd", "galerkin-equiv", "analytic", "ar-scan", "compare-3level"};
    require(names.contains(args[0]), "unknown subcommand: " + args[0], 2);
    const bool report = args[0] == "ar-scan" || args[0] == "compare-3level";
    require(report ? args.size() == 3 && args[1] == "--out" && !args[2].empty() &&
                         !args[2].starts_with("--")
                   : args.size() == 1,
            "expected a single subcommand and, for scans only, --out <dir>",
            2);
    return {args[0], report ? std::filesystem::path(args[2]) : std::filesystem::path{}};
}

void check_cli() {
    const std::vector<std::vector<std::string>> invalid{{},
                                                        {"Rbm"},
                                                        {"AR-scan", "--out", "unused"},
                                                        {"unknown"},
                                                        {"ar-scan"},
                                                        {"compare-3level"},
                                                        {"ar-scan", "--out"},
                                                        {"ar-scan", "--out", ""},
                                                        {"ar-scan", "--out", "--out"},
                                                        {"ar-scan", "--out", "a", "--out", "b"},
                                                        {"maps", "maps"},
                                                        {"rbm", "--out", "unused"},
                                                        {"compare-3level", "--OUT", "unused"}};
    for (const auto& args : invalid) {
        bool rejected = false;
        try {
            (void)parse(args);
        } catch (const Failure& error) {
            rejected = error.code == 2;
        }
        require(rejected, "malformed/duplicate/case-mismatched CLI must return 2");
    }
}

ColaggCoordinates coordinates(mfem::FiniteElementSpace& fes) {
    ColaggCoordinates xyz;
    mfem::VectorFunctionCoefficient coordinate(
        3, [](const mfem::Vector& p, mfem::Vector& x) { x = p; });
    mfem::GridFunction field(&fes);
    field.ProjectCoefficient(coordinate);
    for (int c = 0; c < 3; ++c) {
        auto& values = c == 0 ? xyz.x : c == 1 ? xyz.y : xyz.z;
        values.resize(static_cast<std::size_t>(fes.GetNDofs()));
        for (int i = 0; i < fes.GetNDofs(); ++i)
            values[static_cast<std::size_t>(i)] = field[fes.DofToVDof(i, c)];
    }
    return xyz;
}

ColaggMaps maps_for(const Case& spec, const ColaggCoordinates& xyz) {
    ColaggMaps maps;
    for (std::size_t n = 0; n < xyz.x.size(); ++n) {
        const int i = static_cast<int>(std::lround(xyz.x[n] * spec.nx));
        const int j = static_cast<int>(std::lround(xyz.y[n] * spec.ny / spec.ly));
        const int k =
            static_cast<int>(std::lround(xyz.z[n] * spec.nlayers * spec.kz / spec.height()));
        maps.column_id.push_back(i + (spec.nx + 1) * j);
        maps.layer_lo.push_back(std::max(0, (k - 1) / spec.kz));
        maps.layer_hi.push_back(std::min(spec.nlayers - 1, k / spec.kz));
    }
    return maps;
}

mfem::Array<int> pins(mfem::Mesh& mesh, mfem::FiniteElementSpace& fes) {
    // Port the exact vertex order, last eligible x/y vertex, and component rule
    // from pipeline.cpp:721-756. All Cartesian cells are regular candidates.
    int anchor = -1, along_x = -1, along_y = -1;
    for (int a = 0; a < mesh.GetNV(); ++a) {
        const double* p = mesh.GetVertex(a);
        for (int b = 0; b < mesh.GetNV(); ++b) {
            const double* q = mesh.GetVertex(b);
            if (q[2] == p[2] && q[1] == p[1] && q[0] > p[0])
                along_x = b;
            if (q[2] == p[2] && q[0] == p[0] && q[1] > p[1])
                along_y = b;
        }
        if (along_x >= 0 && along_y >= 0) {
            anchor = a;
            break;
        }
        along_x = along_y = -1;
    }
    require(anchor >= 0, "synthetic 3-2-1 vertices");
    mfem::Array<int> result;
    for (const auto [v, count] :
         {std::pair{anchor, 3}, std::pair{along_x, 2}, std::pair{along_y, 1}}) {
        mfem::Array<int> dofs;
        fes.GetVertexVDofs(v, dofs);
        for (int c = 3 - count; c < 3; ++c)
            result.Append(dofs[c]);
    }
    result.Sort();
    require(result.Size() == 6, "3-2-1 requires six pins");
    return result;
}

void reference_u(const mfem::Vector& p, mfem::Vector& u) {
    // test_fem_thermal_bow.py:47-52, a=b=alpha, theta0=10, g=1.
    // Prescribe the analytic values at the six anchors (inhomogeneous pins).
    constexpr double alpha = 1e-5, theta0 = 10, g = 1;
    const double x = p[0], y = p[1], z = p[2];
    u.SetSize(3);
    u[0] = alpha * (theta0 + g * z) * x;
    u[1] = alpha * (theta0 + g * z) * y;
    u[2] = alpha * (theta0 * z + g * z * z / 2) - alpha * g * (x * x + y * y) / 2;
}

class ThermalLoad : public mfem::LinearFormIntegrator {
    mfem::Coefficient& lambda_;
    mfem::Coefficient& mu_;

public:
    ThermalLoad(mfem::Coefficient& lambda, mfem::Coefficient& mu) : lambda_(lambda), mu_(mu) {}
    void AssembleRHSElementVect(const mfem::FiniteElement& element,
                                mfem::ElementTransformation& transform,
                                mfem::Vector& rhs) override {
        const int nd = element.GetDof();
        rhs.SetSize(3 * nd);
        rhs = 0.;
        mfem::DenseMatrix dshape(nd, 3);
        const auto& quadrature =
            mfem::IntRules.Get(element.GetGeomType(), 2 * element.GetOrder() + 3);
        mfem::Vector p(3);
        for (int q = 0; q < quadrature.GetNPoints(); ++q) {
            const auto& ip = quadrature.IntPoint(q);
            transform.SetIntPoint(&ip);
            transform.Transform(ip, p);
            element.CalcPhysDShape(transform, dshape);
            const double stress = (3 * lambda_.Eval(transform, ip) + 2 * mu_.Eval(transform, ip)) *
                                  1e-5 * (10 + p[2]);
            for (int c = 0; c < 3; ++c)
                for (int i = 0; i < nd; ++i)
                    rhs[c * nd + i] += ip.weight * transform.Weight() * stress * dshape(i, c);
        }
    }
};

Matrix petsc_matrix(mfem::SparseMatrix& source) {
    Matrix result;
    check(
        MatCreateSeqAIJ(PETSC_COMM_SELF, source.Height(), source.Width(), 0, nullptr, result.out()),
        "create serial AIJ");
    std::vector<PetscInt> row(static_cast<std::size_t>(source.Height() + 1));
    std::vector<PetscInt> col(static_cast<std::size_t>(source.NumNonZeroElems()));
    std::copy_n(source.GetI(), row.size(), row.begin());
    std::copy_n(source.GetJ(), col.size(), col.begin());
    check(MatSeqAIJSetPreallocationCSR(result, row.data(), col.data(), source.GetData()),
          "copy MFEM CSR");
    check(MatSetBlockSize(result, 3), "node block size");
    return result;
}

Vector petsc_vector(const mfem::Vector& source) {
    Vector result;
    check(VecCreateSeq(PETSC_COMM_SELF, source.Size(), result.out()), "create vector");
    PetscScalar* values = nullptr;
    check(VecGetArray(result, &values), "vector storage");
    std::copy_n(source.GetData(), source.Size(), values);
    check(VecRestoreArray(result, &values), "vector storage restore");
    return result;
}

struct Discretization {
    ColaggCoordinates xyz;
    ColaggMaps maps;
    ColaggConstraints constraints;
    Matrix A;
    Vector b, exact;
};

struct Fixture {
    Case spec;
    mfem::Mesh mesh;
    mfem::H1_FECollection q1{1, 3}, q2{2, 3};
    mfem::FiniteElementSpace fes1, fes2;
    Discretization low, high;
    Matrix P;

    explicit Fixture(Case input)
        : spec(std::move(input)), mesh(mfem::Mesh::MakeCartesian3D(spec.nx,
                                                                   spec.ny,
                                                                   spec.nlayers * spec.kz,
                                                                   mfem::Element::HEXAHEDRON,
                                                                   1.,
                                                                   spec.ly,
                                                                   spec.height())),
          fes1(&mesh, &q1, 3, mfem::Ordering::byVDIM), fes2(&mesh, &q2, 3, mfem::Ordering::byVDIM) {
        mfem::Vector center;
        for (int e = 0; e < mesh.GetNE(); ++e) {
            mesh.GetElementCenter(e, center);
            const int layer = std::min(spec.nlayers - 1,
                                       static_cast<int>(center[2] * spec.nlayers / spec.height()));
            mesh.GetElement(e)->SetAttribute(layer + 1);
        }
        mesh.SetAttributes();
        low = assemble(fes1);
        high = assemble(fes2);
        P = transfer();
    }

    Discretization assemble(mfem::FiniteElementSpace& fes) {
        Discretization data;
        data.xyz = coordinates(fes);
        if (&fes == &fes1)
            data.maps = maps_for(spec, data.xyz);
        auto essential = pins(mesh, fes);
        data.constraints.essential_dofs.assign(essential.begin(), essential.end());
        mfem::Vector lambda(spec.nlayers), mu(spec.nlayers);
        for (int layer = 0; layer < spec.nlayers; ++layer) {
            const double young = 25e9 / (layer == spec.nlayers - 1 ? spec.e_ratio : 1.);
            constexpr double nu = .3;
            lambda[layer] = young * nu / ((1 + nu) * (1 - 2 * nu));
            mu[layer] = young / (2 * (1 + nu));
        }
        mfem::PWConstCoefficient lam(lambda), shear(mu);
        mfem::BilinearForm form(&fes);
        form.SetDiagonalPolicy(mfem::Operator::DIAG_ONE);
        form.AddDomainIntegrator(new mfem::ElasticityIntegrator(lam, shear));
        form.Assemble();
        mfem::LinearForm rhs(&fes);
        rhs.AddDomainIntegrator(new ThermalLoad(lam, shear));
        rhs.Assemble(); // Independently integrated thermal stress; never A*u_exact.
        mfem::VectorFunctionCoefficient analytic(3, reference_u);
        mfem::GridFunction field(&fes);
        field.ProjectCoefficient(analytic);
        data.exact = petsc_vector(field);
        mfem::OperatorPtr op;
        mfem::Vector x, b;
        form.FormLinearSystem(essential, field, rhs, op, x, b);
        auto* sparse = op.As<mfem::SparseMatrix>();
        require(sparse != nullptr, "expected serial MFEM sparse matrix");
        data.A = petsc_matrix(*sparse);
        data.b = petsc_vector(b);
        return data;
    }

    Matrix transfer() {
        // Geometric tensor interpolation, indexed through actual MFEM scalar DOFs.
        std::map<std::array<int, 3>, int> coarse;
        for (int n = 0; n < fes1.GetNDofs(); ++n) {
            const auto i = static_cast<std::size_t>(n);
            coarse[{static_cast<int>(std::lround(low.xyz.x[i] * spec.nx)),
                    static_cast<int>(std::lround(low.xyz.y[i] * spec.ny / spec.ly)),
                    static_cast<int>(
                        std::lround(low.xyz.z[i] * spec.nlayers * spec.kz / spec.height()))}] = n;
        }
        Matrix result;
        check(MatCreateSeqAIJ(
                  PETSC_COMM_SELF, fes2.GetVSize(), fes1.GetVSize(), 8, nullptr, result.out()),
              "create geometric transfer");
        for (int n = 0; n < fes2.GetNDofs(); ++n) {
            const auto i = static_cast<std::size_t>(n);
            const std::array<int, 3> twice{
                static_cast<int>(std::lround(2 * high.xyz.x[i] * spec.nx)),
                static_cast<int>(std::lround(2 * high.xyz.y[i] * spec.ny / spec.ly)),
                static_cast<int>(
                    std::lround(2 * high.xyz.z[i] * spec.nlayers * spec.kz / spec.height()))};
            for (int dz = 0; dz <= twice[2] % 2; ++dz)
                for (int dy = 0; dy <= twice[1] % 2; ++dy)
                    for (int dx = 0; dx <= twice[0] % 2; ++dx) {
                        const int node =
                            coarse.at({twice[0] / 2 + dx, twice[1] / 2 + dy, twice[2] / 2 + dz});
                        const double weight =
                            std::ldexp(1., -(twice[0] % 2 + twice[1] % 2 + twice[2] % 2));
                        for (int c = 0; c < 3; ++c)
                            check(MatSetValue(result,
                                              fes2.DofToVDof(n, c),
                                              fes1.DofToVDof(node, c),
                                              weight,
                                              INSERT_VALUES),
                                  "tensor interpolation entry");
                    }
        }
        check(MatAssemblyBegin(result, MAT_FINAL_ASSEMBLY), "transfer assembly");
        check(MatAssemblyEnd(result, MAT_FINAL_ASSEMBLY), "transfer assembly");
        return result;
    }
};

ColaggHierarchy hierarchy(Fixture& f, ColaggOptions options = {}) {
    auto h = build_colagg_hierarchy(f.low.A, f.low.maps, f.low.xyz, f.low.constraints, options);
    require(h.P1 != nullptr,
            "build_colagg_hierarchy must return P1 (column-layer aggregation is missing)");
    require(h.A1 != nullptr && (options.three_level || (h.P2 != nullptr && h.A0 != nullptr)),
            "build_colagg_hierarchy must return RAP operators and in-plane P2");
    PetscInt n = 0, m = 0;
    check(MatGetSize(f.low.A, &n, &m), "Q1 size");
    require(h.n_q1 == n && h.n_colagg > 0 && h.n_coarse > 0, "hierarchy measured dimensions");
    if (options.three_level)
        require(h.P2 == nullptr && h.A0 == nullptr, "three_level omits P2/A0");
    return h;
}

Matrix product(Mat a, Mat b) {
    Matrix result;
    check(MatMatMult(a, b, MAT_INITIAL_MATRIX, PETSC_DEFAULT, result.out()),
          "compose prolongation");
    return result;
}

std::vector<double> values(Vec v) {
    PetscInt n = 0;
    check(VecGetSize(v, &n), "vector size");
    const PetscScalar* data = nullptr;
    check(VecGetArrayRead(v, &data), "read vector");
    std::vector<double> result(data, data + n);
    check(VecRestoreArrayRead(v, &data), "restore vector");
    return result;
}

// Independent least-squares oracle. Small systems use LAPACK SVD (essential
// columns can vanish on free rows); large systems use sparse LSQR to keep the
// H fixture below the memory stop. Always recompute the physical residual.
double
range_residual(Mat p, const std::vector<double>& target, const std::vector<PetscInt>& excluded) {
    PetscInt rows = 0, cols = 0;
    check(MatGetSize(p, &rows, &cols), "range test dimensions");
    require(static_cast<PetscInt>(target.size()) == rows, "range target size");
    const std::set<PetscInt> pins_set(excluded.begin(), excluded.end());
    std::vector<PetscInt> free;
    for (PetscInt i = 0; i < rows; ++i)
        if (!pins_set.contains(i))
            free.push_back(i);
    const auto m = static_cast<PetscBLASInt>(free.size());
    const auto n = static_cast<PetscBLASInt>(cols);
    require(m >= n && n > 0, "least squares must be overdetermined");
    if (static_cast<std::size_t>(m) * static_cast<std::size_t>(n) > 1000000) {
        IS row_is = nullptr, col_is = nullptr;
        check(ISCreateGeneral(PETSC_COMM_SELF, m, free.data(), PETSC_COPY_VALUES, &row_is),
              "free-row LSQR indices");
        check(ISCreateStride(PETSC_COMM_SELF, cols, 0, 1, &col_is), "LSQR column indices");
        Matrix restricted;
        const auto error =
            MatCreateSubMatrix(p, row_is, col_is, MAT_INITIAL_MATRIX, restricted.out());
        ISDestroy(&row_is);
        ISDestroy(&col_is);
        check(error, "free-row sparse least squares");
        Vector rhs, coefficients, difference;
        check(MatCreateVecs(restricted, coefficients.out(), rhs.out()), "LSQR vectors");
        check(VecDuplicate(rhs, difference.out()), "LSQR residual vector");
        PetscScalar* data = nullptr;
        check(VecGetArray(rhs, &data), "LSQR target storage");
        for (PetscBLASInt i = 0; i < m; ++i)
            data[i] = target[static_cast<std::size_t>(free[i])];
        check(VecRestoreArray(rhs, &data), "LSQR target restore");
        Solver lsqr;
        check(KSPCreate(PETSC_COMM_SELF, lsqr.out()), "LSQR solver");
        check(KSPSetType(lsqr, KSPLSQR), "independent sparse LSQR");
        check(KSPSetOperators(lsqr, restricted, restricted), "LSQR operator");
        PC pc = nullptr;
        check(KSPGetPC(lsqr, &pc), "LSQR PC");
        check(PCSetType(pc, PCNONE), "unpreconditioned LSQR");
        check(KSPSetTolerances(lsqr, 1e-14, 0, PETSC_DEFAULT, 2000), "LSQR tolerances");
        check(KSPSolve(lsqr, rhs, coefficients), "independent least squares solve");
        check(MatMult(restricted, coefficients, difference), "LSQR physical residual");
        check(VecAXPY(difference, -1, rhs), "LSQR physical subtraction");
        PetscReal residual = 0, target_norm = 0;
        check(VecNorm(difference, NORM_2, &residual), "LSQR residual norm");
        check(VecNorm(rhs, NORM_2, &target_norm), "LSQR target norm");
        return residual / std::max(target_norm, std::numeric_limits<double>::min());
    }
    Matrix dense;
    check(MatConvert(p, MATSEQDENSE, MAT_INITIAL_MATRIX, dense.out()), "range dense conversion");
    const PetscScalar* entries = nullptr;
    check(MatDenseGetArrayRead(dense, &entries), "range dense storage");
    std::vector<double> a(static_cast<std::size_t>(m) * n), rhs(static_cast<std::size_t>(m));
    double norm = 0;
    for (PetscBLASInt i = 0; i < m; ++i) {
        rhs[static_cast<std::size_t>(i)] = target[static_cast<std::size_t>(free[i])];
        norm += rhs[static_cast<std::size_t>(i)] * rhs[static_cast<std::size_t>(i)];
        for (PetscBLASInt j = 0; j < n; ++j)
            a[static_cast<std::size_t>(j) * m + i] = entries[j * rows + free[i]];
    }
    check(MatDenseRestoreArrayRead(dense, &entries), "range dense restore");
    const auto original = a;
    const auto original_rhs = rhs;
    const PetscBLASInt nrhs = 1, lwork = std::max(1, 64 * (m + n));
    PetscBLASInt info = 0, rank = 0;
    const double rcond = -1;
    std::vector<double> singular_values(static_cast<std::size_t>(n));
    std::vector<double> work(static_cast<std::size_t>(lwork));
    LAPACKgelss_(&m,
                 &n,
                 &nrhs,
                 a.data(),
                 &m,
                 rhs.data(),
                 &m,
                 singular_values.data(),
                 &rcond,
                 &rank,
                 work.data(),
                 &lwork,
                 &info);
    require(info == 0, "independent least squares SVD succeeds");
    double residual = 0;
    for (PetscBLASInt i = 0; i < m; ++i) {
        double r = -original_rhs[static_cast<std::size_t>(i)];
        for (PetscBLASInt j = 0; j < n; ++j)
            r += original[static_cast<std::size_t>(j) * m + i] * rhs[static_cast<std::size_t>(j)];
        residual += r * r;
    }
    return std::sqrt(residual / std::max(norm, std::numeric_limits<double>::min()));
}

std::vector<double> rigid(const ColaggCoordinates& xyz, int mode) {
    std::vector<double> result(3 * xyz.x.size(), 0.);
    for (std::size_t i = 0; i < xyz.x.size(); ++i) {
        if (mode < 3)
            result[3 * i + mode] = 1;
        else if (mode == 3) {
            result[3 * i + 1] = -xyz.z[i];
            result[3 * i + 2] = xyz.y[i];
        } else if (mode == 4) {
            result[3 * i] = xyz.z[i];
            result[3 * i + 2] = -xyz.x[i];
        } else {
            result[3 * i] = -xyz.y[i];
            result[3 * i + 1] = xyz.x[i];
        }
    }
    return result;
}

double check_rbm(Fixture& f, const ColaggHierarchy& h, bool trial_modes) {
    auto p12 = product(h.P1, h.P2);
    auto full = product(f.P, p12);
    double maximum = 0;
    for (int mode = 0; mode < 6; ++mode) {
        const auto q1 = rigid(f.low.xyz, mode), q2 = rigid(f.high.xyz, mode);
        maximum = std::max({maximum,
                            range_residual(h.P1, q1, f.low.constraints.essential_dofs),
                            range_residual(p12, q1, f.low.constraints.essential_dofs),
                            range_residual(full, q2, f.high.constraints.essential_dofs)});
    }
    require(maximum <= 1e-12,
            "free-row RBM residual for P1/P1P2/Q2 composition <= 1e-12; got " +
                std::to_string(maximum));
    if (trial_modes) {
        // Local tests avoid hundreds of global dense QR factorizations. Discover
        // the P1 support for each aggregate, then test all five physical trials.
        std::map<std::pair<int, int>, std::vector<std::size_t>> groups;
        for (std::size_t i = 0; i < f.low.xyz.z.size(); ++i)
            groups[{f.low.maps.column_id[i], f.low.maps.layer_lo[i]}].push_back(i);
        for (const auto& [key, nodes] : groups) {
            (void)key;
            std::vector<PetscInt> rows, columns;
            std::set<PetscInt> active;
            for (const auto node : nodes)
                for (int c = 0; c < 3; ++c) {
                    const auto row = static_cast<PetscInt>(3 * node + c);
                    rows.push_back(row);
                    PetscInt count = 0;
                    const PetscInt* index = nullptr;
                    const PetscScalar* data = nullptr;
                    check(MatGetRow(h.P1, row, &count, &index, &data), "P1 support");
                    for (PetscInt j = 0; j < count; ++j)
                        if (std::abs(data[j]) > 0)
                            active.insert(index[j]);
                    check(MatRestoreRow(h.P1, row, &count, &index, &data), "P1 support restore");
                }
            columns.assign(active.begin(), active.end());
            IS row_is = nullptr, col_is = nullptr;
            check(ISCreateGeneral(PETSC_COMM_SELF,
                                  static_cast<PetscInt>(rows.size()),
                                  rows.data(),
                                  PETSC_COPY_VALUES,
                                  &row_is),
                  "local trial rows");
            check(ISCreateGeneral(PETSC_COMM_SELF,
                                  static_cast<PetscInt>(columns.size()),
                                  columns.data(),
                                  PETSC_COPY_VALUES,
                                  &col_is),
                  "local trial columns");
            Matrix local;
            const auto error =
                MatCreateSubMatrix(h.P1, row_is, col_is, MAT_INITIAL_MATRIX, local.out());
            ISDestroy(&row_is);
            ISDestroy(&col_is);
            check(error, "local trial matrix");
            double zc = 0;
            for (const auto node : nodes)
                zc += f.low.xyz.z[node] / static_cast<double>(nodes.size());
            for (int mode = 0; mode < (nodes.size() == 1 ? 3 : 5); ++mode) {
                std::vector<double> trial(rows.size(), 0.);
                for (std::size_t n = 0; n < nodes.size(); ++n) {
                    if (mode < 3)
                        trial[3 * n + mode] = 1;
                    else
                        trial[3 * n + (mode == 3 ? 1 : 0)] =
                            (mode == 3 ? -1 : 1) * (f.low.xyz.z[nodes[n]] - zc);
                }
                require(range_residual(local, trial, {}) <= 1e-14,
                        "each column-layer P1 trial is reproduced to 1e-14");
            }
        }
    }
    return maximum;
}

std::vector<PetscInt> essential_columns(Mat p, const std::vector<PetscInt>& fine_pins) {
    std::vector<PetscInt> result;
    for (const auto row : fine_pins) {
        PetscInt n = 0;
        const PetscInt* columns = nullptr;
        const PetscScalar* entries = nullptr;
        check(MatGetRow(p, row, &n, &columns, &entries), "essential transfer row");
        int nonzero = 0;
        PetscInt unit = -1;
        for (PetscInt j = 0; j < n; ++j)
            if (std::abs(entries[j]) > 1e-12) {
                ++nonzero;
                if (std::abs(entries[j] - 1) <= 1e-12)
                    unit = columns[j];
            }
        check(MatRestoreRow(p, row, &n, &columns, &entries), "essential row restore");
        require(nonzero == 1 && unit >= 0, "G6 retained essential transfer row is a unit vector");
        result.push_back(unit);
    }
    require(std::set<PetscInt>(result.begin(), result.end()).size() == 6,
            "G6 retains six distinct essential coarse columns");
    return result;
}

void check_rap(Mat fine, Mat p, Mat coarse) {
    Matrix expected, difference;
    check(MatPtAP(fine, p, MAT_INITIAL_MATRIX, PETSC_DEFAULT, expected.out()), "independent RAP");
    check(MatDuplicate(expected, MAT_COPY_VALUES, difference.out()), "RAP difference");
    check(MatAXPY(difference, -1, coarse, DIFFERENT_NONZERO_PATTERN), "RAP subtraction");
    PetscReal error = 0, norm = 0;
    check(MatNorm(difference, NORM_FROBENIUS, &error), "RAP difference norm");
    check(MatNorm(expected, NORM_FROBENIUS, &norm), "RAP reference norm");
    require(error / norm <= 1e-12, "stored coarse operator equals explicit P^T A P");
    PetscInt block = 0;
    check(MatGetBlockSize(coarse, &block), "modal block size");
    require(block == 1, "modal operators have block size 1");
    PetscBool aij = PETSC_FALSE;
    check(PetscObjectTypeCompare(reinterpret_cast<PetscObject>(coarse), MATSEQAIJ, &aij),
          "modal matrix type");
    require(aij == PETSC_TRUE, "modal operators use sequential AIJ");
}

struct Spd {
    std::string method;
    double lambda = 0;
};

Spd check_spd(Mat a, Mat prolongation, const std::vector<PetscInt>& fine_pins) {
    PetscBool symmetric = PETSC_FALSE;
    check(MatIsSymmetric(a, 1e-12, &symmetric), "coarse symmetry");
    require(symmetric == PETSC_TRUE, "coarse symmetry flag at 1e-12");
    const auto retained = essential_columns(prolongation, fine_pins);
    for (const auto i : retained) {
        PetscScalar diagonal = 0;
        check(MatGetValues(a, 1, &i, 1, &i, &diagonal), "essential coarse diagonal");
        require(std::abs(diagonal - 1) <= 1e-12, "six retained essential coarse diagonals equal 1");
    }
    PetscInt n = 0;
    check(MatGetSize(a, &n, nullptr), "coarse order");
    Spd result;
    if (n <= 4000) {
        result.method = "dense_eig";
        Matrix dense;
        check(MatConvert(a, MATSEQDENSE, MAT_INITIAL_MATRIX, dense.out()), "SPD dense conversion");
        PetscScalar* entries = nullptr;
        check(MatDenseGetArray(dense, &entries), "SPD dense storage");
        const auto size = static_cast<PetscBLASInt>(n);
        const PetscBLASInt lwork = std::max(1, 64 * size);
        PetscBLASInt info = 0;
        std::vector<double> eigenvalues(static_cast<std::size_t>(n)),
            work(static_cast<std::size_t>(lwork));
        LAPACKsyev_(
            "N", "U", &size, entries, &size, eigenvalues.data(), work.data(), &lwork, &info);
        check(MatDenseRestoreArray(dense, &entries), "SPD dense restore");
        require(info == 0 && !eigenvalues.empty(), "coarse symmetric eigenvalue computation");
        result.lambda = eigenvalues.front();
        require(result.lambda > 0, "algebraic minimum coarse eigenvalue > 0");
    } else {
        result.method = "cholesky";
        Preconditioner pc;
        check(PCCreate(PETSC_COMM_SELF, pc.out()), "SPD PC");
        check(PCSetOperators(pc, a, a), "SPD operators");
        check(PCSetType(pc, PCCHOLESKY), "SPD Cholesky type");
        check(PCFactorSetMatSolverType(pc, MATSOLVERPETSC), "native Cholesky");
        check(PCFactorSetMatOrderingType(pc, MATORDERINGND), "Cholesky ND");
        check(PCFactorSetShiftType(pc, MAT_SHIFT_NONE), "unshifted Cholesky");
        check(PCSetUp(pc), "positive unshifted Cholesky", 3);
        PCFailedReason reason = PC_NOERROR;
        check(PCGetFailedReason(pc, &reason), "Cholesky factor reason");
        require(reason == PC_NOERROR, "coarse Cholesky has no zero pivot", 3);
    }
    Preconditioner lu;
    check(PCCreate(PETSC_COMM_SELF, lu.out()), "coarse LU PC");
    check(PCSetOperators(lu, a, a), "coarse LU operators");
    check(PCSetType(lu, PCLU), "coarse LU");
    check(PCFactorSetMatSolverType(lu, MATSOLVERPETSC), "native coarse LU");
    check(PCFactorSetMatOrderingType(lu, MATORDERINGND), "coarse ND");
    check(PCFactorSetShiftType(lu, MAT_SHIFT_NONE), "unshifted coarse LU");
    check(PCSetUp(lu), "coarse LU has no zero pivot", 3);
    PCFailedReason reason = PC_NOERROR;
    check(PCGetFailedReason(lu, &reason), "LU factor reason");
    require(reason == PC_NOERROR, "coarse LU has no zero pivot", 3);
    return result;
}

void check_transfer(Fixture& f) {
    mfem::PRefinementTransferOperator oracle(f.fes1, f.fes2);
    std::mt19937_64 random(20261127);
    std::uniform_real_distribution<double> distribution(-1., 1.);
    mfem::Vector source(f.fes1.GetVSize()), expected(f.fes2.GetVSize());
    Vector actual;
    check(MatCreateVecs(f.P, nullptr, actual.out()), "transfer destination");
    for (int probe = 0; probe < 100; ++probe) {
        for (int i = 0; i < source.Size(); ++i)
            source[i] = distribution(random);
        oracle.Mult(source, expected);
        auto input = petsc_vector(source);
        check(MatMult(f.P, input, actual), "geometric transfer probe");
        const auto output = values(actual);
        for (int i = 0; i < expected.Size(); ++i)
            require(std::abs(output[static_cast<std::size_t>(i)] - expected[i]) <= 1e-14,
                    "geometric tensor transfer matches MFEM on 100 fixed-seed probes");
    }
}

void test_maps() {
    check_cli();
    const Case spec{"maps", 4, 2, 2, 2, .5, 3.3, 1};
    Fixture f(spec);
    // Five z planes, 15 nodes each. Literal expectations, in tensor order;
    // actual maps stay in MFEM order and are indexed through physical coordinates.
    const std::array<int, 75> columns{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
                                      0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
                                      0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
                                      0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
                                      0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14};
    const std::array<int, 75> lo{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                                 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
    const std::array<int, 75> hi{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1,
                                 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                                 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
    require(f.low.xyz.x.size() == 75, "maps fixture has exactly 75 Q1 nodes");
    std::set<int> visited;
    for (std::size_t n = 0; n < 75; ++n) {
        const int i = static_cast<int>(std::lround(4 * f.low.xyz.x[n]));
        const int j = static_cast<int>(std::lround(4 * f.low.xyz.y[n]));
        const int k = static_cast<int>(std::lround(4 * f.low.xyz.z[n] / spec.height()));
        const auto index = static_cast<std::size_t>(i + 5 * j + 15 * k);
        require(index < 75 && visited.insert(static_cast<int>(index)).second,
                "each handwritten map entry is visited exactly once");
        require(f.low.maps.column_id[n] == columns[index], "handwritten column_id array");
        require(f.low.maps.layer_lo[n] == lo[index], "handwritten layer_lo array");
        require(f.low.maps.layer_hi[n] == hi[index], "handwritten layer_hi array");
    }
    auto h = hierarchy(f);
    // 15 columns * (rank 5 lower layer + rank 5 upper layer).
    require(h.n_colagg == 150 && h.n_rank3_aggregates_p1 == 0,
            "interface nodes belong to layer_lo, retaining two rank-5 aggregates per column");
}

template <typename F>
void unsupported(F&& call, const std::string& field) {
    bool rejected = false;
    try {
        call();
    } catch (const ColaggUnsupported& error) {
        rejected = std::string(error.what()).find(field) != std::string::npos;
    }
    require(rejected, "invalid input must throw ColaggUnsupported naming " + field);
}

void test_validation(Fixture& f, const ColaggHierarchy& h) {
    const auto build = [&](Mat a,
                           const ColaggMaps& maps,
                           const ColaggCoordinates& xyz,
                           const ColaggConstraints& constraints,
                           ColaggOptions options = {}) {
        (void)build_colagg_hierarchy(a, maps, xyz, constraints, options);
    };
    unsupported([&] { build(nullptr, f.low.maps, f.low.xyz, f.low.constraints); }, "A_q1");
    for (int which = 0; which < 3; ++which) {
        auto maps = f.low.maps;
        auto& entries = which == 0 ? maps.column_id : which == 1 ? maps.layer_lo : maps.layer_hi;
        entries.pop_back();
        unsupported([&] { build(f.low.A, maps, f.low.xyz, f.low.constraints); },
                    which == 0   ? "column_id"
                    : which == 1 ? "layer_lo"
                                 : "layer_hi");
    }
    for (int which = 0; which < 3; ++which) {
        auto xyz = f.low.xyz;
        auto& entries = which == 0 ? xyz.x : which == 1 ? xyz.y : xyz.z;
        entries.clear();
        unsupported([&] { build(f.low.A, f.low.maps, xyz, f.low.constraints); },
                    which == 0   ? "x"
                    : which == 1 ? "y"
                                 : "z");
        xyz = f.low.xyz;
        auto& finite = which == 0 ? xyz.x : which == 1 ? xyz.y : xyz.z;
        finite[0] = std::numeric_limits<double>::quiet_NaN();
        unsupported([&] { build(f.low.A, f.low.maps, xyz, f.low.constraints); },
                    which == 0   ? "x"
                    : which == 1 ? "y"
                                 : "z");
    }
    for (int kind = 0; kind < 4; ++kind) {
        auto constraints = f.low.constraints;
        if (kind == 0)
            constraints.essential_dofs.clear();
        else if (kind == 1)
            constraints.essential_dofs.pop_back();
        else
            constraints.essential_dofs[0] = kind == 2 ? constraints.essential_dofs[1] : -1;
        unsupported([&] { build(f.low.A, f.low.maps, f.low.xyz, constraints); }, "essential_dofs");
    }
    Matrix wrong;
    check(MatDuplicate(f.low.A, MAT_COPY_VALUES, wrong.out()), "invalid matrix fixture");
    check(MatSetBlockSize(wrong, 1), "wrong block size");
    unsupported([&] { build(wrong, f.low.maps, f.low.xyz, f.low.constraints); }, "block");
    Matrix dense, rectangular, empty;
    check(MatConvert(f.low.A, MATSEQDENSE, MAT_INITIAL_MATRIX, dense.out()),
          "invalid dense fixture");
    unsupported([&] { build(dense, f.low.maps, f.low.xyz, f.low.constraints); }, "AIJ");
    check(MatCreateSeqAIJ(PETSC_COMM_SELF, 6, 9, 0, nullptr, rectangular.out()),
          "rectangular fixture");
    unsupported([&] { build(rectangular, f.low.maps, f.low.xyz, f.low.constraints); }, "square");
    check(MatCreateSeqAIJ(PETSC_COMM_SELF, 0, 0, 0, nullptr, empty.out()), "empty fixture");
    unsupported([&] { build(empty, {}, {}, {}); }, "A_q1");
    auto maps = f.low.maps;
    maps.column_id[0] = *std::max_element(maps.column_id.begin(), maps.column_id.end()) + 2;
    unsupported([&] { build(f.low.A, maps, f.low.xyz, f.low.constraints); }, "column_id");
    maps = f.low.maps;
    maps.layer_lo[0] = -1;
    unsupported([&] { build(f.low.A, maps, f.low.xyz, f.low.constraints); }, "layer_lo");
    Solver ksp;
    check(KSPCreate(PETSC_COMM_SELF, ksp.out()), "validation KSP");
    unsupported([&] { setup_colagg_ksp(ksp, f.high.A, h, f.high.A, nullptr); }, "P_q2q1");
    unsupported([&] { setup_colagg_ksp(ksp, f.high.A, h, nullptr, f.P); }, "A_q2");
    unsupported([&] { setup_colagg_ksp(ksp, f.low.A, h, f.high.A, f.P); }, "A_fine");
    unsupported([&] { setup_colagg_ksp(ksp, wrong, h, nullptr, nullptr); }, "A_fine");
    unsupported([&] { setup_colagg_ksp(ksp, f.high.A, h, f.high.A, f.low.A); }, "P_q2q1");
    ColaggOptions options;
    options.inplane_m = 0;
    unsupported([&] { build(f.low.A, f.low.maps, f.low.xyz, f.low.constraints, options); },
                "inplane_m");
    options = {};
    options.rtol = -1;
    unsupported([&] { setup_colagg_ksp(ksp, f.low.A, h, nullptr, nullptr, options); }, "rtol");
}

void test_rbm() {
    Fixture f(small);
    for (int mode = 0; mode < 6; ++mode)
        require(range_residual(f.P, rigid(f.high.xyz, mode), {}) <= 1e-12,
                "independent geometric transfer/least-squares oracle preserves rigid modes");
    auto h = hierarchy(f);
    check_rbm(f, h, true);
    ColaggOptions unsmoothed;
    unsmoothed.smoothed_inplane = false;
    auto control = hierarchy(f, unsmoothed);
    check_rbm(f, control, true);
    test_validation(f, h);
}

void test_rap_spd() {
    Fixture f(small);
    for (const bool three : {false, true}) {
        ColaggOptions options;
        options.three_level = three;
        auto h = hierarchy(f, options);
        check_rap(f.low.A, h.P1, h.A1);
        if (three)
            check_spd(h.A1, h.P1, f.low.constraints.essential_dofs);
        else {
            check_rap(h.A1, h.P2, h.A0);
            auto composed = product(h.P1, h.P2);
            check_spd(h.A0, composed, f.low.constraints.essential_dofs);
        }
    }
    ColaggOptions options;
    options.smoothed_inplane = false;
    auto h = hierarchy(f, options);
    auto composed = product(h.P1, h.P2);
    check_spd(h.A0, composed, f.low.constraints.essential_dofs);
}

void test_galerkin() {
    Fixture f(small);
    check_transfer(f);
    Matrix rap, difference;
    check(MatPtAP(f.high.A, f.P, MAT_INITIAL_MATRIX, PETSC_DEFAULT, rap.out()), "Q2/Q1 Galerkin");
    check(MatDuplicate(f.low.A, MAT_COPY_VALUES, difference.out()), "Galerkin difference");
    check(MatAXPY(difference, -1, rap, DIFFERENT_NONZERO_PATTERN), "Galerkin subtraction");
    PetscReal error = 0, norm = 0;
    check(MatNorm(difference, NORM_FROBENIUS, &error), "Galerkin error norm");
    check(MatNorm(f.low.A, NORM_FROBENIUS, &norm), "Galerkin reference norm");
    // Literal brief requirement. Raw geometric P and independent DIAG_ONE
    // elimination need a constraint-policy ruling; do not silently weaken this.
    std::cerr << "Galerkin fixture: relative Frobenius difference = " << std::setprecision(17)
              << error / norm << '\n';
    require(error / norm <= 1e-12,
            "eliminated Galerkin vs rediscretized Q1 relative Frobenius <= 1e-12");
    // This identity depends only on the independently assembled fixture and
    // geometric transfer. Check it before calling the aggregation component so
    // a missing hierarchy cannot mask an incompatible constraint definition.
    auto h = hierarchy(f);
    (void)h;
}

Vector duplicate(Vec source) {
    Vector result;
    check(VecDuplicate(source, result.out()), "duplicate vector");
    return result;
}

double norm(Vec vector, NormType type) {
    PetscReal result = 0;
    check(VecNorm(vector, type, &result), "vector norm");
    return result;
}

Vector residual(Mat a, Vec b, Vec x) {
    auto result = duplicate(b);
    check(MatMult(a, x, result), "independent A*x");
    check(VecAYPX(result, -1, b), "explicit b-A*x");
    return result;
}

double relative_difference(Vec x, Vec reference) {
    auto delta = duplicate(x);
    check(VecCopy(x, delta), "difference copy");
    check(VecAXPY(delta, -1, reference), "solution difference");
    return norm(delta, NORM_INFINITY) / norm(reference, NORM_INFINITY);
}

Vector reference_lu(Fixture& f) {
    Solver lu;
    check(KSPCreate(PETSC_COMM_SELF, lu.out()), "reference LU KSP");
    check(KSPSetOperators(lu, f.high.A, f.high.A), "identical reference operator");
    check(KSPSetType(lu, KSPPREONLY), "reference preonly");
    PC pc = nullptr;
    check(KSPGetPC(lu, &pc), "reference PC");
    check(PCSetType(pc, PCLU), "reference LU");
    check(PCFactorSetMatSolverType(pc, MATSOLVERPETSC), "native reference LU");
    check(PCFactorSetMatOrderingType(pc, MATORDERINGND), "reference ND");
    check(PCFactorSetShiftType(pc, MAT_SHIFT_NONE), "reference no shift");
    check(KSPSetUp(lu), "reference LU factorization", 3);
    auto x = duplicate(f.high.b);
    check(KSPSolve(lu, f.high.b, x), "reference LU solve", 3);
    for (int step = 0; step < 3; ++step) {
        auto r = residual(f.high.A, f.high.b, x);
        if (norm(r, NORM_2) / norm(f.high.b, NORM_2) <= 1e-12)
            break;
        auto correction = duplicate(x);
        check(KSPSolve(lu, r, correction), "reference refinement solve", 3);
        check(VecAXPY(x, 1, correction), "reference refinement correction");
    }
    KSPConvergedReason reason = KSP_CONVERGED_ITERATING;
    check(KSPGetConvergedReason(lu, &reason), "reference LU reason");
    require(reason > 0, "reference LU has no zero pivot", 3);
    require(relative_difference(x, f.high.exact) <= 1e-6, "reference LU R1 <= 1e-6");
    Mat factor = nullptr;
    check(PCFactorGetMatrix(pc, &factor), "reference LU factor matrix");
    MatInfo info{};
    check(MatGetInfo(factor, MAT_LOCAL, &info), "reference LU factor statistics");
    const char* factor_type = nullptr;
    check(MatGetType(factor, &factor_type), "reference LU factor type");
    std::cerr << "Native PETSc reference factor: type = " << factor_type
              << ", nnz = " << std::setprecision(17) << info.nz_used
              << ", MatGetInfo.memory = " << info.memory << '\n';
    return x;
}

double top_pv(Fixture& f, Vec x) {
    const auto data = values(x);
    std::vector<std::size_t> top;
    for (std::size_t i = 0; i < f.high.xyz.z.size(); ++i)
        if (std::abs(f.high.xyz.z[i] - f.spec.height()) <= 1e-13 * f.spec.height())
            top.push_back(i);
    const auto m = static_cast<PetscBLASInt>(top.size());
    const PetscBLASInt n = 3, nrhs = 1, lwork = std::max(1, 64 * m);
    require(m > n, "top surface plane fit is overdetermined");
    std::vector<double> a(static_cast<std::size_t>(3 * m)), rhs(static_cast<std::size_t>(m)),
        work(static_cast<std::size_t>(lwork));
    for (PetscBLASInt i = 0; i < m; ++i) {
        const auto node = top[static_cast<std::size_t>(i)];
        a[i] = 1;
        a[m + i] = f.high.xyz.x[node];
        a[2 * m + i] = f.high.xyz.y[node];
        rhs[static_cast<std::size_t>(i)] = data[3 * node + 2];
    }
    PetscBLASInt info = 0;
    LAPACKgels_("N", &m, &n, &nrhs, a.data(), &m, rhs.data(), &m, work.data(), &lwork, &info);
    require(info == 0, "independent top-surface plane fit");
    double minimum = std::numeric_limits<double>::infinity(), maximum = -minimum;
    for (const auto node : top) {
        const double detrended =
            data[3 * node + 2] - rhs[0] - rhs[1] * f.high.xyz.x[node] - rhs[2] * f.high.xyz.y[node];
        minimum = std::min(minimum, detrended);
        maximum = std::max(maximum, detrended);
    }
    require(maximum > minimum, "analytic thermal bow has positive detrended PV");
    return maximum - minimum;
}

void check_setup(
    KSP ksp, Fixture& f, const ColaggHierarchy& h, ColaggOptions options, bool q2 = true) {
    const char* type = nullptr;
    check(KSPGetType(ksp, &type), "outer KSP type");
    require(std::string(type) == KSPCG, "outer solver uses CG");
    KSPNormType norm_type;
    check(KSPGetNormType(ksp, &norm_type), "outer norm type");
    require(norm_type == KSP_NORM_UNPRECONDITIONED, "outer norm is unpreconditioned");
    PetscReal rtol = 0, atol = 1, dtol = 0;
    PetscInt maximum = 0;
    check(KSPGetTolerances(ksp, &rtol, &atol, &dtol, &maximum), "outer tolerances");
    require(std::abs(rtol - 1e-12) <= 1e-26 && std::abs(atol) <= 1e-30 && maximum == 1000,
            "rtol=1e-12, atol=0, maximum iterations=1000");
    PC pc = nullptr;
    check(KSPGetPC(ksp, &pc), "outer PC");
    check(PCGetType(pc, &type), "outer PC type");
    require(std::string(type) == PCMG, "colagg installs PCMG");
    PetscInt levels = 0;
    check(PCMGGetLevels(pc, &levels), "PCMG level count");
    require(levels == (q2 ? 4 : 3) - (options.three_level ? 1 : 0),
            "Q1/Q2/three_level level count");
    PCMGGalerkinType galerkin;
    check(PCMGGetGalerkin(pc, &galerkin), "Galerkin mode");
    require(galerkin == PC_MG_GALERKIN_NONE, "PCMG uses explicitly installed RAP operators");
    for (PetscInt level = 1; level < levels; ++level) {
        KSP smoother = nullptr;
        check(PCMGGetSmoother(pc, level, &smoother), "PCMG smoother");
        check(KSPGetType(smoother, &type), "smoother type");
        require(std::string(type) == KSPCHEBYSHEV, "every noncoarse level uses Chebyshev");
        check(KSPGetTolerances(smoother, nullptr, nullptr, nullptr, &maximum), "smoother degree");
        require(maximum == 2, "Chebyshev degree is fixed at 2");
        PC smooth_pc = nullptr;
        check(KSPGetPC(smoother, &smooth_pc), "smoother PC");
        check(PCGetType(smooth_pc, &type), "smoother PC type");
        const bool modal = !options.three_level && level == 1;
        require(std::string(type) == (modal ? PCSHELL : PCPBJACOBI),
                "A1 uses column PCSHELL, nodal levels use point-block Jacobi");
        Mat a = nullptr, p = nullptr;
        check(KSPGetOperators(smoother, &a, &p), "explicit level operator");
        Mat expected = level == levels - 1         ? (q2 ? f.high.A.value : f.low.A.value)
                       : level == levels - 2 && q2 ? f.low.A.value
                                                   : h.A1;
        require(a == expected && p == expected, "PCMG level has the exact explicit operator");
        Mat interpolation = nullptr;
        check(PCMGGetInterpolation(pc, level, &interpolation), "explicit level interpolation");
        Mat expected_interpolation = q2 && level == levels - 1              ? f.P.value
                                     : (!options.three_level && level == 1) ? h.P2
                                                                            : h.P1;
        require(interpolation == expected_interpolation, "PCMG level has the exact interpolation");
    }
    KSP coarse = nullptr;
    PC coarse_pc = nullptr;
    check(PCMGGetCoarseSolve(pc, &coarse), "coarse solver setup");
    check(KSPGetPC(coarse, &coarse_pc), "coarse solver PC");
    check(PCGetType(coarse_pc, &type), "coarse PC type");
    require(std::string(type) == PCLU, "coarse solve uses LU");
    MatSolverType package = nullptr;
    check(PCFactorGetMatSolverType(coarse_pc, &package), "coarse factor package");
    require(package && std::string(package) == MATSOLVERPETSC, "native PETSc coarse LU");
    MatFactorShiftType shift;
    check(PCFactorGetShiftType(coarse_pc, &shift), "coarse shift type");
    require(shift == MAT_SHIFT_NONE, "coarse LU has no diagonal shift");
}

double peak_rss() {
    rusage usage{};
    require(getrusage(RUSAGE_SELF, &usage) == 0, "getrusage succeeds");
#if defined(__APPLE__)
    return static_cast<double>(usage.ru_maxrss) / (1024 * 1024);
#else
    return static_cast<double>(usage.ru_maxrss) / 1024;
#endif
}

void safety_limit() {
    require(peak_rss() < 4096, "4096 MiB safety stop reached; stop the entire scan", 6);
}

struct Measurement {
    Case spec;
    ColaggOptions options;
    ColaggSolveRecord record;
    PetscInt n_dof = 0, fine_nnz = 0, rank3 = 0, deficient = 0;
    double r1 = 0, r2 = 0, pv = 0, rbm = 0;
    Spd spd;
    bool correct = false, gate_a1 = false, gate_b = false, gate_c = false;
    double setup_wu() const { return record.setup_seconds / record.wu_seconds; }
    double solve_proxy() const {
        return static_cast<double>(record.coarse_factor_nnz) / static_cast<double>(fine_nnz);
    }
};

Measurement measure(Fixture& f, ColaggOptions options = {}) {
    safety_limit();
    auto reference = reference_lu(f);
    safety_limit();
    auto h = hierarchy(f, options);
    check_rap(f.low.A, h.P1, h.A1);
    Measurement measured{};
    measured.spec = f.spec;
    measured.options = options;
    measured.rank3 = h.n_rank3_aggregates_p1;
    measured.deficient = h.n_rank_deficient_aggregates_p2;
    if (options.three_level)
        measured.spd = check_spd(h.A1, h.P1, f.low.constraints.essential_dofs);
    else {
        check_rap(h.A1, h.P2, h.A0);
        auto composed = product(h.P1, h.P2);
        measured.spd = check_spd(h.A0, composed, f.low.constraints.essential_dofs);
        // The S command separately checks all P1 trials. All measured cases
        // check the three composed RBM ranges required by the brief.
        measured.rbm = check_rbm(f, h, false);
    }
    safety_limit();
    Solver ksp;
    check(KSPCreate(PETSC_COMM_SELF, ksp.out()), "colagg KSP");
    setup_colagg_ksp(ksp, f.high.A, h, f.high.A, f.P, options);
    check_setup(ksp, f, h, options);
    auto x = duplicate(f.high.b);
    check(VecSet(x, 0), "zero initial iterate");
    measured.record = solve_colagg(ksp, f.high.b, x, f.high.A, options);
    const auto& record = measured.record;
    auto r = residual(f.high.A, f.high.b, x);
    const double true_residual = norm(r, NORM_2) / norm(f.high.b, NORM_2);
    require(std::isfinite(record.true_rel_residual) &&
                std::abs(record.true_rel_residual - true_residual) <=
                    1e-14 * std::max(true_residual, 1e-30),
            "record reports explicit true relative residual");
    KSPConvergedReason reason = KSP_CONVERGED_ITERATING;
    PetscInt iterations = 0;
    check(KSPGetConvergedReason(ksp, &reason), "measured KSP reason");
    check(KSPGetIterationNumber(ksp, &iterations), "measured iterations");
    require(record.reason == reason && record.iterations == static_cast<std::uint32_t>(iterations),
            "record reason and iterations match KSP");
    measured.gate_a1 = record.converged == PETSC_TRUE && reason > 0 && true_residual <= 1e-12 &&
                       iterations <= 1000;
    measured.r1 = relative_difference(x, f.high.exact);
    measured.r2 = relative_difference(x, reference);
    measured.pv = std::abs(top_pv(f, x) - top_pv(f, reference)) / top_pv(f, reference);
    measured.correct = measured.r1 <= 1e-6 && measured.r2 <= 1e-6 && measured.pv <= 1e-6;
    PetscReal anorm = 0;
    check(MatNorm(f.high.A, NORM_INFINITY, &anorm), "exact matrix infinity norm");
    const double xnorm = norm(x, NORM_INFINITY), bnorm = norm(f.high.b, NORM_INFINITY);
    const double omega = norm(r, NORM_INFINITY) / (anorm * xnorm + bnorm);
    const double floor = std::ldexp(1., -53) * anorm * xnorm / bnorm;
    require(std::abs(record.omega_inf - omega) <= 1e-14 * std::max(omega, 1e-30),
            "record exact infinity-norm backward error");
    require(std::abs(record.floor_theory - floor) <= 1e-14 * std::max(floor, 1e-30),
            "record theoretical roundoff floor");
    require(record.wu_seconds > 0 && record.setup_seconds > 0 && record.solve_seconds > 0,
            "measured setup, solve, and WU times are positive");
    const double digits = -std::log10(true_residual);
    const double expected_wu = record.solve_seconds / (record.wu_seconds * digits);
    require(std::isfinite(expected_wu) &&
                std::abs(record.wu_per_digit - expected_wu) <= 1e-12 * std::max(1., expected_wu),
            "WU/digit uses the explicit final residual");
    require(record.peak_rss_mib > 0 && record.peak_rss_mib <= peak_rss() + 1,
            "record platform-correct peak RSS");
    measured.gate_b = record.peak_rss_mib <= 15360;
    measured.gate_c = record.wu_per_digit <= 15;
    check(MatGetSize(f.high.A, &measured.n_dof, nullptr), "measured fine DOFs");
    MatInfo info{};
    check(MatGetInfo(f.high.A, MAT_LOCAL, &info), "fine nnz");
    measured.fine_nnz = static_cast<PetscInt>(info.nz_used);
    PC mg = nullptr;
    KSP coarse = nullptr;
    PC lu = nullptr;
    Mat factor = nullptr, coarse_a = options.three_level ? h.A1 : h.A0;
    check(KSPGetPC(ksp, &mg), "factor MG");
    check(PCMGGetCoarseSolve(mg, &coarse), "factor coarse KSP");
    check(KSPGetPC(coarse, &lu), "factor coarse PC");
    check(PCFactorGetMatrix(lu, &factor), "coarse factor matrix");
    check(MatGetInfo(factor, MAT_LOCAL, &info), "coarse factor statistics");
    require(record.coarse_factor_nnz == static_cast<PetscInt>(info.nz_used),
            "factor nnz comes from MatGetInfo");
    // Keep the specified metric. PETSc 3.26 SeqAIJ reports zero memory; an
    // alternative needs approval and must not be silently substituted here.
    require(std::abs(record.coarse_factor_bytes - info.memory) <= 1e-12,
            "factor bytes use the brief's MatGetInfo.memory metric");
    check(MatGetInfo(coarse_a, MAT_LOCAL, &info), "coarse operator nnz");
    PetscInt coarse_n = 0;
    check(MatGetSize(coarse_a, &coarse_n, nullptr), "coarse operator size");
    require(record.coarse_n == coarse_n && record.coarse_nnz == static_cast<PetscInt>(info.nz_used),
            "coarse dimensions/nnz reflect actual operator");
    require(record.coarse_factor_seconds >= 0 && record.coarse_solve_seconds >= 0,
            "separate factor and accumulated coarse solve times");
    safety_limit();
    return measured;
}

void test_analytic() {
    Fixture f(small);
    const auto result = measure(f);
    require(result.gate_a1, "S converged with explicit true residual <= 1e-12", 6);
    require(result.correct, "S iterative/LU R1, displacement R2, and detrended PV R2 <= 1e-6");
    // Q1 mode must retain the original A_q1 identity and omit the Q2 level.
    auto h = hierarchy(f);
    Solver ksp;
    check(KSPCreate(PETSC_COMM_SELF, ksp.out()), "Q1 KSP");
    setup_colagg_ksp(ksp, f.low.A, h, nullptr, nullptr);
    check_setup(ksp, f, h, {}, false);
}

const std::string alternatives =
    "备选方案\n\n"
    "1. **面内半粗化配线光滑。** 在 L1 之后不用 4×4 "
    "聚合，而沿面内一个方向半粗化，并在强耦合方向做线 Jacobi / 线 Gauss–Seidel。文献：Trottenberg, "
    "Oosterlee, Schüller 2001《Multigrid》§5.1；Schaffer 1998, SIAM J. Sci. Comput. 20(1):228。\n"
    "2. **粗层改用 BoomerAMG，带刚体插值。** L1 之后不再做几何面内聚合 + LU，而把 A_1 交给 "
    "`PCHYPRE` BoomerAMG，经 `HYPRE_BoomerAMGSetInterpVectors` 传入 6 个刚体模（Baker, Kolev, Yang "
    "2010, NLAA 17:495–517, doi 10.1002/nla.688；Henson & Yang 2002, Appl. Numer. Math. "
    "41:155）。注意：FVM 离线「colagg + 粗层 GAMG」在 thin1000 上曾 1000 步不收敛（STATE-1127 "
    "A4-G），这条备选不是无条件更优，必须另开卡实测。\n";

std::string quoted(const std::string& value) {
    std::ostringstream output;
    output << '"';
    for (const unsigned char c : value) {
        if (c == '"' || c == '\\')
            output << '\\' << c;
        else if (c < 32)
            output << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c);
        else
            output << c;
    }
    output << '"';
    return output.str();
}

struct JsonValue {
    char type;
    std::string text;
};
JsonValue number(double value) {
    require(std::isfinite(value), "JSON metrics must be finite");
    std::ostringstream output;
    output << std::setprecision(17) << value;
    return {'n', output.str()};
}
JsonValue boolean(bool value) {
    return {'b', value ? "true" : "false"};
}
JsonValue string(const std::string& value) {
    return {'s', quoted(value)};
}

void write_json(std::ostream& output, const Measurement& m) {
    const auto& r = m.record;
    std::map<std::string, JsonValue> row{
        {"group", string(m.spec.group)},
        {"nx", number(m.spec.nx)},
        {"ny", number(m.spec.ny)},
        {"nlayers", number(m.spec.nlayers)},
        {"kz", number(m.spec.kz)},
        {"ar", number(m.spec.ar)},
        {"e_ratio", number(m.spec.e_ratio)},
        {"three_level", boolean(m.options.three_level)},
        {"smoothed_inplane", boolean(m.options.smoothed_inplane)},
        {"n_dof", number(m.n_dof)},
        {"fine_nnz", number(m.fine_nnz)},
        {"iterations", number(r.iterations)},
        {"converged", boolean(r.converged == PETSC_TRUE)},
        {"ksp_reason", number(r.reason)},
        {"true_rel_residual", number(r.true_rel_residual)},
        {"omega_inf", number(r.omega_inf)},
        {"floor_theory", number(r.floor_theory)},
        {"setup_seconds", number(r.setup_seconds)},
        {"solve_seconds", number(r.solve_seconds)},
        {"wu_seconds", number(r.wu_seconds)},
        {"wu_per_digit", number(r.wu_per_digit)},
        {"setup_wu", number(m.setup_wu())},
        {"peak_rss_mib", number(r.peak_rss_mib)},
        {"coarse_n", number(r.coarse_n)},
        {"coarse_nnz", number(r.coarse_nnz)},
        {"coarse_factor_nnz", number(r.coarse_factor_nnz)},
        {"coarse_factor_bytes", number(r.coarse_factor_bytes)},
        {"coarse_factor_seconds", number(r.coarse_factor_seconds)},
        {"coarse_solve_seconds", number(r.coarse_solve_seconds)},
        {"coarse_solve_wu_per_iter",
         number(r.coarse_solve_seconds / std::max(1U, r.iterations) / r.wu_seconds)},
        {"coarse_solve_wu_proxy", number(m.solve_proxy())},
        {"coarse_spd_method", string(m.spd.method)},
        {"n_rank3_aggregates_p1", number(m.rank3)},
        {"n_rank_deficient_aggregates_p2", number(m.deficient)},
        {"r1_max_rel_err", number(m.r1)},
        {"r2_max_rel_diff", number(m.r2)},
        {"r2_pv_rel_diff", number(m.pv)},
        {"lambda_min_coarse",
         m.spd.method == "cholesky" ? JsonValue{'0', "null"} : number(m.spd.lambda)},
        {"rbm_max_rel_res", number(m.rbm)},
        {"correct", boolean(m.correct)},
        {"gate_a1", boolean(m.gate_a1)},
        {"gate_b", boolean(m.gate_b)},
        {"gate_c", boolean(m.gate_c)},
        {"error", m.correct && m.gate_a1 ? JsonValue{'0', "null"} : string("acceptance failure")}};
    // Independent literal schema: no cross-case keys are permitted in JSONL.
    const std::map<std::string, char> schema{{"group", 's'},
                                             {"nx", 'n'},
                                             {"ny", 'n'},
                                             {"nlayers", 'n'},
                                             {"kz", 'n'},
                                             {"ar", 'n'},
                                             {"e_ratio", 'n'},
                                             {"three_level", 'b'},
                                             {"smoothed_inplane", 'b'},
                                             {"n_dof", 'n'},
                                             {"fine_nnz", 'n'},
                                             {"iterations", 'n'},
                                             {"converged", 'b'},
                                             {"ksp_reason", 'n'},
                                             {"true_rel_residual", 'n'},
                                             {"omega_inf", 'n'},
                                             {"floor_theory", 'n'},
                                             {"setup_seconds", 'n'},
                                             {"solve_seconds", 'n'},
                                             {"wu_seconds", 'n'},
                                             {"wu_per_digit", 'n'},
                                             {"setup_wu", 'n'},
                                             {"peak_rss_mib", 'n'},
                                             {"coarse_n", 'n'},
                                             {"coarse_nnz", 'n'},
                                             {"coarse_factor_nnz", 'n'},
                                             {"coarse_factor_bytes", 'n'},
                                             {"coarse_factor_seconds", 'n'},
                                             {"coarse_solve_seconds", 'n'},
                                             {"coarse_solve_wu_per_iter", 'n'},
                                             {"coarse_solve_wu_proxy", 'n'},
                                             {"coarse_spd_method", 's'},
                                             {"n_rank3_aggregates_p1", 'n'},
                                             {"n_rank_deficient_aggregates_p2", 'n'},
                                             {"r1_max_rel_err", 'n'},
                                             {"r2_max_rel_diff", 'n'},
                                             {"r2_pv_rel_diff", 'n'},
                                             {"lambda_min_coarse", '?'},
                                             {"rbm_max_rel_res", 'n'},
                                             {"correct", 'b'},
                                             {"gate_a1", 'b'},
                                             {"gate_b", 'b'},
                                             {"gate_c", 'b'},
                                             {"error", '?'}};
    require(row.size() == schema.size(), "exact JSON key count");
    for (const auto& [key, type] : schema) {
        require(row.contains(key), "required JSON key: " + key);
        require(row.at(key).type == type ||
                    (type == '?' &&
                     (row.at(key).type == '0' || row.at(key).type == (key == "error" ? 's' : 'n'))),
                "JSON type: " + key);
    }
    require(m.spd.method == "dense_eig" || m.spd.method == "cholesky", "SPD method JSON enum");
    output << '{';
    bool first = true;
    for (const auto& [key, value] : row) {
        if (!first)
            output << ',';
        first = false;
        output << quoted(key) << ':' << value.text;
    }
    output << "}\n";
    output.flush();
    require(output.good(), "write results.jsonl");
}

void report_row(std::ostream& report, const Measurement& m) {
    report << "| " << m.spec.group << " | " << m.spec.nx << 'x' << m.spec.ny << " | " << m.spec.ar
           << " | " << m.spec.e_ratio << " | " << m.options.three_level << " | "
           << m.record.iterations << " | " << m.record.true_rel_residual << " | "
           << m.record.peak_rss_mib << " | " << m.record.wu_per_digit << " | "
           << m.record.coarse_factor_nnz << " | " << m.record.coarse_factor_bytes << " | "
           << m.solve_proxy() << " | " << (m.correct && m.gate_a1 ? "PASS" : "FAIL") << " |\n";
}

void test_scan(const Arguments& args) {
    std::filesystem::create_directories(args.out);
    std::ofstream json(args.out / "results.jsonl", std::ios::trunc);
    std::ofstream report(args.out / "report.md", std::ios::trunc);
    require(json.good() && report.good(), "create acceptance reports");
    report << "实测：只有成功完成测量的运行才写 JSON；未执行的运行不伪造指标。\n\n"
              "进程 RSS 为保守的组内累计峰值。内存门通过只表明本卡规模，实板门以 K1/E8 为准。\n\n"
              "| group | mesh | AR | E ratio | three_level | iterations | residual | RSS MiB | "
              "WU/digit | factor nnz | factor bytes | coarse WU proxy | correctness |\n"
              "|---|---|---|---|---|---|---|---|---|---|---|---|---|\n";
    try {
        // Exercise the actual entry point on S before allocating large cases.
        // With link stubs this fails an assertion, never a missing-symbol error.
        {
            Fixture preflight(small);
            auto h = hierarchy(preflight);
            (void)h;
        }
        if (args.command == "ar-scan") {
            const std::array<Case, 5> cases{{{"A", 20, 12, 3, 2, .6, 3.3, 1},
                                             {"A", 20, 12, 3, 2, .6, 33, 1},
                                             {"A", 20, 12, 3, 2, .6, 167, 1},
                                             {"A", 20, 12, 3, 2, .6, 33, 4.7e4},
                                             {"H", 40, 24, 3, 2, .6, 33, 1}}};
            std::vector<Measurement> runs;
            for (const auto& spec : cases) {
                safety_limit();
                Fixture f(spec);
                runs.push_back(measure(f));
                write_json(json, runs.back());
                report_row(report, runs.back());
            }
            require(runs.size() == 5, "exactly four A and one additional H records");
            const bool a2 = runs[0].gate_a1 &&
                            runs[1].record.iterations <= 1.5 * runs[0].record.iterations &&
                            runs[2].record.iterations <= 1.5 * runs[0].record.iterations;
            const bool a3 = runs[3].record.iterations <= 1.5 * runs[1].record.iterations;
            const bool a4 = runs[4].record.iterations <= std::ceil(1.3 * runs[1].record.iterations);
            report << "\ngate_a2: " << a2 << "\ngate_a3: " << a3 << "\ngate_a4: " << a4 << '\n';
            bool individual = true;
            for (const auto& run : runs)
                individual &= run.correct && run.gate_a1 && run.gate_b && run.gate_c;
            require(individual && a2 && a3 && a4, "A/H correctness and all three gates", 6);
        } else {
            Fixture f({"C", 32, 16, 6, 1, .5, 33, 1});
            ColaggOptions options;
            const auto four = measure(f, options);
            write_json(json, four);
            report_row(report, four);
            options.three_level = true;
            const auto three = measure(f, options);
            write_json(json, three);
            report_row(report, three);
            const bool nnz_lower = four.record.coarse_factor_nnz < three.record.coarse_factor_nnz;
            const bool bytes_lower =
                four.record.coarse_factor_bytes < three.record.coarse_factor_bytes;
            const bool wu_lower = four.solve_proxy() < three.solve_proxy();
            report << "\ncompare_nnz_lower: " << nnz_lower
                   << "\ncompare_bytes_lower: " << bytes_lower << "\ncompare_wu_lower: " << wu_lower
                   << '\n';
            require(
                four.correct && four.gate_a1 && nnz_lower && bytes_lower && wu_lower,
                "C four-level correctness/residual and strictly lower factor nnz/bytes/WU proxy",
                6);
        }
    } catch (const std::exception& error) {
        report << "\nFAIL: " << error.what() << "\n\n" << alternatives;
        report.flush();
        std::cerr << alternatives;
        throw;
    }
    report.flush();
    require(report.good(), "write report.md");
}

int run(const Arguments& args) {
    if (args.command == "maps")
        test_maps();
    else if (args.command == "rbm")
        test_rbm();
    else if (args.command == "rap-spd")
        test_rap_spd();
    else if (args.command == "galerkin-equiv")
        test_galerkin();
    else if (args.command == "analytic")
        test_analytic();
    else
        test_scan(args);
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    Arguments args;
    try {
        args = parse(std::vector<std::string>(argv + 1, argv + argc));
    } catch (const Failure& error) {
        std::cerr << error.what() << '\n';
        return error.code; // Parse before initialization and all report I/O.
    }
    if (PetscInitializeNoArguments() != PETSC_SUCCESS)
        return 5;
    PetscPushErrorHandler(PetscReturnErrorHandler, nullptr);
    int result = 0;
    try {
        result = run(args);
    } catch (const Failure& error) {
        std::cerr << "ASSERTION FAILED [" << args.command << "]: " << error.what() << '\n';
        result = error.code;
    } catch (const ColaggUnsupported& error) {
        std::cerr << "ASSERTION FAILED [" << args.command
                  << "]: valid synthetic fixture rejected: " << error.what() << '\n';
        result = 4;
    } catch (const std::exception& error) {
        std::cerr << "ASSERTION FAILED [" << args.command << "]: " << error.what() << '\n';
        result = 5;
    }
    PetscPopErrorHandler();
    PetscFinalize();
    return result;
}
