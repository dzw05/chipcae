#include "colagg.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mfem.hpp>
#include <numeric>
#include <optional>
#include <petscblaslapack.h>
#include <random>
#include <set>
#include <spawn.h>
#include <sstream>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <thread>
#include <type_traits>
#include <unistd.h>
#include <utility>
#include <vector>

extern char** environ;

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

// Keep independent regressions visible when the builder is still a link stub.
void run_checks(const std::vector<std::pair<std::string, std::function<void()>>>& cases) {
    std::optional<Failure> first;
    for (const auto& [name, test] : cases) {
        try {
            test();
        } catch (const Failure& error) {
            std::cerr << "FAIL [" << name << "]: " << error.what() << '\n';
            if (!first)
                first = error;
        }
    }
    if (first)
        throw *first;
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
using Container = Owner<PetscContainer, PetscContainerDestroy>;

static_assert(!std::is_copy_constructible_v<ColaggHierarchy>);
static_assert(!std::is_copy_assignable_v<ColaggHierarchy>);
static_assert(std::is_nothrow_move_constructible_v<ColaggHierarchy>);
static_assert(std::is_nothrow_move_assignable_v<ColaggHierarchy>);

void test_ownership() {
    // External references keep the objects alive so missing/double releases are
    // observable independently of aggregation and numerical rank policy.
    std::array<Matrix, 8> observers;
    bool moved_from_empty = false, assigned_from_empty = false, destination_preserved = false;
    bool replaced_released = true;
    {
        ColaggHierarchy source, destination;
        const std::array<Mat*, 8> slots{&source.P1,
                                        &source.A1,
                                        &source.P2,
                                        &source.A0,
                                        &destination.P1,
                                        &destination.A1,
                                        &destination.P2,
                                        &destination.A0};
        for (std::size_t i = 0; i < slots.size(); ++i) {
            check(MatCreateSeqAIJ(PETSC_COMM_SELF, 3, 3, 1, nullptr, observers[i].out()),
                  "ownership matrix");
            check(PetscObjectReference(reinterpret_cast<PetscObject>(observers[i].value)),
                  "independent ownership observer");
            *slots[i] = observers[i];
        }
        source.n_q1 = 18;
        source.n_colagg = 12;
        source.n_coarse = 6;
        source.n_rank3_aggregates_p1 = 2;
        source.n_rank_deficient_aggregates_p2 = 1;
        ColaggHierarchy moved(std::move(source));
        moved_from_empty = !source.P1 && !source.A1 && !source.P2 && !source.A0;
        destination = std::move(moved);
        assigned_from_empty = !moved.P1 && !moved.A1 && !moved.P2 && !moved.A0;
        destination_preserved =
            destination.P1 == observers[0].value && destination.A1 == observers[1].value &&
            destination.P2 == observers[2].value && destination.A0 == observers[3].value &&
            destination.n_q1 == 18 && destination.n_colagg == 12 && destination.n_coarse == 6 &&
            destination.n_rank3_aggregates_p1 == 2 &&
            destination.n_rank_deficient_aggregates_p2 == 1;
        for (std::size_t i = 4; i < observers.size(); ++i) {
            PetscInt references = 0;
            check(PetscObjectGetReference(reinterpret_cast<PetscObject>(observers[i].value),
                                          &references),
                  "replaced matrix reference count");
            replaced_released &= references == 1;
        }
    }
    bool destroyed = true;
    for (const auto& observer : observers) {
        PetscInt references = 0;
        check(PetscObjectGetReference(reinterpret_cast<PetscObject>(observer.value), &references),
              "destroyed hierarchy reference count");
        destroyed &= references == 1;
        // Release leaked ownership references after recording the failure so a
        // RED lifecycle regression does not itself leave PETSc objects behind.
        while (references > 1) {
            check(PetscObjectDereference(reinterpret_cast<PetscObject>(observer.value)),
                  "ownership-test cleanup");
            --references;
        }
    }
    run_checks(
        {{"move construction",
          [&] {
              require(moved_from_empty, "move construction must clear all four source Mat handles");
          }},
         {"move assignment",
          [&] {
              require(assigned_from_empty,
                      "move assignment must clear all four source Mat handles");
          }},
         {"move identity",
          [&] {
              require(destination_preserved,
                      "moves preserve matrix identity and hierarchy dimensions");
          }},
         {"move replacement",
          [&] {
              require(replaced_released,
                      "move assignment releases the destination's previous matrices");
          }},
         {"destruction", [&] {
              require(destroyed, "hierarchy destruction releases each owned Mat exactly once");
          }}});
}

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
    std::filesystem::path executable{};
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

void check_cli(const std::filesystem::path& executable) {
    const auto scratch =
        std::filesystem::temp_directory_path() / ("colagg-cli-" + std::to_string(getpid()));
    require(std::filesystem::create_directory(scratch), "create isolated CLI output directory");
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
        std::vector<std::string> storage{executable.string()};
        for (const auto& argument : args)
            storage.push_back(argument == "unused" || argument == "a" || argument == "b"
                                  ? (scratch / argument).string()
                                  : argument);
        std::vector<char*> argv;
        for (auto& argument : storage)
            argv.push_back(argument.data());
        argv.push_back(nullptr);
        pid_t child = 0;
        require(posix_spawn(&child, executable.c_str(), nullptr, nullptr, argv.data(), environ) ==
                    0,
                "launch real CLI regression");
        int status = 0;
        require(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
                    WEXITSTATUS(status) == 2,
                "real malformed CLI process exits 2");
        require(std::filesystem::is_empty(scratch), "invalid CLI must perform no report I/O");
    }
    require(std::filesystem::remove(scratch), "remove isolated CLI output directory");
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
    Matrix A, raw;
    Vector b, exact;
};

struct Fixture {
    Case spec;
    bool keep_raw;
    mfem::Mesh mesh;
    mfem::H1_FECollection q1{1, 3}, q2{2, 3};
    mfem::FiniteElementSpace fes1, fes2;
    Discretization low, high;
    Matrix P, Pc;

    explicit Fixture(Case input, bool raw_diagnostic = false)
        : spec(std::move(input)), keep_raw(raw_diagnostic),
          mesh(mfem::Mesh::MakeCartesian3D(spec.nx,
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
        check(MatDuplicate(P, MAT_COPY_VALUES, Pc.out()), "copy G6 transfer");
        const std::set<PetscInt> pinned(low.constraints.essential_dofs.begin(),
                                        low.constraints.essential_dofs.end());
        const std::set<PetscInt> fine_pinned(high.constraints.essential_dofs.begin(),
                                             high.constraints.essential_dofs.end());
        for (PetscInt row = 0; row < fes2.GetVSize(); ++row) {
            PetscInt count = 0;
            const PetscInt* columns = nullptr;
            const PetscScalar* entries = nullptr;
            check(MatGetRow(P, row, &count, &columns, &entries), "raw transfer row");
            for (PetscInt j = 0; j < count; ++j)
                if (pinned.contains(columns[j]) && !fine_pinned.contains(row))
                    check(MatSetValue(Pc, row, columns[j], 0., INSERT_VALUES),
                          "G6 free/pinned zero");
            check(MatRestoreRow(P, row, &count, &columns, &entries), "raw transfer restore");
        }
        check(MatAssemblyBegin(Pc, MAT_FINAL_ASSEMBLY), "G6 transfer assembly");
        check(MatAssemblyEnd(Pc, MAT_FINAL_ASSEMBLY), "G6 transfer assembly");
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
        if (keep_raw) {
            form.Finalize();
            data.raw = petsc_matrix(form.SpMat());
        }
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
    const auto dimensions = [](Mat a, PetscInt rows, PetscInt cols, const std::string& name) {
        PetscInt actual_rows = 0, actual_cols = 0;
        check(MatGetSize(a, &actual_rows, &actual_cols), name + " dimensions");
        require(actual_rows == rows && actual_cols == cols, name + " matches hierarchy counts");
    };
    dimensions(h.P1, n, h.n_colagg, "P1");
    dimensions(h.A1, h.n_colagg, h.n_colagg, "A1");
    if (options.three_level) {
        require(h.P2 == nullptr && h.A0 == nullptr, "three_level omits P2/A0");
        require(h.n_coarse == h.n_colagg, "three-level coarse space is A1");
    } else {
        dimensions(h.P2, h.n_colagg, h.n_coarse, "P2");
        dimensions(h.A0, h.n_coarse, h.n_coarse, "A0");
    }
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
double range_residual(Mat p,
                      const std::vector<double>& target,
                      const std::vector<PetscInt>& excluded,
                      std::vector<double>* fitted = nullptr) {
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
        if (fitted)
            *fitted = values(coefficients);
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
    if (fitted)
        fitted->assign(rhs.begin(), rhs.begin() + n);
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
    // Unit coarse diagonals and exact SPD RAP require these to be injection
    // columns too. This asserts the invariant without choosing enrichment ranks.
    const std::set<PetscInt> pinned(fine_pins.begin(), fine_pins.end());
    PetscInt rows = 0;
    check(MatGetSize(p, &rows, nullptr), "constraint-space rows");
    for (PetscInt row = 0; row < rows; ++row) {
        if (pinned.contains(row))
            continue;
        std::array<PetscScalar, 6> entries{};
        check(MatGetValues(p, 1, &row, 6, result.data(), entries.data()),
              "essential column free-row contributions");
        for (const auto value : entries)
            require(std::abs(value) <= 1e-12, "G6 essential columns have no free-row contribution");
    }
    return result;
}

void check_rap(Mat fine, Mat p, Mat coarse, PetscInt expected_block = 1) {
    Matrix expected, difference;
    check(MatPtAP(fine, p, MAT_INITIAL_MATRIX, PETSC_DEFAULT, expected.out()), "independent RAP");
    PetscBool equal = PETSC_FALSE;
    check(MatEqual(expected, coarse, &equal), "unmodified RAP values");
    require(equal == PETSC_TRUE, "stored coarse operator retains the direct MatPtAP result");
    check(MatDuplicate(expected, MAT_COPY_VALUES, difference.out()), "RAP difference");
    check(MatAXPY(difference, -1, coarse, DIFFERENT_NONZERO_PATTERN), "RAP subtraction");
    PetscReal error = 0, norm = 0;
    check(MatNorm(difference, NORM_FROBENIUS, &error), "RAP difference norm");
    check(MatNorm(expected, NORM_FROBENIUS, &norm), "RAP reference norm");
    require(error / norm <= 1e-12, "stored coarse operator equals explicit P^T A P");
    PetscInt block = 0;
    check(MatGetBlockSize(coarse, &block), "modal block size");
    require(block == expected_block, "Galerkin operator has the prescribed block size");
    PetscBool aij = PETSC_FALSE;
    check(PetscObjectTypeCompare(reinterpret_cast<PetscObject>(coarse), MATSEQAIJ, &aij),
          "modal matrix type");
    require(aij == PETSC_TRUE, "modal operators use sequential AIJ");
}

struct Spd {
    std::string method;
    double lambda = 0;
    bool symmetric = false;
};

Spd check_spd(Mat a,
              Mat prolongation,
              const std::vector<PetscInt>& fine_pins,
              bool collect_failed_symmetry = false) {
    // Symmetry is measured on the separate copy S = A/||A||inf, as approved by
    // Zhiwei 12-03 08:56; every other check still uses the original operator A.
    PetscReal anorm = 0;
    check(MatNorm(a, NORM_INFINITY, &anorm), "coarse operator infinity norm");
    require(anorm > 0 && std::isfinite(anorm), "coarse operator infinity norm positive");
    Matrix scaled;
    check(MatDuplicate(a, MAT_COPY_VALUES, scaled.out()), "coarse symmetry scaling copy");
    check(MatScale(scaled, 1.0 / anorm), "coarse symmetry scaling");
    PetscBool symmetric = PETSC_FALSE;
    check(MatIsSymmetric(scaled, 1e-12, &symmetric), "coarse symmetry");
    if (collect_failed_symmetry)
        std::cerr << "Coarse MatIsSymmetric(A/||A||inf, 1e-12) = " << symmetric << '\n';
    if (symmetric != PETSC_TRUE) {
        Matrix transpose;
        check(MatTranspose(a, MAT_INITIAL_MATRIX, transpose.out()),
              "symmetry diagnostic transpose");
        check(MatAXPY(transpose, -1, a, DIFFERENT_NONZERO_PATTERN),
              "symmetry diagnostic difference");
        PetscReal skew = 0, scale = 0;
        check(MatNorm(transpose, NORM_FROBENIUS, &skew), "symmetry skew norm");
        check(MatNorm(a, NORM_FROBENIUS, &scale), "symmetry scale norm");
        std::cerr << "Coarse symmetry diagnostic: skew Frobenius=" << std::setprecision(17) << skew
                  << ", relative=" << skew / scale << ", scaled infinity norm=" << anorm << '\n';
    }
    // Measurement runs retain the failed flag in `correct` and still collect
    // timings. The standalone SPD test continues to fail immediately. Spectral
    // values on a failed row are diagnostics, never evidence of passing SPD.
    if (!collect_failed_symmetry)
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
    result.symmetric = symmetric == PETSC_TRUE;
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

void test_build_validation(Fixture& f);
void check_tentative_blocks(Fixture& f, const ColaggHierarchy& h);

void test_near_zero_axis() {
    // A width-one Cartesian grid may lie on x=0 or y=0. Roundoff in that
    // coordinate must not split a column or create extra Cartesian planes.
    Matrix a;
    check(MatCreateSeqAIJ(PETSC_COMM_SELF, 36, 36, 1, nullptr, a.out()), "axis test matrix");
    for (PetscInt row = 0; row < 36; ++row)
        check(MatSetValue(a, row, row, 1., INSERT_VALUES), "axis test diagonal");
    check(MatAssemblyBegin(a, MAT_FINAL_ASSEMBLY), "axis test assembly");
    check(MatAssemblyEnd(a, MAT_FINAL_ASSEMBLY), "axis test assembly");
    check(MatSetBlockSize(a, 3), "axis test block size");
    for (const bool zero_x : {true, false}) {
        ColaggCoordinates xyz;
        ColaggMaps maps;
        for (int z = 0; z < 4; ++z)
            for (int column = 0; column < 3; ++column) {
                const double jitter = z * std::numeric_limits<double>::epsilon();
                xyz.x.push_back(zero_x ? jitter : column);
                xyz.y.push_back(zero_x ? column : jitter);
                xyz.z.push_back(z);
                maps.column_id.push_back(column);
                maps.layer_lo.push_back(0);
                maps.layer_hi.push_back(0);
            }
        const ColaggConstraints constraints = zero_x ? ColaggConstraints{{0, 1, 2, 6, 8, 27}}
                                                     : ColaggConstraints{{0, 1, 2, 7, 8, 28}};
        auto h = build_colagg_hierarchy(a, maps, xyz, constraints);
        require(h.n_q1 == 36 && h.n_colagg == 21 && h.n_coarse == 12,
                "near-zero axis preserves three rank-five columns and one rank-six block");
    }
}

void test_maps(const std::filesystem::path& executable) {
    check_cli(executable);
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
    run_checks({{"move ownership", test_ownership},
                {"near-zero Cartesian axis", test_near_zero_axis},
                {"builder validation", [&] { test_build_validation(f); }},
                {"maps hierarchy", [&] {
                     auto h = hierarchy(f);
                     // Constraint enrichment: 30*5 free modes plus 3+2+1 injections.
                     require(h.n_colagg == 156 && h.n_rank3_aggregates_p1 == 0,
                             "interface nodes belong to layer_lo, retaining two rank-5 "
                             "aggregates per column, plus six essential injections");
                     require(h.n_coarse == 30 && h.n_rank_deficient_aggregates_p2 == 0,
                             "two layers of 4x3 and 1x3 blocks each rank six, plus six injections");
                     ColaggOptions control;
                     control.smoothed_inplane = false;
                     auto tentative = hierarchy(f, control);
                     check_tentative_blocks(f, tentative);
                 }}});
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

void test_build_validation(Fixture& f) {
    const auto build = [&](Mat a,
                           const ColaggMaps& maps,
                           const ColaggCoordinates& xyz,
                           const ColaggConstraints& constraints,
                           ColaggOptions options = {}) {
        (void)build_colagg_hierarchy(a, maps, xyz, constraints, options);
    };
    std::vector<std::string> failures;
    const auto reject = [&](auto&& call, const std::string& field) {
        try {
            unsupported(call, field);
        } catch (const Failure& error) {
            failures.push_back(error.what());
            std::cerr << "FAIL [builder " << field << "]: " << error.what() << '\n';
        }
    };
    reject([&] { build(nullptr, f.low.maps, f.low.xyz, f.low.constraints); }, "A_q1");
    reject([&] { build(f.low.A, f.low.maps, f.low.xyz, {}); }, "essential_dofs");
    for (int which = 0; which < 3; ++which) {
        auto maps = f.low.maps;
        auto& entries = which == 0 ? maps.column_id : which == 1 ? maps.layer_lo : maps.layer_hi;
        for (const bool empty : {false, true}) {
            if (empty)
                entries.clear();
            else
                entries.pop_back();
            reject([&] { build(f.low.A, maps, f.low.xyz, f.low.constraints); },
                   which == 0   ? "column_id"
                   : which == 1 ? "layer_lo"
                                : "layer_hi");
        }
    }
    for (int which = 0; which < 3; ++which) {
        auto xyz = f.low.xyz;
        auto& entries = which == 0 ? xyz.x : which == 1 ? xyz.y : xyz.z;
        entries.clear();
        reject([&] { build(f.low.A, f.low.maps, xyz, f.low.constraints); },
               which == 0   ? "x"
               : which == 1 ? "y"
                            : "z");
        xyz = f.low.xyz;
        auto& finite = which == 0 ? xyz.x : which == 1 ? xyz.y : xyz.z;
        for (const double invalid :
             {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
            finite[0] = invalid;
            reject([&] { build(f.low.A, f.low.maps, xyz, f.low.constraints); },
                   which == 0   ? "x"
                   : which == 1 ? "y"
                                : "z");
        }
    }
    for (int kind = 0; kind < 6; ++kind) {
        auto constraints = f.low.constraints;
        if (kind == 0)
            constraints.essential_dofs.clear();
        else if (kind == 1)
            constraints.essential_dofs.pop_back();
        else if (kind == 2)
            constraints.essential_dofs[0] = constraints.essential_dofs[1];
        else if (kind == 3)
            constraints.essential_dofs[0] = -1;
        else if (kind == 4)
            constraints.essential_dofs[0] = static_cast<PetscInt>(3 * f.low.xyz.x.size());
        else
            constraints.essential_dofs.push_back(1);
        reject([&] { build(f.low.A, f.low.maps, f.low.xyz, constraints); }, "essential_dofs");
    }
    Matrix wrong;
    check(MatDuplicate(f.low.A, MAT_COPY_VALUES, wrong.out()), "invalid matrix fixture");
    check(MatSetBlockSize(wrong, 1), "wrong block size");
    reject([&] { build(wrong, f.low.maps, f.low.xyz, f.low.constraints); }, "block");
    Matrix dense, rectangular, empty, nonnodal;
    check(MatConvert(f.low.A, MATSEQDENSE, MAT_INITIAL_MATRIX, dense.out()),
          "invalid dense fixture");
    reject([&] { build(dense, f.low.maps, f.low.xyz, f.low.constraints); }, "AIJ");
    check(MatCreateSeqAIJ(PETSC_COMM_SELF, 6, 9, 0, nullptr, rectangular.out()),
          "rectangular fixture");
    reject([&] { build(rectangular, f.low.maps, f.low.xyz, f.low.constraints); }, "square");
    check(MatCreateSeqAIJ(PETSC_COMM_SELF, 0, 0, 0, nullptr, empty.out()), "empty fixture");
    reject([&] { build(empty, {}, {}, {}); }, "A_q1");
    check(MatCreateSeqAIJ(PETSC_COMM_SELF, 8, 8, 0, nullptr, nonnodal.out()),
          "order not divisible by three");
    reject([&] { build(nonnodal, f.low.maps, f.low.xyz, f.low.constraints); }, "A_q1");
    auto maps = f.low.maps;
    maps.column_id[0] = *std::max_element(maps.column_id.begin(), maps.column_id.end()) + 2;
    reject([&] { build(f.low.A, maps, f.low.xyz, f.low.constraints); }, "column_id");
    for (const int offset : {1, 50}) {
        maps = f.low.maps;
        for (auto& column : maps.column_id)
            column += offset;
        reject([&] { build(f.low.A, maps, f.low.xyz, f.low.constraints); }, "column_id");
        maps = f.low.maps;
        for (auto& column : maps.column_id)
            if (column >= 7)
                column += offset;
        reject([&] { build(f.low.A, maps, f.low.xyz, f.low.constraints); }, "column_id");
    }
    maps = f.low.maps;
    maps.layer_lo[0] = -1;
    reject([&] { build(f.low.A, maps, f.low.xyz, f.low.constraints); }, "layer_lo");
    maps = f.low.maps;
    maps.layer_hi[0] = -1;
    reject([&] { build(f.low.A, maps, f.low.xyz, f.low.constraints); }, "layer_hi");
    maps = f.low.maps;
    for (auto& layer : maps.layer_lo)
        if (layer == 1)
            layer = 0; // Column x layer 1 is now empty, despite layer_hi retaining it.
    reject([&] { build(f.low.A, maps, f.low.xyz, f.low.constraints); }, "layer");
    maps = f.low.maps;
    for (auto& column : maps.column_id)
        column = (column + 1) % ((f.spec.nx + 1) * (f.spec.ny + 1));
    reject([&] { build(f.low.A, maps, f.low.xyz, f.low.constraints); }, "column_id");
    auto thin = f.low.xyz;
    for (auto& z : thin.z)
        // Keep planes distinct at the coordinate tolerance while failing QR.
        z *= 1e-11;
    reject([&] { build(f.low.A, f.low.maps, thin, f.low.constraints); }, "QR");
    const std::vector<std::pair<std::string, std::function<void(ColaggOptions&)>>> invalid_options{
        {"inplane_m", [](auto& o) { o.inplane_m = 0; }},
        {"inplane_n", [](auto& o) { o.inplane_n = -1; }},
        {"rtol", [](auto& o) { o.rtol = -1; }},
        {"rtol", [](auto& o) { o.rtol = std::numeric_limits<double>::quiet_NaN(); }},
        {"atol", [](auto& o) { o.atol = -1; }},
        {"atol", [](auto& o) { o.atol = std::numeric_limits<double>::infinity(); }},
        {"max_iter", [](auto& o) { o.max_iter = 0; }},
        {"chebyshev_degree", [](auto& o) { o.chebyshev_degree = 0; }}};
    for (const auto& [field, mutate] : invalid_options) {
        ColaggOptions options;
        mutate(options);
        reject([&] { build(f.low.A, f.low.maps, f.low.xyz, f.low.constraints, options); }, field);
    }
    require(failures.empty(),
            "builder rejected invalid inputs with field diagnostics; " +
                std::to_string(failures.size()) + " cases failed");
}

void test_setup_validation(Fixture& f, const ColaggHierarchy& h) {
    Solver ksp;
    check(KSPCreate(PETSC_COMM_SELF, ksp.out()), "validation KSP");
    Matrix wrong;
    check(MatDuplicate(f.low.A, MAT_COPY_VALUES, wrong.out()), "distinct Q1 operator pointer");
    unsupported([&] { setup_colagg_ksp(nullptr, f.low.A, h, nullptr, nullptr); }, "ksp");
    unsupported([&] { setup_colagg_ksp(ksp, nullptr, h, nullptr, nullptr); }, "A_fine");
    unsupported([&] { setup_colagg_ksp(ksp, f.high.A, h, f.high.A, nullptr); }, "P_q2q1");
    unsupported([&] { setup_colagg_ksp(ksp, f.high.A, h, nullptr, f.P); }, "A_q2");
    unsupported([&] { setup_colagg_ksp(ksp, f.low.A, h, f.high.A, f.P); }, "A_fine");
    unsupported([&] { setup_colagg_ksp(ksp, wrong, h, nullptr, nullptr); }, "A_fine");
    unsupported([&] { setup_colagg_ksp(ksp, f.high.A, h, f.high.A, f.low.A); }, "P_q2q1");
    Matrix other_high;
    check(MatDuplicate(f.high.A, MAT_COPY_VALUES, other_high.out()), "distinct Q2 pointer");
    unsupported([&] { setup_colagg_ksp(ksp, other_high, h, f.high.A, f.P); }, "A_fine");
    ColaggHierarchy empty;
    unsupported([&] { setup_colagg_ksp(ksp, f.low.A, empty, nullptr, nullptr); }, "hierarchy");
    ColaggOptions options;
    options.rtol = -1;
    unsupported([&] { setup_colagg_ksp(ksp, f.low.A, h, nullptr, nullptr, options); }, "rtol");
    options = {};
    options.three_level = true;
    unsupported([&] { setup_colagg_ksp(ksp, f.low.A, h, nullptr, nullptr, options); },
                "three_level");
}

void check_tentative_blocks(Fixture& f, const ColaggHierarchy& h) {
    using Block = std::array<int, 3>;
    std::map<PetscInt, Block> modal_block, coarse_block;
    std::map<std::pair<int, int>, std::set<PetscInt>> group_columns;
    for (std::size_t node = 0; node < f.low.xyz.x.size(); ++node) {
        const int column = f.low.maps.column_id[node], layer = f.low.maps.layer_lo[node];
        const Block block{(column % (f.spec.nx + 1)) / 4, (column / (f.spec.nx + 1)) / 4, layer};
        for (int component = 0; component < 3; ++component) {
            const auto row = static_cast<PetscInt>(3 * node + component);
            PetscInt count = 0;
            const PetscInt* columns = nullptr;
            const PetscScalar* entries = nullptr;
            check(MatGetRow(h.P1, row, &count, &columns, &entries), "aggregate support");
            for (PetscInt j = 0; j < count; ++j) {
                if (std::abs(entries[j]) <= 1e-15)
                    continue;
                const auto [position, inserted] = modal_block.emplace(columns[j], block);
                require(inserted || position->second == block, "P1 columns are aggregate-local");
                group_columns[{column, layer}].insert(columns[j]);
            }
            check(MatRestoreRow(h.P1, row, &count, &columns, &entries), "aggregate restore");
        }
    }
    PetscInt next = 0;
    for (const auto& [key, columns] : group_columns) {
        std::array<int, 3> free{};
        int injections = 0;
        for (std::size_t node = 0; node < f.low.xyz.z.size(); ++node) {
            if (f.low.maps.column_id[node] != key.first || f.low.maps.layer_lo[node] != key.second)
                continue;
            for (int c = 0; c < 3; ++c) {
                const auto& pins = f.low.constraints.essential_dofs;
                if (std::find(pins.begin(), pins.end(), static_cast<PetscInt>(3 * node + c)) ==
                    pins.end())
                    ++free[c];
                else
                    ++injections;
            }
        }
        const int expected =
            std::min(free[0], 2) + std::min(free[1], 2) + std::min(free[2], 1) + injections;
        require(static_cast<int>(columns.size()) == expected,
                "P1 free structural rank plus local injections (maps anchors: 8/7/6)");
        require(!columns.empty(), "each column-layer aggregate has modes");
        for (const auto column : columns)
            require(column == next++, "P1 modes are contiguous in column/layer order");
    }
    require(next == h.n_colagg, "P1 contains no empty modal columns");
    std::set<Block> represented;
    std::map<Block, std::set<PetscInt>> block_columns;
    for (PetscInt row = 0; row < h.n_colagg; ++row) {
        PetscInt count = 0;
        const PetscInt* columns = nullptr;
        const PetscScalar* entries = nullptr;
        check(MatGetRow(h.P2, row, &count, &columns, &entries), "tentative block support");
        for (PetscInt j = 0; j < count; ++j) {
            if (std::abs(entries[j]) <= 1e-15)
                continue;
            const auto block = modal_block.at(row);
            const auto [position, inserted] = coarse_block.emplace(columns[j], block);
            require(inserted || position->second == block,
                    "unsmoothed P2 columns stay in origin-aligned 4x4 blocks and layers");
            represented.insert(block);
            block_columns[block].insert(columns[j]);
        }
        check(MatRestoreRow(h.P2, row, &count, &columns, &entries), "tentative block restore");
    }
    std::set<Block> expected;
    for (int layer = 0; layer < f.spec.nlayers; ++layer)
        for (int j = 0; j <= f.spec.ny / 4; ++j)
            for (int i = 0; i <= f.spec.nx / 4; ++i)
                expected.insert({i, j, layer});
    PetscInt deficient = 0;
    for (const auto& block : expected) {
        const int width = std::min(4, f.spec.nx + 1 - 4 * block[0]);
        const int height = std::min(4, f.spec.ny + 1 - 4 * block[1]);
        const int nodes_per_column = f.spec.kz + (block[2] == 0 ? 1 : 0);
        const int rank = width == 1 && height == 1   ? (nodes_per_column > 1 ? 5 : 3)
                         : width == 1 || height == 1 ? (nodes_per_column > 1 ? 6 : 5)
                                                     : 6;
        int injections = 0;
        for (const auto pin : f.low.constraints.essential_dofs) {
            const auto node = static_cast<std::size_t>(pin / 3);
            const int col = f.low.maps.column_id[node];
            if (Block{col % (f.spec.nx + 1) / 4,
                      col / (f.spec.nx + 1) / 4,
                      f.low.maps.layer_lo[node]} == block)
                ++injections;
        }
        require(static_cast<int>(block_columns[block].size()) == rank + injections,
                "P2 full/strip/isolated remainder has prescribed structural rank and injections");
        deficient += rank < 6 ? 1 : 0;
    }
    require(h.n_rank_deficient_aggregates_p2 == deficient,
            "P2 deficient counter excludes injections");
    require(represented == expected, "all full and remainder blocks are represented");
    require(static_cast<PetscInt>(coarse_block.size()) == h.n_coarse,
            "tentative P2 has no empty coarse columns");
}

void check_smoothing(Fixture& f) {
    for (int mode = 0; mode < 6; ++mode)
        require(range_residual(f.P, rigid(f.high.xyz, mode), {}) <= 1e-12,
                "independent geometric transfer/least-squares oracle preserves rigid modes");
    auto h = hierarchy(f);
    check_rbm(f, h, true);
    ColaggOptions unsmoothed;
    unsmoothed.smoothed_inplane = false;
    auto control = hierarchy(f, unsmoothed);
    check_tentative_blocks(f, control);
    check_rbm(f, control, true);
    test_setup_validation(f, h);
    PetscBool same = PETSC_FALSE;
    check(MatEqual(h.P1, control.P1, &same), "smoothing leaves P1 deterministic");
    require(same == PETSC_TRUE, "P1 is independent of in-plane smoothing");
    auto tentative = product(control.P1, control.P2);
    auto smoothed = product(h.P1, h.P2);
    for (int mode = 0; mode < 6; ++mode) {
        const auto target = rigid(f.low.xyz, mode);
        std::vector<double> coefficients;
        require(range_residual(tentative, target, {}, &coefficients) <= 1e-12,
                "tentative interpolation reproduces nodal rigid modes");
        mfem::Vector input(coefficients.data(), static_cast<int>(coefficients.size()));
        auto coarse = petsc_vector(input);
        Vector image;
        check(MatCreateVecs(smoothed, nullptr, image.out()), "smoothed RBM image");
        check(MatMult(smoothed, coarse, image), "smoothed interpolation with RBM coefficients");
        const auto actual = values(image);
        double error = 0, squared_norm = 0;
        for (std::size_t i = 0; i < actual.size(); ++i) {
            error += std::pow(actual[i] - target[i], 2);
            squared_norm += target[i] * target[i];
        }
        require(std::sqrt(error / squared_norm) <= 1e-12,
                "smoothing update annihilates each tentative RBM coefficient vector");
    }
}

void test_rbm() {
    Fixture f(small);
    std::vector<std::pair<std::string, std::function<void()>>> cases{
        {"S smoothed/unsmoothed RBMs", [&] { check_smoothing(f); }}};
    // Column counts are (nx+1, ny+1). These exercise isolated 1x1,
    // both strip orientations, 2/3-wide remainders, and exact 4x4 tiling.
    for (const auto [nx, ny] : {std::pair{4, 4}, {4, 5}, {5, 4}, {6, 6}, {7, 7}}) {
        cases.emplace_back("remainder " + std::to_string(nx + 1) + "x" + std::to_string(ny + 1),
                           [nx, ny] {
                               Fixture remainder({"remainder", nx, ny, 2, 2, .75, 3.3, 1});
                               check_smoothing(remainder);
                           });
    }
    run_checks(cases);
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
    Fixture f(small, true);
    check_transfer(f);
    Matrix rap, difference;
    check(MatPtAP(f.high.raw, f.P, MAT_INITIAL_MATRIX, PETSC_DEFAULT, rap.out()),
          "raw Q2/Q1 Galerkin");
    check(MatDuplicate(f.low.raw, MAT_COPY_VALUES, difference.out()), "raw Galerkin difference");
    check(MatAXPY(difference, -1, rap, DIFFERENT_NONZERO_PATTERN), "raw Galerkin subtraction");
    PetscReal raw_error = 0, raw_norm = 0;
    check(MatNorm(difference, NORM_FROBENIUS, &raw_error), "raw error norm");
    check(MatNorm(f.low.raw, NORM_FROBENIUS, &raw_norm), "raw reference norm");
    std::cerr << "Uneliminated Galerkin diagnostic (no gate): " << std::setprecision(17)
              << raw_error / raw_norm << '\n';
    rap = Matrix{};
    difference = Matrix{};
    check(MatPtAP(f.high.A, f.Pc, MAT_INITIAL_MATRIX, PETSC_DEFAULT, rap.out()),
          "G6 Q2/Q1 Galerkin");
    check(MatDuplicate(f.low.A, MAT_COPY_VALUES, difference.out()), "Galerkin difference");
    check(MatAXPY(difference, -1, rap, DIFFERENT_NONZERO_PATTERN), "Galerkin subtraction");
    PetscReal error = 0, norm = 0;
    check(MatNorm(difference, NORM_FROBENIUS, &error), "Galerkin error norm");
    check(MatNorm(f.low.A, NORM_FROBENIUS, &norm), "Galerkin reference norm");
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

struct ReferenceSolution {
    Vector x;
    double r1;
};

ReferenceSolution reference_lu(Fixture& f) {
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
    const double r1 = relative_difference(x, f.high.exact);
    std::cerr << "Reference LU R1 max relative error = " << std::setprecision(17) << r1 << '\n';
    Mat factor = nullptr;
    check(PCFactorGetMatrix(pc, &factor), "reference LU factor matrix");
    MatInfo info{};
    check(MatGetInfo(factor, MAT_LOCAL, &info), "reference LU factor statistics");
    const char* factor_type = nullptr;
    check(MatGetType(factor, &factor_type), "reference LU factor type");
    std::cerr << "Native PETSc reference factor: type = " << factor_type
              << ", nnz = " << std::setprecision(17) << info.nz_used
              << ", MatGetInfo.memory = " << info.memory << '\n';
    return {std::move(x), r1};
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

void check_near_nullspace(Mat geometric, const ColaggCoordinates& xyz) {
    MatNullSpace near = nullptr;
    check(MatGetNearNullSpace(geometric, &near), "geometric near-nullspace");
    require(near != nullptr, "geometric operators retain rigid-body near-nullspace data");
    PetscBool constant = PETSC_FALSE;
    PetscInt count = 0;
    const Vec* vectors = nullptr;
    check(MatNullSpaceGetVecs(near, &constant, &count, &vectors), "near-nullspace vectors");
    require(count == 6 && constant == PETSC_FALSE, "six geometric rigid-body vectors");
    for (PetscInt i = 0; i < count; ++i)
        for (PetscInt j = 0; j <= i; ++j) {
            PetscScalar dot = 0;
            check(VecDot(vectors[i], vectors[j], &dot), "near-nullspace Gram matrix");
            require(std::abs(dot - (i == j ? 1. : 0.)) <= 1e-12,
                    "near-nullspace vectors are mutually orthonormal at 1e-12");
        }
    for (int mode = 0; mode < 6; ++mode) {
        auto target = rigid(xyz, mode);
        mfem::Vector field(target.data(), static_cast<int>(target.size()));
        auto residual = petsc_vector(field);
        PetscReal original = 0, error = 0;
        check(VecNorm(residual, NORM_2, &original), "geometric RBM norm");
        for (PetscInt j = 0; j < count; ++j) {
            PetscScalar dot = 0;
            check(VecDot(residual, vectors[j], &dot), "geometric RBM projection");
            check(VecAXPY(residual, -dot, vectors[j]), "geometric RBM subtraction");
        }
        check(VecNorm(residual, NORM_2, &error), "geometric RBM range error");
        require(error / original <= 1e-12, "near-nullspace spans actual nodal geometric RBMs");
    }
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
    PCMGType mg_type;
    check(PCMGGetType(pc, &mg_type), "PCMG cycle composition");
    require(mg_type == PC_MG_MULTIPLICATIVE, "PCMG uses a multiplicative cycle");
    PetscInt levels = 0;
    check(PCMGGetLevels(pc, &levels), "PCMG level count");
    require(levels == (q2 ? 4 : 3) - (options.three_level ? 1 : 0),
            "Q1/Q2/three_level level count");
    PCMGGalerkinType galerkin;
    check(PCMGGetGalerkin(pc, &galerkin), "Galerkin mode");
    require(galerkin == PC_MG_GALERKIN_NONE, "PCMG uses explicitly installed RAP operators");
    std::vector<Mat> operators(static_cast<std::size_t>(levels));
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
        require(std::string(type) == (level == 1 ? PCSHELL : PCPBJACOBI),
                "L1 uses column PCSHELL, higher levels use point-block Jacobi");
        Mat a = nullptr, p = nullptr;
        check(KSPGetOperators(smoother, &a, &p), "explicit level operator");
        operators[static_cast<std::size_t>(level)] = a;
        require(a == p, "PCMG uses the same level operator and preconditioning matrix");
        if (!q2 || level == levels - 1) {
            Mat expected = level == levels - 1 ? (q2 ? f.high.A.value : f.low.A.value) : h.A1;
            require(a == expected, "PCMG retains the supplied operator where no Q2 RAP is needed");
        }
        Mat interpolation = nullptr;
        check(PCMGGetInterpolation(pc, level, &interpolation), "explicit level interpolation");
        Mat expected_interpolation = q2 && level == levels - 1              ? f.Pc.value
                                     : (!options.three_level && level == 1) ? h.P2
                                                                            : h.P1;
        if (q2 && level == levels - 1) {
            PetscBool equal = PETSC_FALSE;
            check(MatEqual(interpolation, expected_interpolation, &equal),
                  "PCMG G6 transfer values");
            require(equal == PETSC_TRUE,
                    "PCMG uses the independent G6 transfer with six pure injections");
        } else {
            require(interpolation == expected_interpolation,
                    "PCMG level has the exact interpolation");
        }
    }
    KSP coarse = nullptr;
    PC coarse_pc = nullptr;
    check(PCMGGetCoarseSolve(pc, &coarse), "coarse solver setup");
    Mat coarse_p = nullptr;
    check(KSPGetOperators(coarse, &operators[0], &coarse_p), "coarse explicit operator");
    require(operators[0] == coarse_p, "coarse operator/preconditioner identity");
    if (!q2)
        require(operators[0] == (options.three_level ? h.A1 : h.A0),
                "Q1 mode retains the supplied coarse operator");
    for (PetscInt level = levels - 1; level > 0; --level) {
        Mat interpolation = nullptr;
        check(PCMGGetInterpolation(pc, level, &interpolation), "RAP transfer");
        check_rap(operators[static_cast<std::size_t>(level)],
                  interpolation,
                  operators[static_cast<std::size_t>(level - 1)],
                  q2 && level == levels - 1 ? 3 : 1);
    }
    check(KSPGetPC(coarse, &coarse_pc), "coarse solver PC");
    check(PCGetType(coarse_pc, &type), "coarse PC type");
    require(std::string(type) == PCLU, "coarse solve uses LU");
    MatSolverType package = nullptr;
    check(PCFactorGetMatSolverType(coarse_pc, &package), "coarse factor package");
    require(package && std::string(package) == MATSOLVERPETSC, "native PETSc coarse LU");
    MatFactorShiftType shift;
    check(PCFactorGetShiftType(coarse_pc, &shift), "coarse shift type");
    require(shift == MAT_SHIFT_NONE, "coarse LU has no diagonal shift");
    check_near_nullspace(f.low.A, f.low.xyz);
    if (q2) {
        check_near_nullspace(f.high.A, f.high.xyz);
        check_near_nullspace(operators[static_cast<std::size_t>(levels - 2)], f.low.xyz);
    }
}

void test_q2_galerkin_setup() {
    Fixture f(small);
    // Deliberately make the Q2 operator differ from the supplied rediscretized
    // Q1 matrix while retaining the six DIAG_ONE constraints.
    check(MatScale(f.high.A, 2.), "distinct Q2 operator");
    check(MatZeroRowsColumns(
              f.high.A, 6, f.high.constraints.essential_dofs.data(), 1., nullptr, nullptr),
          "retain Q2 unit constraints");
    Matrix original_q1, original_transfer;
    check(MatDuplicate(f.low.A, MAT_COPY_VALUES, original_q1.out()), "retain input Q1");
    check(MatDuplicate(f.P, MAT_COPY_VALUES, original_transfer.out()), "retain input transfer");
    for (const bool three : {false, true}) {
        ColaggOptions options;
        options.three_level = three;
        auto h = hierarchy(f, options);
        Solver ksp;
        check(KSPCreate(PETSC_COMM_SELF, ksp.out()), "distinct-Q2 KSP");
        for (int repeat = 0; repeat < 2; ++repeat) {
            setup_colagg_ksp(ksp, f.high.A, h, f.high.A, f.P, options);
            check_setup(ksp, f, h, options);
        }
        PetscBool equal = PETSC_FALSE;
        check(MatEqual(f.low.A, original_q1, &equal), "input Q1 preservation");
        require(equal == PETSC_TRUE, "Q2 setup leaves the caller's Q1 matrix unchanged");
        check(MatEqual(f.P, original_transfer, &equal), "raw transfer preservation");
        require(equal == PETSC_TRUE, "Q2 setup leaves the caller's geometric transfer unchanged");
        check_rap(f.low.A, h.P1, h.A1);
        if (!three)
            check_rap(h.A1, h.P2, h.A0);
    }
}

void test_translated_near_nullspace() {
    Fixture f(small);
    for (auto* xyz : {&f.low.xyz, &f.high.xyz}) {
        for (auto& x : xyz->x)
            x += 1e4;
        for (auto& y : xyz->y)
            y -= 2e4;
        for (auto& z : xyz->z)
            z += 3e4;
    }
    auto h = hierarchy(f);
    check_near_nullspace(f.low.A, f.low.xyz);
    Solver ksp;
    check(KSPCreate(PETSC_COMM_SELF, ksp.out()), "translated RBM KSP");
    setup_colagg_ksp(ksp, f.high.A, h, f.high.A, f.P);
    check_near_nullspace(f.high.A, f.high.xyz);
}

void test_metadata_lifetime() {
    Fixture f(small);
    const auto references = [&] {
        PetscInt count = 0;
        check(PetscObjectGetReference(reinterpret_cast<PetscObject>(f.low.A.value), &count),
              "metadata Q1 reference count");
        return count;
    };
    const PetscInt baseline = references();
    Matrix retained;
    {
        auto h = hierarchy(f);
        check(PetscObjectReference(reinterpret_cast<PetscObject>(h.P1)),
              "retain one hierarchy matrix");
        retained.value = h.P1;
    }
    require(references() == baseline + 1,
            "one retained hierarchy matrix keeps shared Q1 metadata alive");
    check(MatDestroy(retained.out()), "release last hierarchy matrix");
    require(references() == baseline, "last container releases shared Q1 metadata exactly once");
    {
        Solver ksp;
        check(KSPCreate(PETSC_COMM_SELF, ksp.out()), "metadata lifetime KSP");
        for (int repeat = 0; repeat < 2; ++repeat) {
            {
                auto h = hierarchy(f);
                setup_colagg_ksp(ksp, f.high.A, h, f.high.A, f.P);
            }
            require(references() == baseline + 1,
                    "replacing KSP setup releases previous hierarchy metadata");
        }
    }
    require(references() == baseline, "KSP destruction releases its final shared Q1 metadata");
    std::cerr << "Metadata lifetime measured: hierarchy release, setup replacement, and KSP "
                 "destruction restore Q1 reference count to "
              << baseline << '\n';
}

struct CoarseSolveProbe {
    using Solve = PetscErrorCode (*)(Mat, Vec, Vec);
    Solve original = nullptr;
    int calls = 0;
    double seconds = 0;
};

PetscErrorCode timed_factor_solve(Mat factor, Vec b, Vec x) {
    PetscObject object = nullptr;
    PetscCall(PetscObjectQuery(reinterpret_cast<PetscObject>(factor), "coarse_probe", &object));
    void* pointer = nullptr;
    PetscCall(PetscContainerGetPointer(reinterpret_cast<PetscContainer>(object), &pointer));
    auto& probe = *static_cast<CoarseSolveProbe*>(pointer);
    const auto start = std::chrono::steady_clock::now();
    // A known delay inside each triangular solve distinguishes accumulated
    // callback time from zero, the final call, and a stale previous solve.
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    PetscCall(probe.original(factor, b, x));
    probe.seconds +=
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    ++probe.calls;
    return PETSC_SUCCESS;
}

void test_coarse_solve_timing() {
    Fixture f(small);
    auto h = hierarchy(f);
    CoarseSolveProbe probe;
    Solver ksp;
    check(KSPCreate(PETSC_COMM_SELF, ksp.out()), "coarse clock KSP");
    setup_colagg_ksp(ksp, f.high.A, h, f.high.A, f.P);
    PC mg = nullptr, lu = nullptr;
    KSP coarse = nullptr;
    Mat factor = nullptr;
    check(KSPGetPC(ksp, &mg), "coarse clock MG");
    check(PCMGGetCoarseSolve(mg, &coarse), "coarse clock solver");
    check(KSPGetPC(coarse, &lu), "coarse clock PC");
    check(PCFactorGetMatrix(lu, &factor), "coarse clock factor");
    PetscErrorCodeFn* operation = nullptr;
    check(MatGetOperation(factor, MATOP_SOLVE, &operation), "original triangular solve");
    probe.original = reinterpret_cast<CoarseSolveProbe::Solve>(operation);
    require(probe.original != nullptr, "native factor has a triangular solve");
    Container context;
    check(PetscContainerCreate(PETSC_COMM_SELF, context.out()), "coarse probe container");
    check(PetscContainerSetPointer(context, &probe), "coarse probe context");
    check(PetscObjectCompose(reinterpret_cast<PetscObject>(factor),
                             "coarse_probe",
                             reinterpret_cast<PetscObject>(context.value)),
          "factor-owned timing probe");
    check(MatSetOperation(
              factor, MATOP_SOLVE, reinterpret_cast<PetscErrorCodeFn*>(timed_factor_solve)),
          "observe native triangular solves");
    auto x = duplicate(f.high.b);
    for (int repeat = 0; repeat < 2; ++repeat) {
        probe.calls = 0;
        probe.seconds = 0;
        check(VecSet(x, 0), "coarse clock initial iterate");
        const auto record = solve_colagg(ksp, f.high.b, x, f.high.A);
        require(probe.calls > 1 && probe.seconds >= .001 * probe.calls,
                "KSPSolve invokes multiple observed coarse triangular solves");
        require(record.coarse_solve_seconds >= probe.seconds &&
                    record.coarse_solve_seconds <= record.solve_seconds,
                "record accumulates every coarse callback within this KSPSolve");
        std::cerr << "Coarse clock measured: calls=" << probe.calls << std::setprecision(17)
                  << ", factor seconds=" << probe.seconds
                  << ", callback seconds=" << record.coarse_solve_seconds << '\n';
    }
    const int previous_calls = probe.calls;
    auto zero = duplicate(f.high.b);
    check(VecSet(zero, 0), "zero coarse clock RHS");
    check(VecSet(x, 0), "zero coarse clock iterate");
    const auto record = solve_colagg(ksp, zero, x, f.high.A);
    require(record.iterations == 0 && probe.calls == previous_calls &&
                std::abs(record.coarse_solve_seconds) <= 1e-15,
            "coarse timer resets when a subsequent KSPSolve performs no coarse solve");
}

void test_three_level_columns() {
    Fixture f(small);
    ColaggOptions options;
    options.three_level = true;
    auto h = hierarchy(f, options);
    for (const bool q2 : {true, false}) {
        Solver ksp;
        check(KSPCreate(PETSC_COMM_SELF, ksp.out()), "three-level column KSP");
        setup_colagg_ksp(ksp,
                         q2 ? f.high.A : f.low.A,
                         h,
                         q2 ? f.high.A.value : nullptr,
                         q2 ? f.P.value : nullptr,
                         options);
        check_setup(ksp, f, h, options, q2);
        PC mg = nullptr, column = nullptr;
        KSP smoother = nullptr;
        check(KSPGetPC(ksp, &mg), "three-level MG");
        check(PCMGGetSmoother(mg, 1, &smoother), "three-level L1 smoother");
        check(KSPGetPC(smoother, &column), "three-level column shell");
        auto rhs = duplicate(f.low.b), solution = duplicate(f.low.b);
        PetscScalar* data = nullptr;
        check(VecGetArray(rhs, &data), "column test RHS");
        for (PetscInt row = 0; row < h.n_q1; ++row)
            data[row] = 1. + .125 * static_cast<double>(row % 11);
        check(VecRestoreArray(rhs, &data), "column test RHS restore");
        check(PCApply(column, rhs, solution), "three-level column solve");
        const auto b = values(rhs), x = values(solution);
        double error_squared = 0, rhs_squared = 0;
        for (PetscInt row = 0; row < h.n_q1; ++row) {
            PetscInt count = 0;
            const PetscInt* columns = nullptr;
            const PetscScalar* entries = nullptr;
            check(MatGetRow(f.low.A, row, &count, &columns, &entries), "Q1 column row");
            double product = 0;
            for (PetscInt j = 0; j < count; ++j)
                if (f.low.maps.column_id[static_cast<std::size_t>(row / 3)] ==
                    f.low.maps.column_id[static_cast<std::size_t>(columns[j] / 3)])
                    product += entries[j] * x[static_cast<std::size_t>(columns[j])];
            check(MatRestoreRow(f.low.A, row, &count, &columns, &entries), "Q1 row restore");
            const auto i = static_cast<std::size_t>(row);
            error_squared += (product - b[i]) * (product - b[i]);
            rhs_squared += b[i] * b[i];
        }
        require(std::sqrt(error_squared / rhs_squared) <= 1e-10,
                "L1 solves every full Q1 column block to relative residual <= 1e-10");
    }
}

PetscErrorCode failing_column_apply(PC pc, Vec, Vec) {
    PetscObject object = nullptr;
    PetscCall(PetscObjectQuery(reinterpret_cast<PetscObject>(pc), "acceptance_failure", &object));
    void* pointer = nullptr;
    PetscCall(PetscContainerGetPointer(reinterpret_cast<PetscContainer>(object), &pointer));
    ++*static_cast<int*>(pointer);
    return PETSC_ERR_USER;
}

void test_callback_failure() {
    Fixture f(small);
    auto h = hierarchy(f);
    Solver ksp;
    check(KSPCreate(PETSC_COMM_SELF, ksp.out()), "callback-failure KSP");
    setup_colagg_ksp(ksp, f.high.A, h, f.high.A, f.P);
    check_setup(ksp, f, h, {});
    PC mg = nullptr, column = nullptr;
    KSP smoother = nullptr;
    check(KSPGetPC(ksp, &mg), "callback-failure MG");
    check(PCMGGetSmoother(mg, 1, &smoother), "column smoother");
    check(KSPGetPC(smoother, &column), "column shell");
    int calls = 0;
    Container context;
    check(PetscContainerCreate(PETSC_COMM_SELF, context.out()), "failure-injection context");
    check(PetscContainerSetPointer(context, &calls), "failure counter");
    check(PetscObjectCompose(reinterpret_cast<PetscObject>(column),
                             "acceptance_failure",
                             reinterpret_cast<PetscObject>(context.value)),
          "PC-owned failure counter");
    // Retain the production shell context and its destructor. Only this nested
    // callback returns a controlled PETSc failure to exercise solver propagation.
    check(PCShellSetApply(column, failing_column_apply), "inject nested callback failure");
    auto x = duplicate(f.high.b);
    check(VecSet(x, 0), "failure initial iterate");
    bool surfaced = false;
    try {
        const auto record = solve_colagg(ksp, f.high.b, x, f.high.A);
        surfaced = record.converged == PETSC_FALSE && record.reason <= 0;
    } catch (const std::exception&) {
        surfaced = true;
    }
    require(calls > 0, "solve_colagg actually invokes the nested column callback");
    require(surfaced, "nested PCSHELL failure propagates without reporting convergence");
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

void available_memory_limit() {
#if defined(__linux__)
    double load = 0;
    require(getloadavg(&load, 1) == 1 && std::isfinite(load),
            "cannot query box load; stop the entire scan",
            6);
    std::cerr << "One-minute box load before fixture = " << load << "; required <= 6\n";
    require(load <= 6, "box load above 6; stop the entire scan", 6);
    // The box exposes MemAvailable through free. Keep procfs parsing out of
    // C++; this guard runs before each large fixture, after the S preflight.
    FILE* pipe = popen("LC_ALL=C free -b", "r");
    require(pipe != nullptr, "cannot query available box memory; stop the entire scan", 6);
    std::array<char, 512> line{};
    std::uint64_t available = 0;
    bool found = false;
    while (fgets(line.data(), static_cast<int>(line.size()), pipe)) {
        std::istringstream fields(line.data());
        std::string label;
        std::uint64_t total = 0, used = 0, free = 0, shared = 0, cached = 0;
        if (fields >> label && label == "Mem:" &&
            fields >> total >> used >> free >> shared >> cached >> available)
            found = true;
    }
    const int status = pclose(pipe);
    require(status == 0 && found, "cannot read MemAvailable; stop the entire scan", 6);
    std::cerr << "MemAvailable before fixture = " << available
              << " bytes; required >= " << (std::uint64_t{4} << 30) << '\n';
    require(
        available >= (std::uint64_t{4} << 30), "MemAvailable below 4 GiB; stop the entire scan", 6);
#else
    require(false,
            "available-memory precondition is unsupported on this platform; stop the entire scan",
            6);
#endif
}

struct Measurement {
    Case spec;
    ColaggOptions options;
    ColaggSolveRecord record;
    PetscInt n_dof = 0, fine_nnz = 0, rank3 = 0, deficient = 0;
    double r1 = 0, r2 = 0, pv = 0, rbm = 0, reference_r1 = 0;
    double hierarchy_bytes = 0;
    std::optional<double> rss_delta_factor_bytes;
    bool factor_bytes_applicable = false;
    Spd spd;
    bool correct = false, gate_a1 = false, gate_b = false, gate_c = false;
    double setup_wu() const { return record.setup_seconds / record.wu_seconds; }
    double solve_proxy() const {
        return static_cast<double>(record.coarse_factor_nnz) / static_cast<double>(fine_nnz);
    }
    std::string error() const {
        if (reference_r1 > 1e-6) {
            std::ostringstream message;
            message << std::setprecision(17) << "reference LU R1 " << reference_r1
                    << " exceeds 1e-6";
            return message.str();
        }
        if (!spd.symmetric)
            return "coarse symmetry flag at 1e-12 failed";
        if (!correct)
            return "correctness gate failed";
        if (!gate_a1)
            return "protected convergence gate failed";
        if (spec.group == "A" || spec.group == "H") {
            if (!gate_b)
                return "RSS gate failed";
            if (!gate_c)
                return "WU/digit gate failed";
        }
        return {};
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
    if (!options.three_level) {
        check_rap(h.A1, h.P2, h.A0);
        // The S command separately checks all P1 trials. All measured cases
        // check the three composed RBM ranges required by the brief.
        measured.rbm = check_rbm(f, h, false);
    }
    safety_limit();
    Solver ksp;
    check(KSPCreate(PETSC_COMM_SELF, ksp.out()), "colagg KSP");
    setup_colagg_ksp(ksp, f.high.A, h, f.high.A, f.P, options);
    check_setup(ksp, f, h, options);
    PC mg = nullptr;
    KSP coarse = nullptr;
    Mat coarse_a = nullptr;
    check(KSPGetPC(ksp, &mg), "measured MG");
    check(PCMGGetCoarseSolve(mg, &coarse), "measured coarse solver");
    check(KSPGetOperators(coarse, &coarse_a, nullptr), "actual installed coarse operator");
    if (options.three_level)
        measured.spd = check_spd(coarse_a, h.P1, f.low.constraints.essential_dofs, true);
    else {
        auto composed = product(h.P1, h.P2);
        measured.spd = check_spd(coarse_a, composed, f.low.constraints.essential_dofs, true);
    }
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
    measured.reference_r1 = reference.r1;
    measured.r2 = relative_difference(x, reference.x);
    measured.pv = std::abs(top_pv(f, x) - top_pv(f, reference.x)) / top_pv(f, reference.x);
    measured.correct = measured.spd.symmetric && measured.reference_r1 <= 1e-6 &&
                       measured.r1 <= 1e-6 && measured.r2 <= 1e-6 && measured.pv <= 1e-6;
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
    PC lu = nullptr;
    Mat factor = nullptr;
    check(KSPGetPC(coarse, &lu), "factor coarse PC");
    check(PCFactorGetMatrix(lu, &factor), "coarse factor matrix");
    PetscObject rss_metadata = nullptr;
    check(PetscObjectQuery(
              reinterpret_cast<PetscObject>(lu), "colagg_factor_rss_delta", &rss_metadata),
          "factor RSS metadata");
    require(rss_metadata != nullptr, "factor RSS observation is retained by the PC");
    void* rss_pointer = nullptr;
    check(PetscContainerGetPointer(reinterpret_cast<PetscContainer>(rss_metadata), &rss_pointer),
          "factor RSS observation");
    measured.rss_delta_factor_bytes =
        **static_cast<std::shared_ptr<std::optional<double>>*>(rss_pointer);
    check(MatGetInfo(factor, MAT_LOCAL, &info), "coarse factor statistics");
    require(record.coarse_factor_nnz == static_cast<PetscInt>(info.nz_used),
            "factor nnz comes from MatGetInfo");
    PetscBool sequential = PETSC_FALSE;
    check(PetscObjectTypeCompare(reinterpret_cast<PetscObject>(factor), MATSEQAIJ, &sequential),
          "factor storage type");
    MatSolverType package = nullptr;
    check(PCFactorGetMatSolverType(lu, &package), "measured factor package");
    measured.factor_bytes_applicable =
        sequential == PETSC_TRUE && package && std::string(package) == MATSOLVERPETSC;
    if (measured.factor_bytes_applicable) {
        PetscInt factor_n = 0;
        check(MatGetSize(factor, &factor_n, nullptr), "factor order for analytic bytes");
        const double n = static_cast<double>(factor_n);
        // Approved runtime formula, including row/col/icol permutation indices.
        // This is analytic storage, independent of MatGetInfo.memory (often zero).
        const double expected_bytes = info.nz_allocated * (sizeof(PetscScalar) + sizeof(PetscInt)) +
                                      2 * (n + 1) * sizeof(PetscInt) + n * sizeof(PetscScalar) +
                                      3 * n * sizeof(PetscInt);
        require(expected_bytes > 0 &&
                    std::abs(record.coarse_factor_bytes - expected_bytes) <= 1e-12 * expected_bytes,
                "coarse_factor_bytes uses analytic factor storage including permutations");
    }
    check(MatGetInfo(coarse_a, MAT_LOCAL, &info), "coarse operator nnz");
    PetscInt coarse_n = 0;
    check(MatGetSize(coarse_a, &coarse_n, nullptr), "coarse operator size");
    require(record.coarse_n == coarse_n && record.coarse_nnz == static_cast<PetscInt>(info.nz_used),
            "coarse dimensions/nnz reflect actual operator");
    require(record.coarse_factor_seconds >= 0 && record.coarse_solve_seconds >= 0,
            "separate factor and accumulated coarse solve times");
    std::set<Mat> stored{f.high.A.value, f.low.A.value, h.P1, h.A1, h.P2, h.A0};
    PetscInt levels = 0;
    check(PCMGGetLevels(mg, &levels), "hierarchy storage level count");
    stored.insert(coarse_a);
    for (PetscInt level = 1; level < levels; ++level) {
        KSP smoother = nullptr;
        Mat installed = nullptr;
        check(PCMGGetSmoother(mg, level, &smoother), "hierarchy operator storage");
        check(KSPGetOperators(smoother, &installed, nullptr), "installed hierarchy storage");
        stored.insert(installed);
        Mat interpolation = nullptr;
        check(PCMGGetInterpolation(mg, level, &interpolation), "hierarchy interpolation storage");
        stored.insert(interpolation);
        Mat restriction = nullptr;
        check(PCMGGetRestriction(mg, level, &restriction), "hierarchy restriction storage");
        if (restriction) {
            PetscBool explicit_aij = PETSC_FALSE;
            check(PetscObjectTypeCompare(
                      reinterpret_cast<PetscObject>(restriction), MATSEQAIJ, &explicit_aij),
                  "explicit restriction type");
            if (explicit_aij == PETSC_TRUE)
                stored.insert(restriction);
        }
    }
    for (Mat a : stored) {
        if (!a)
            continue;
        PetscInt rows = 0;
        check(MatGetSize(a, &rows, nullptr), "explicit hierarchy matrix rows");
        check(MatGetInfo(a, MAT_LOCAL, &info), "explicit hierarchy storage");
        measured.hierarchy_bytes += info.nz_allocated * (sizeof(PetscScalar) + sizeof(PetscInt)) +
                                    (4. * static_cast<double>(rows) + 1) * sizeof(PetscInt);
    }
    require(measured.hierarchy_bytes > 0, "analytic explicit hierarchy storage is positive");
    safety_limit();
    return measured;
}

void check_analytic() {
    Fixture f(small);
    const auto result = measure(f);
    std::cerr << "S measured: iterations=" << result.record.iterations << std::setprecision(17)
              << ", true residual=" << result.record.true_rel_residual << ", R1=" << result.r1
              << ", R2=" << result.r2 << ", detrended PV R2=" << result.pv << ", RBM=" << result.rbm
              << ", coarse n=" << result.record.coarse_n
              << ", factor nnz=" << result.record.coarse_factor_nnz
              << ", factor bytes (analytic)=" << result.record.coarse_factor_bytes
              << ", peak RSS MiB=" << result.record.peak_rss_mib
              << ", WU/digit=" << result.record.wu_per_digit << '\n';
    require(result.gate_a1, "S converged with explicit true residual <= 1e-12", 6);
    require(result.correct, "S iterative/LU R1, displacement R2, and detrended PV R2 <= 1e-6");
    // Q1 mode must retain the original A_q1 identity and omit the Q2 level.
    auto h = hierarchy(f);
    Solver ksp;
    check(KSPCreate(PETSC_COMM_SELF, ksp.out()), "Q1 KSP");
    setup_colagg_ksp(ksp, f.low.A, h, nullptr, nullptr);
    check_setup(ksp, f, h, {}, false);
}

void test_failed_measurement_reporting();
void test_nonapplicable_factor_reporting();

void test_convergence_reporting() {
    Fixture f(small);
    ColaggOptions options;
    options.rtol = .5;
    auto h = hierarchy(f, options);
    Solver ksp;
    check(KSPCreate(PETSC_COMM_SELF, ksp.out()), "loose-tolerance KSP");
    setup_colagg_ksp(ksp, f.high.A, h, f.high.A, f.P, options);
    auto x = duplicate(f.high.b);
    check(VecSet(x, 0), "loose-tolerance initial iterate");
    const auto record = solve_colagg(ksp, f.high.b, x, f.high.A, options);
    require(record.reason > 0 && record.true_rel_residual > 1e-12 &&
                record.converged == PETSC_FALSE,
            "positive KSP reason at loose rtol cannot satisfy the fixed true-residual gate");
    std::cerr << "Loose-rtol record: reason=" << record.reason
              << ", true residual=" << record.true_rel_residual
              << ", acceptance converged=" << record.converged << '\n';
}

void test_analytic() {
    run_checks({{"Q2 constrained Galerkin setup", test_q2_galerkin_setup},
                {"attached metadata lifetime", test_metadata_lifetime},
                {"translated RBM orthonormality", test_translated_near_nullspace},
                {"coarse solve callback timing", test_coarse_solve_timing},
                {"fixed convergence reporting gate", test_convergence_reporting},
                {"S analytic solve and Q1 setup", check_analytic},
                {"three-level Q1 column solves", test_three_level_columns},
                {"failed reference measurement reporting", test_failed_measurement_reporting},
                {"nonapplicable factor reporting", test_nonapplicable_factor_reporting},
                {"nested callback failure", test_callback_failure}});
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
        {"coarse_factor_bytes",
         m.factor_bytes_applicable ? number(r.coarse_factor_bytes) : JsonValue{'0', "null"}},
        {"hierarchy_bytes", number(m.hierarchy_bytes)},
        {"rss_delta_factor_bytes",
         m.rss_delta_factor_bytes ? number(*m.rss_delta_factor_bytes) : JsonValue{'0', "null"}},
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
        {"error", m.error().empty() ? JsonValue{'0', "null"} : string(m.error())}};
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
                                             {"coarse_factor_bytes", '?'},
                                             {"hierarchy_bytes", 'n'},
                                             {"rss_delta_factor_bytes", '?'},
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
           << m.record.coarse_factor_nnz << " | ";
    if (m.factor_bytes_applicable)
        report << m.record.coarse_factor_bytes;
    else
        report << "not_applicable";
    report << " | " << m.solve_proxy() << " | " << m.reference_r1 << " | " << m.correct << " | "
           << m.gate_a1 << " | " << m.gate_b << " | " << m.gate_c << " | "
           << (m.error().empty() ? "PASS" : "FAIL") << " |\n";
    if (!m.error().empty())
        report << "Case failure: " << m.error() << '\n';
    if (!m.factor_bytes_applicable)
        report << "Factor-memory formula not_applicable: report to architect.\n";
    if (m.rss_delta_factor_bytes && m.factor_bytes_applicable) {
        const long page_bytes = sysconf(_SC_PAGESIZE);
        // Eight arrays: a, j, i, diag, solve_work, row, col, icol.
        if (page_bytes > 0 &&
            *m.rss_delta_factor_bytes < m.record.coarse_factor_bytes - 8. * page_bytes)
            report << "metric_anomaly: RSS factor delta below analytic storage minus page slack "
                      "(informational).\n";
    }
    report.flush();
    require(report.good(), "write report.md");
}

void check_report_rows(const std::filesystem::path& path, std::size_t expected) {
    std::ifstream input(path);
    require(input.good(), "reopen results.jsonl");
    std::string line;
    std::size_t rows = 0;
    while (std::getline(input, line)) {
        require(!line.empty() && line.front() == '{' && line.back() == '}',
                "each completed measurement is persisted as one JSON object");
        ++rows;
    }
    require(input.eof() && rows == expected, "exact persisted JSONL record count");
}

void test_failed_measurement_reporting() {
    Fixture f(small);
    // Perturb only the independent oracle: both real solvers still operate on
    // the original A and b. A failed reference R1 must yield a complete red row.
    check(VecScale(f.high.exact, 2.), "deliberately inconsistent reference oracle");
    const auto measured = measure(f);
    require(!measured.correct && measured.gate_a1,
            "reference accuracy failure is retained separately from convergence");
    std::ostringstream json, report;
    write_json(json, measured);
    report_row(report, measured);
    require(json.str().find("\"correct\":false") != std::string::npos &&
                json.str().find("\"error\":null") == std::string::npos &&
                json.str().find("\"coarse_factor_nnz\":") != std::string::npos &&
                report.str().find("FAIL") != std::string::npos,
            "failed reference case emits JSON metrics and a failed report row");

    // A later fixture may be killed before stream destruction. The completed
    // row must already be readable from disk when report_row returns.
    const auto path = std::filesystem::temp_directory_path() /
                      ("colagg-report-" + std::to_string(getpid()) + ".md");
    std::string persisted;
    {
        std::ofstream output(path);
        require(output.good(), "create isolated report persistence file");
        report_row(output, measured);
        std::ifstream input(path);
        persisted.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }
    require(std::filesystem::remove(path), "remove isolated report persistence file");
    require(persisted.find("FAIL") != std::string::npos &&
                persisted.find("Case failure:") != std::string::npos,
            "completed failed report row is persisted before the output stream closes");
}

void test_nonapplicable_factor_reporting() {
    Fixture f(small);
    auto measured = measure(f);
    auto h = hierarchy(f);
    Solver ksp;
    check(KSPCreate(PETSC_COMM_SELF, ksp.out()), "dense-factor test KSP");
    setup_colagg_ksp(ksp, f.high.A, h, f.high.A, f.P);
    PC mg = nullptr;
    KSP coarse = nullptr;
    check(KSPGetPC(ksp, &mg), "dense-factor MG");
    check(PCMGGetCoarseSolve(mg, &coarse), "dense-factor coarse solve");
    Matrix dense;
    check(MatConvert(h.A0, MATSEQDENSE, MAT_INITIAL_MATRIX, dense.out()), "dense coarse operator");
    check(KSPReset(coarse), "reset coarse factor");
    check(KSPSetOperators(coarse, dense, dense), "equivalent dense coarse operator");
    PC lu = nullptr;
    check(KSPGetPC(coarse, &lu), "dense-factor PC");
    check(PCFactorSetMatOrderingType(lu, MATORDERINGNATURAL), "dense-factor natural ordering");
    check(KSPSetUp(coarse), "native dense coarse factorization");
    auto x = duplicate(f.high.b);
    check(VecSet(x, 0), "dense-factor initial iterate");
    measured.record = solve_colagg(ksp, f.high.b, x, f.high.A);
    require(measured.record.converged == PETSC_TRUE,
            "non-SeqAIJ factor still solves the same system");
    require(!std::isfinite(measured.record.coarse_factor_bytes),
            "unsupported analytic factor storage is distinguishable from measured zero");
    measured.factor_bytes_applicable = false;
    std::ostringstream json, report;
    write_json(json, measured);
    report_row(report, measured);
    require(json.str().find("\"coarse_factor_bytes\":null") != std::string::npos &&
                report.str().find("not_applicable") != std::string::npos &&
                report.str().find("architect") != std::string::npos,
            "nonapplicable factor storage is nullable and reported to the architect");
}

void test_scan(const Arguments& args) {
    std::filesystem::create_directories(args.out);
    std::ofstream json(args.out / "results.jsonl", std::ios::trunc);
    std::ofstream report(args.out / "report.md", std::ios::trunc);
    require(json.good() && report.good(), "create acceptance reports");
    report
        << "实测：已完成的测量均写 JSON，保留失败的门与参考 LU 精度；未执行的运行不伪造指标。\n\n"
           "进程 RSS 为保守的组内累计峰值。内存门通过只表明本卡规模，实板门以 K1/E8 为准。\n\n"
           "C 组总 RSS/WU 及三层残差只记录，不作为对照门。因子字节为解析值，null/not_applicable "
           "表示公式不适用。\n\n"
           "| group | mesh | AR | E ratio | three_level | iterations | residual | RSS MiB | "
           "WU/digit | factor nnz | factor bytes (analytic) | coarse WU proxy | reference LU R1 | "
           "correct | gate_a1 | gate_b | gate_c | status |\n"
           "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|\n";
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
                available_memory_limit();
                Fixture f(spec);
                runs.push_back(measure(f));
                write_json(json, runs.back());
                report_row(report, runs.back());
                // The AR=3.3 reference is the mandatory implementation stop.
                // Persist its actual measurements before stopping; other
                // accuracy failures remain red while the full scan continues.
                if (runs.size() == 1)
                    require(runs.back().reference_r1 <= 1e-6, "AR=3.3 reference LU R1 <= 1e-6");
            }
            require(runs.size() == 5, "exactly four A and one additional H records");
            check_report_rows(args.out / "results.jsonl", 5);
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
            available_memory_limit();
            Fixture f({"C", 32, 16, 6, 1, .5, 33, 1});
            ColaggOptions options;
            const auto four = measure(f, options);
            write_json(json, four);
            report_row(report, four);
            options.three_level = true;
            const auto three = measure(f, options);
            write_json(json, three);
            report_row(report, three);
            check_report_rows(args.out / "results.jsonl", 2);
            const bool nnz_lower = four.record.coarse_factor_nnz < three.record.coarse_factor_nnz;
            const bool bytes_applicable =
                four.factor_bytes_applicable && three.factor_bytes_applicable;
            const bool bytes_lower = bytes_applicable && four.record.coarse_factor_bytes <
                                                             three.record.coarse_factor_bytes;
            const bool wu_lower = four.solve_proxy() < three.solve_proxy();
            report << "\ncompare_nnz_lower: " << nnz_lower << "\ncompare_bytes_lower: "
                   << (bytes_applicable ? (bytes_lower ? "true" : "false") : "not_applicable")
                   << "\ncompare_wu_lower: " << wu_lower << '\n';
            if (!bytes_applicable) {
                report << "Factor-memory formula not_applicable: report to architect.\n";
                std::cerr << "Factor-memory formula not_applicable: report to architect.\n";
            }
            require(
                four.correct && four.gate_a1 && nnz_lower && (!bytes_applicable || bytes_lower) &&
                    wu_lower,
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
        test_maps(args.executable);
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
        args.executable = std::filesystem::absolute(argv[0]);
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
        result = std::string(error.what()).find("zero pivot") != std::string::npos ? 3 : 5;
    }
    PetscPopErrorHandler();
    PetscFinalize();
    return result;
}
