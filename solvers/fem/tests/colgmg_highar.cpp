#include "colgmg_highar.hpp"

#include "../../../apps/chipcae-solve/src/kokkos_session.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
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
#include <set>
#include <spawn.h>
#include <sstream>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <type_traits>
#include <unistd.h>
#include <utility>
#include <vector>

extern char** environ;

namespace {
using namespace chipcae::fem::detail;
namespace fs = std::filesystem;
constexpr double alpha = 1e-5, theta0 = 10.0;
// Neither brief fixes g. Freeze 1 K per model length for these synthetic tests;
// published probe timings are not acceptance measurements for this convention.
constexpr double temperature_gradient = 1.0;
constexpr double residual_gate = 1e-12;

void petsc(PetscErrorCode code) {
    if (code) {
        const char* message = nullptr;
        PetscErrorMessage(code, &message, nullptr);
        throw std::runtime_error(std::string("PETSc: ") + (message ? message : "error"));
    }
}
void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}

template <typename T, PetscErrorCode (*Destroy)(T*)>
struct Owner {
    T value = nullptr;
    Owner() = default;
    Owner(const Owner&) = delete;
    Owner& operator=(const Owner&) = delete;
    Owner(Owner&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
    Owner& operator=(Owner&& other) noexcept {
        if (this != &other) {
            Destroy(&value);
            value = std::exchange(other.value, nullptr);
        }
        return *this;
    }
    ~Owner() { Destroy(&value); }
    operator T() const { return value; }
    T* put() { return &value; }
};
using Matrix = Owner<Mat, MatDestroy>;
using Vector = Owner<Vec, VecDestroy>;
using Solver = Owner<KSP, KSPDestroy>;

struct Checks {
    bool passed = true;
    template <typename T, typename U>
    bool test(const std::string& name, T measured, U gate, bool ok) {
        std::cerr << "CHECK " << name << ' ' << std::setprecision(17) << measured << ' ' << gate
                  << (ok ? " PASS\n" : " FAIL\n");
        passed &= ok;
        return ok;
    }
    bool upper(const std::string& name, double measured, double gate) {
        return test(name, measured, gate, std::isfinite(measured) && measured <= gate);
    }
    bool yes(const std::string& name, bool ok) { return test(name, ok, 1, ok); }
};

// This oracle uses pivoted elimination, independently of the component's QR/LU.
std::vector<double> dense_solve(std::vector<double> a, std::vector<double> b) {
    const auto n = b.size();
    for (std::size_t k = 0; k < n; ++k) {
        std::size_t pivot = k;
        for (std::size_t i = k + 1; i < n; ++i)
            if (std::abs(a[i * n + k]) > std::abs(a[pivot * n + k]))
                pivot = i;
        require(std::abs(a[pivot * n + k]) > 0, "independent dense oracle: singular matrix");
        for (std::size_t j = k; j < n; ++j)
            std::swap(a[k * n + j], a[pivot * n + j]);
        std::swap(b[k], b[pivot]);
        for (std::size_t i = k + 1; i < n; ++i) {
            const double f = a[i * n + k] / a[k * n + k];
            for (std::size_t j = k; j < n; ++j)
                a[i * n + j] -= f * a[k * n + j];
            b[i] -= f * b[k];
        }
    }
    for (std::size_t i = n; i-- > 0;) {
        for (std::size_t j = i + 1; j < n; ++j)
            b[i] -= a[i * n + j] * b[j];
        b[i] /= a[i * n + i];
    }
    return b;
}
std::array<double, 3> rbm(double x, double y, double z, int mode) {
    switch (mode) {
    case 0:
        return {1, 0, 0};
    case 1:
        return {0, 1, 0};
    case 2:
        return {0, 0, 1};
    case 3:
        return {0, -z, y};
    case 4:
        return {z, 0, -x};
    default:
        return {-y, x, 0};
    }
}

struct Case {
    std::string name = "S", group = "S";
    int nx = 8, ny = 6, nlayers = 2, kz = 2;
    double ar = 3.3, e_ratio = 1;
    bool laminate = false;
};
struct Fixture {
    Matrix matrix;
    Vector b, x;
    ColgmgHighArInput input;
    std::vector<double> exact;
    double thickness = 0;
};

class ThermalLoad final : public mfem::LinearFormIntegrator {
    const mfem::Vector& lambda;
    const mfem::Vector& mu;

public:
    ThermalLoad(const mfem::Vector& l, const mfem::Vector& m) : lambda(l), mu(m) {}
    using mfem::LinearFormIntegrator::AssembleRHSElementVect;
    void AssembleRHSElementVect(const mfem::FiniteElement& element,
                                mfem::ElementTransformation& transform,
                                mfem::Vector& result) override {
        const int n = element.GetDof();
        result.SetSize(3 * n);
        result = 0.0;
        mfem::DenseMatrix gradient(n, 3);
        mfem::Vector point(3);
        const auto& rule = mfem::IntRules.Get(element.GetGeomType(), 2 * element.GetOrder() + 2);
        for (int q = 0; q < rule.GetNPoints(); ++q) {
            const auto& ip = rule.IntPoint(q);
            transform.SetIntPoint(&ip);
            transform.Transform(ip, point);
            element.CalcPhysDShape(transform, gradient);
            const int attribute = transform.Attribute - 1;
            const double stress = (3 * lambda[attribute] + 2 * mu[attribute]) * alpha *
                                  (theta0 + temperature_gradient * point[2]);
            const double w = ip.weight * transform.Weight() * stress;
            for (int c = 0; c < 3; ++c)
                for (int i = 0; i < n; ++i)
                    result[i + c * n] += w * gradient(i, c);
        }
    }
};

Fixture make_fixture(const Case& spec) {
    const int nz = spec.nlayers * spec.kz;
    const double dx = 1.0 / spec.nx, ly = spec.group == "S" ? 0.75 : 0.6;
    std::vector<double> interfaces(static_cast<std::size_t>(nz + 1), 0);
    for (int k = 0; k < nz; ++k) {
        const double microns = (k == 0 || k == 16) ? 10 : (k % 2 == 1 ? 35 : 74.3);
        const double dz = spec.laminate ? microns * 1e-6 * dx / 0.93e-3 : dx / spec.ar;
        interfaces[static_cast<std::size_t>(k + 1)] = interfaces[static_cast<std::size_t>(k)] + dz;
    }
    auto mesh = mfem::Mesh::MakeCartesian3D(
        spec.nx, spec.ny, nz, mfem::Element::HEXAHEDRON, 1.0, ly, static_cast<double>(nz));
    // Change vertices before constructing either finite element space.
    for (int v = 0; v < mesh.GetNV(); ++v) {
        double* p = mesh.GetVertex(v);
        p[2] = interfaces.at(static_cast<std::size_t>(std::lround(p[2])));
    }
    mfem::Vector lambda(mesh.GetNE()), mu(mesh.GetNE());
    for (int e = 0; e < mesh.GetNE(); ++e) {
        mfem::Vector center(3);
        mesh.GetElementTransformation(e)->Transform(
            mfem::Geometries.GetCenter(mfem::Geometry::CUBE), center);
        const int k =
            static_cast<int>(std::upper_bound(interfaces.begin(), interfaces.end(), center[2]) -
                             interfaces.begin()) -
            1;
        const int layer = k / spec.kz;
        const int ix = static_cast<int>(std::floor(center[0] / dx));
        const int iy = static_cast<int>(std::floor(center[1] * spec.ny / ly));
        double young = (layer == spec.nlayers - 1) ? 25e9 / spec.e_ratio : 25e9;
        if (spec.laminate) {
            young = (layer == 0 || layer == 16) ? 2.5e9 : (layer % 2 == 1 ? 117e9 : 26e9);
            if (layer % 2 == 1 && (ix / 2 + iy / 3 + layer) % 3 == 0)
                young = 26e9;
        }
        constexpr double nu = 0.3;
        lambda[e] = young * nu / ((1 + nu) * (1 - 2 * nu));
        mu[e] = young / (2 * (1 + nu));
        mesh.GetElement(e)->SetAttribute(e + 1);
    }
    mesh.SetAttributes();
    mfem::H1_FECollection collection(2, 3);
    mfem::FiniteElementSpace space(&mesh, &collection, 3, mfem::Ordering::byVDIM);
    Fixture f;
    f.thickness = interfaces.back();
    const auto n = static_cast<std::size_t>(space.GetNDofs());
    f.input.x.resize(n);
    f.input.y.resize(n);
    f.input.z.resize(n);
    f.input.column_id.resize(n);
    for (int e = 0; e < mesh.GetNE(); ++e) {
        mfem::Array<int> dofs;
        space.GetElementDofs(e, dofs);
        const auto& nodes = space.GetFE(e)->GetNodes();
        for (int j = 0; j < dofs.Size(); ++j) {
            const auto i = static_cast<std::size_t>(dofs[j]);
            mfem::Vector point(3);
            mesh.GetElementTransformation(e)->Transform(nodes.IntPoint(j), point);
            f.input.x[i] = point[0];
            f.input.y[i] = point[1];
            f.input.z[i] = point[2];
            const int ix = static_cast<int>(std::lround(2 * spec.nx * point[0]));
            const int iy = static_cast<int>(std::lround(2 * spec.ny * point[1] / ly));
            f.input.column_id[i] = ix + (2 * spec.nx + 1) * iy;
            for (int c = 0; c < 3; ++c)
                require(space.DofToVDof(dofs[j], c) == 3 * dofs[j] + c,
                        "fixture: Ordering::byVDIM must equal 3*i+c");
        }
    }
    // pipeline.cpp's regular-cell vertex selection and constrained components.
    int anchor = -1, along_x = -1, along_y = -1;
    for (int a = 0; a < mesh.GetNV(); ++a) {
        const double* p = mesh.GetVertex(a);
        for (int b = 0; b < mesh.GetNV(); ++b) {
            const double* q = mesh.GetVertex(b);
            if (std::abs(q[2] - p[2]) <= 1e-15 && std::abs(q[1] - p[1]) <= 1e-15 && q[0] > p[0])
                along_x = b;
            if (std::abs(q[2] - p[2]) <= 1e-15 && std::abs(q[0] - p[0]) <= 1e-15 && q[1] > p[1])
                along_y = b;
        }
        if (along_x >= 0 && along_y >= 0) {
            anchor = a;
            break;
        }
        along_x = along_y = -1;
    }
    require(anchor >= 0, "fixture: 3-2-1 vertex selection failed");
    mfem::Array<int> essential;
    for (auto [v, count] : {std::pair{anchor, 3}, std::pair{along_x, 2}, std::pair{along_y, 1}}) {
        mfem::Array<int> dofs;
        space.GetVertexVDofs(v, dofs);
        for (int c = 3 - count; c < 3; ++c)
            essential.Append(dofs[c]);
    }
    essential.Sort();
    essential.Unique();
    require(essential.Size() == 6, "fixture: 3-2-1 must constrain exactly six DOFs");
    for (int dof : essential)
        f.input.essential_dofs.push_back(dof);
    mfem::PWConstCoefficient l(lambda), m(mu);
    mfem::BilinearForm form(&space);
    form.SetDiagonalPolicy(mfem::Operator::DIAG_ONE);
    form.AddDomainIntegrator(new mfem::ElasticityIntegrator(l, m));
    mfem::LinearForm load(&space);
    load.AddDomainIntegrator(new ThermalLoad(lambda, mu));
    mfem::GridFunction displacement(&space);
    displacement = 0.0;
    form.Assemble();
    form.Finalize(0);
    load.Assemble();
    mfem::OperatorPtr op;
    mfem::Vector initial, rhs;
    form.FormLinearSystem(essential, displacement, load, op, initial, rhs);
    auto* a = op.As<mfem::SparseMatrix>();
    require(a != nullptr, "fixture: expected serial sparse matrix");
    std::vector<PetscInt> nnz(static_cast<std::size_t>(a->Height()));
    for (int i = 0; i < a->Height(); ++i)
        nnz[static_cast<std::size_t>(i)] = a->GetI()[i + 1] - a->GetI()[i];
    petsc(MatCreateSeqAIJ(PETSC_COMM_SELF, a->Height(), a->Width(), 0, nnz.data(), f.matrix.put()));
    for (int i = 0; i < a->Height(); ++i) {
        const PetscInt row = i;
        std::vector<PetscInt> cols;
        std::vector<PetscScalar> values;
        for (int j = a->GetI()[i]; j < a->GetI()[i + 1]; ++j) {
            cols.push_back(a->GetJ()[j]);
            values.push_back(a->GetData()[j]);
        }
        petsc(MatSetValues(f.matrix,
                           1,
                           &row,
                           static_cast<PetscInt>(cols.size()),
                           cols.data(),
                           values.data(),
                           INSERT_VALUES));
    }
    petsc(MatAssemblyBegin(f.matrix, MAT_FINAL_ASSEMBLY));
    petsc(MatAssemblyEnd(f.matrix, MAT_FINAL_ASSEMBLY));
    f.input.A = f.matrix;
    petsc(MatCreateVecs(f.matrix, f.x.put(), f.b.put()));
    PetscScalar* data = nullptr;
    petsc(VecGetArray(f.b, &data));
    std::copy(rhs.GetData(), rhs.GetData() + rhs.Size(), data);
    petsc(VecRestoreArray(f.b, &data));
    petsc(VecSet(f.x, 0));
    // test_fem_thermal_bow.py:47 reference_u, with H = this fixture's thickness.
    f.exact.resize(3 * n);
    for (std::size_t i = 0; i < n; ++i) {
        const double x = f.input.x[i], y = f.input.y[i], z = f.input.z[i];
        f.exact[3 * i] = alpha * (theta0 + temperature_gradient * z) * x;
        f.exact[3 * i + 1] = alpha * (theta0 + temperature_gradient * z) * y;
        f.exact[3 * i + 2] = alpha * (theta0 * z + temperature_gradient * z * z / 2) -
                             alpha * temperature_gradient * (x * x + y * y) / 2;
    }
    // Determine the rigid adjustment solely from the six homogeneous constraints.
    std::vector<double> rigid(36), values(6);
    for (std::size_t j = 0; j < 6; ++j) {
        const auto dof = static_cast<std::size_t>(f.input.essential_dofs[j]);
        const auto i = dof / 3;
        values[j] = -f.exact[dof];
        for (int mode = 0; mode < 6; ++mode)
            rigid[6 * j + static_cast<std::size_t>(mode)] =
                rbm(f.input.x[i], f.input.y[i], f.input.z[i], mode)[dof % 3];
    }
    const auto coefficients = dense_solve(rigid, values);
    for (std::size_t i = 0; i < n; ++i)
        for (int mode = 0; mode < 6; ++mode) {
            const auto motion = rbm(f.input.x[i], f.input.y[i], f.input.z[i], mode);
            for (std::size_t c = 0; c < 3; ++c)
                f.exact[3 * i + c] += coefficients[static_cast<std::size_t>(mode)] * motion[c];
        }
    return f;
}

Fixture small_spd() {
    Fixture f;
    constexpr PetscInt n = 36;
    f.input.essential_dofs = {0, 1, 2, 3, 4, 5};
    for (int i = 0; i < 12; ++i) {
        f.input.column_id.push_back(i % 4);
        f.input.x.push_back(i % 4);
        f.input.y.push_back(0);
        f.input.z.push_back(i / 4);
    }
    petsc(MatCreateSeqAIJ(PETSC_COMM_SELF, n, n, 3, nullptr, f.matrix.put()));
    for (PetscInt i = 0; i < n; ++i) {
        petsc(MatSetValue(f.matrix, i, i, i < 6 ? 1 : 4 + 0.03 * i, INSERT_VALUES));
        if (i >= 6 && i + 1 < n) {
            petsc(MatSetValue(f.matrix, i, i + 1, -1, INSERT_VALUES));
            petsc(MatSetValue(f.matrix, i + 1, i, -1, INSERT_VALUES));
        }
    }
    petsc(MatAssemblyBegin(f.matrix, MAT_FINAL_ASSEMBLY));
    petsc(MatAssemblyEnd(f.matrix, MAT_FINAL_ASSEMBLY));
    f.input.A = f.matrix;
    petsc(MatCreateVecs(f.matrix, f.x.put(), f.b.put()));
    petsc(VecSet(f.x, 0));
    PetscScalar* data = nullptr;
    petsc(VecGetArray(f.b, &data));
    for (PetscInt i = 0; i < n; ++i)
        data[i] = i < 6 ? 0 : 1 + 0.1 * i;
    petsc(VecRestoreArray(f.b, &data));
    return f;
}

double true_relative(Mat a, Vec b, Vec x) {
    Vector r;
    petsc(VecDuplicate(b, r.put()));
    petsc(MatMult(a, x, r));
    petsc(VecAYPX(r, -1, b));
    PetscReal bn = 0, rn = 0;
    petsc(VecNorm(b, NORM_2, &bn));
    petsc(VecNorm(r, NORM_2, &rn));
    require(bn > 0, "fixture: zero RHS");
    return rn / bn;
}

struct LocalSpace {
    std::vector<PetscInt> rows;
    std::vector<double> basis;
    int rank = 0;
    PetscInt first = 0;
};
struct ProjectionResult {
    bool correct = false;
    double max_relative = std::numeric_limits<double>::infinity();
};

// Twice-reorthogonalized MGS is an independent least-squares oracle. It never
// uses the component's modal formulas to obtain the projection coefficients.
std::vector<double>
local_projection(const std::vector<double>& basis, int rank, const std::vector<double>& target) {
    const auto m = target.size();
    std::vector<double> q = basis, projected(m, 0);
    for (int j = 0; j < rank; ++j) {
        const auto offset = static_cast<std::size_t>(j) * m;
        for (int pass = 0; pass < 2; ++pass)
            for (int k = 0; k < j; ++k) {
                const auto previous = static_cast<std::size_t>(k) * m;
                double dot = 0;
                for (std::size_t i = 0; i < m; ++i)
                    dot += q[previous + i] * q[offset + i];
                for (std::size_t i = 0; i < m; ++i)
                    q[offset + i] -= dot * q[previous + i];
            }
        double norm = 0;
        for (std::size_t i = 0; i < m; ++i)
            norm = std::hypot(norm, q[offset + i]);
        if (!(norm > 1e-15))
            return std::vector<double>(m, std::numeric_limits<double>::quiet_NaN());
        for (std::size_t i = 0; i < m; ++i)
            q[offset + i] /= norm;
        double dot = 0;
        for (std::size_t i = 0; i < m; ++i)
            dot += q[offset + i] * target[i];
        for (std::size_t i = 0; i < m; ++i)
            projected[i] += dot * q[offset + i];
    }
    return projected;
}

ProjectionResult check_projection(const ColgmgHighArInput& in,
                                  const ColgmgHighArHierarchy& h,
                                  Checks& checks,
                                  bool trial_modes) {
    if (!checks.yes("P_exists", h.P != nullptr))
        return {};
    const int columns = *std::max_element(in.column_id.begin(), in.column_id.end()) + 1;
    std::vector<LocalSpace> local(static_cast<std::size_t>(columns));
    std::vector<std::size_t> position(3 * in.x.size());
    const std::set<PetscInt> essential(in.essential_dofs.begin(), in.essential_dofs.end());
    for (std::size_t i = 0; i < in.x.size(); ++i) {
        auto& block = local.at(static_cast<std::size_t>(in.column_id[i]));
        for (PetscInt c = 0; c < 3; ++c) {
            const auto row = 3 * i + static_cast<std::size_t>(c);
            position[row] = block.rows.size();
            block.rows.push_back(static_cast<PetscInt>(row));
        }
    }
    PetscInt coarse = 0;
    for (auto& block : local) {
        block.first = coarse;
        block.rank = block.rows.size() == 3 ? 3 : 5;
        coarse += block.rank;
        block.basis.resize(block.rows.size() * static_cast<std::size_t>(block.rank), 0);
    }
    PetscInt nr = 0, nc = 0;
    petsc(MatGetSize(h.P, &nr, &nc));
    if (!checks.yes("P_dimensions",
                    nr == static_cast<PetscInt>(3 * in.x.size()) && nc == coarse + 6))
        return {};
    double injection_error = 0, foreign_support = 0, pinned_modal = 0;
    std::array<double, 6> injection_diagonal{};
    for (PetscInt row = 0; row < nr; ++row) {
        auto& block =
            local.at(static_cast<std::size_t>(in.column_id[static_cast<std::size_t>(row / 3)]));
        PetscInt count = 0;
        const PetscInt* cols = nullptr;
        const PetscScalar* values = nullptr;
        petsc(MatGetRow(h.P, row, &count, &cols, &values));
        std::array<double, 6> injection{};
        for (PetscInt j = 0; j < count; ++j) {
            const double value = PetscRealPart(values[j]);
            if (cols[j] >= coarse && cols[j] < coarse + 6)
                injection[static_cast<std::size_t>(cols[j] - coarse)] = value;
            else if (cols[j] >= block.first && cols[j] < block.first + block.rank) {
                block.basis[static_cast<std::size_t>(cols[j] - block.first) * block.rows.size() +
                            position[static_cast<std::size_t>(row)]] = value;
                if (essential.contains(row))
                    pinned_modal = std::max(pinned_modal, std::abs(value));
            } else
                foreign_support = std::max(foreign_support, std::abs(value));
        }
        petsc(MatRestoreRow(h.P, row, &count, &cols, &values));
        for (std::size_t j = 0; j < 6; ++j) {
            if (row == in.essential_dofs[j])
                injection_diagonal[j] = injection[j];
            injection_error =
                std::max(injection_error,
                         std::abs(injection[j] - (row == in.essential_dofs[j] ? 1.0 : 0.0)));
        }
    }
    checks.upper("unsmoothed_column_support", foreign_support, 0);
    checks.upper("essential_modal_rows", pinned_modal, 0);
    checks.upper("essential_injections", injection_error, 1e-14);
    ProjectionResult result{true, 0};
    for (int mode = 0; mode < 6; ++mode) {
        double error2 = 0, norm2 = 0;
        for (const auto& block : local) {
            std::vector<double> target(block.rows.size());
            for (std::size_t j = 0; j < target.size(); ++j) {
                const auto row = block.rows[j];
                const auto i = static_cast<std::size_t>(row / 3);
                target[j] =
                    essential.contains(row) ? 0 : rbm(in.x[i], in.y[i], in.z[i], mode)[row % 3];
            }
            const auto fitted = local_projection(block.basis, block.rank, target);
            for (std::size_t j = 0; j < target.size(); ++j) {
                error2 += (fitted[j] - target[j]) * (fitted[j] - target[j]);
                norm2 += target[j] * target[j];
            }
        }
        const double relative = norm2 > 0 ? std::sqrt(error2 / norm2) : std::sqrt(error2);
        result.correct &= checks.upper("rbm_" + std::to_string(mode), relative, 1e-12);
        result.max_relative = std::isfinite(relative) ? std::max(result.max_relative, relative)
                                                      : std::numeric_limits<double>::infinity();
    }
    if (trial_modes) {
        double maximum = 0;
        for (const auto& block : local) {
            double center = 0;
            for (std::size_t j = 0; j < block.rows.size(); j += 3)
                center += in.z[static_cast<std::size_t>(block.rows[j] / 3)];
            center /= static_cast<double>(block.rows.size() / 3);
            for (int mode = 0; mode < block.rank; ++mode) {
                std::vector<double> target(block.rows.size()), pinned(block.rows.size(), 0);
                for (std::size_t j = 0; j < target.size(); ++j) {
                    const auto row = block.rows[j];
                    const auto i = static_cast<std::size_t>(row / 3);
                    const int c = static_cast<int>(row % 3);
                    const double value = mode < 3    ? (c == mode ? 1 : 0)
                                         : mode == 3 ? (c == 1 ? -(in.z[i] - center) : 0)
                                                     : (c == 0 ? in.z[i] - center : 0);
                    if (essential.contains(row))
                        pinned[j] =
                            value *
                            injection_diagonal[static_cast<std::size_t>(
                                std::find(in.essential_dofs.begin(), in.essential_dofs.end(), row) -
                                in.essential_dofs.begin())];
                    else
                        target[j] = value;
                }
                const auto fitted = local_projection(block.basis, block.rank, target);
                for (std::size_t j = 0; j < target.size(); ++j) {
                    const auto row = block.rows[j];
                    const auto i = static_cast<std::size_t>(row / 3);
                    const int component = static_cast<int>(row % 3);
                    const double original = mode < 3    ? (component == mode ? 1 : 0)
                                            : mode == 3 ? (component == 1 ? -(in.z[i] - center) : 0)
                                                        : (component == 0 ? in.z[i] - center : 0);
                    const double error = std::abs(fitted[j] + pinned[j] - original);
                    maximum = std::isfinite(error) ? std::max(maximum, error)
                                                   : std::numeric_limits<double>::infinity();
                }
            }
        }
        result.correct &= checks.upper("trial_reproduction_including_pins", maximum, 1e-14);
    }
    result.correct &= foreign_support <= 0 && pinned_modal <= 0 && injection_error <= 1e-14;
    return result;
}

void configure_direct(KSP ksp, Mat a, const char* factor = PCLU) {
    petsc(KSPSetOperators(ksp, a, a));
    petsc(KSPSetType(ksp, KSPPREONLY));
    petsc(KSPSetErrorIfNotConverged(ksp, PETSC_TRUE));
    PC pc = nullptr;
    petsc(KSPGetPC(ksp, &pc));
    petsc(PCSetType(pc, factor));
    petsc(PCFactorSetMatSolverType(pc, MATSOLVERPETSC));
    petsc(PCFactorSetMatOrderingType(pc, MATORDERINGND));
    petsc(PCFactorSetShiftType(pc, MAT_SHIFT_NONE));
    petsc(KSPSetUp(ksp));
    PCFailedReason failure = PC_NOERROR;
    petsc(PCGetFailedReason(pc, &failure));
    require(failure == PC_NOERROR, "unshifted factorization failed (possible zero pivot)");
}

bool check_spd(const ColgmgHighArHierarchy& h, Checks& checks) {
    if (!checks.yes("A_c_exists", h.A_c != nullptr))
        return false;
    Matrix scaled;
    petsc(MatDuplicate(h.A_c, MAT_COPY_VALUES, scaled.put()));
    PetscReal norm = 0;
    petsc(MatNorm(h.A_c, NORM_INFINITY, &norm));
    if (!checks.yes("coarse_norm_positive", norm > 0 && std::isfinite(norm)))
        return false;
    petsc(MatScale(scaled, 1 / norm));
    PetscBool symmetric = PETSC_FALSE;
    petsc(MatIsSymmetric(scaled, 1e-12, &symmetric));
    bool ok = checks.yes("scaled_coarse_symmetry", symmetric == PETSC_TRUE);
    PetscInt n = 0;
    petsc(MatGetSize(h.A_c, &n, nullptr));
    if (n <= 4000) {
        Matrix dense;
        petsc(MatConvert(scaled, MATSEQDENSE, MAT_INITIAL_MATRIX, dense.put()));
        const PetscScalar* data = nullptr;
        petsc(MatDenseGetArrayRead(dense, &data));
        std::vector<PetscScalar> eigenmatrix(data, data + n * n);
        petsc(MatDenseRestoreArrayRead(dense, &data));
        const PetscBLASInt size = static_cast<PetscBLASInt>(n), lwork = std::max(1, 3 * size);
        PetscBLASInt info = 0;
        std::vector<PetscReal> eigenvalues(static_cast<std::size_t>(n));
        std::vector<PetscScalar> work(static_cast<std::size_t>(lwork));
        LAPACKsyev_("N",
                    "U",
                    &size,
                    eigenmatrix.data(),
                    &size,
                    eigenvalues.data(),
                    work.data(),
                    &lwork,
                    &info);
        require(info == 0, "independent symmetric eigensolver failed");
        ok &= checks.test("coarse_lambda_min",
                          eigenvalues.front(),
                          0,
                          std::isfinite(eigenvalues.front()) && eigenvalues.front() > 0);
    } else {
        Solver cholesky;
        petsc(KSPCreate(PETSC_COMM_SELF, cholesky.put()));
        configure_direct(cholesky, h.A_c, PCCHOLESKY);
        ok &= checks.yes("coarse_unshifted_cholesky", true);
    }
    Solver lu;
    petsc(KSPCreate(PETSC_COMM_SELF, lu.put()));
    configure_direct(lu, h.A_c);
    ok &= checks.yes("coarse_unshifted_LU", true);
    double injection_error = 0;
    for (PetscInt i = n - 6; i < n; ++i) {
        PetscScalar value = 0;
        petsc(MatGetValues(h.A_c, 1, &i, 1, &i, &value));
        injection_error = std::max(injection_error, std::abs(PetscRealPart(value) - 1));
    }
    ok &= checks.upper("coarse_injection_diagonal", injection_error, 1e-14);
    return ok;
}

void check_rap(const ColgmgHighArInput& in, const ColgmgHighArHierarchy& h, Checks& checks) {
    if (!h.P || !h.A_c)
        return;
    Vector c, fine, afine, reference, actual;
    petsc(MatCreateVecs(h.A_c, c.put(), actual.put()));
    petsc(MatCreateVecs(in.A, fine.put(), afine.put()));
    petsc(VecDuplicate(c, reference.put()));
    PetscInt n = 0;
    petsc(VecGetSize(c, &n));
    PetscScalar* values = nullptr;
    petsc(VecGetArray(c, &values));
    for (PetscInt i = 0; i < n; ++i)
        values[i] = std::sin(0.17 * (i + 1));
    petsc(VecRestoreArray(c, &values));
    petsc(MatMult(h.P, c, fine));
    petsc(MatMult(in.A, fine, afine));
    petsc(MatMultTranspose(h.P, afine, reference));
    petsc(MatMult(h.A_c, c, actual));
    PetscReal denominator = 0, error = 0;
    petsc(VecNorm(reference, NORM_2, &denominator));
    petsc(VecAXPY(actual, -1, reference));
    petsc(VecNorm(actual, NORM_2, &error));
    checks.upper("Galerkin_action", error / denominator, 1e-12);
}

struct Perturbation {
    int remaining = 0, calls = 0;
    PetscInt iterations = 0;
    bool segment_configuration = true;
};
PetscErrorCode
force_divergence(KSP, PetscInt, PetscReal, KSPConvergedReason* reason, void*) noexcept {
    *reason = KSP_DIVERGED_BREAKDOWN;
    return 0;
}
PetscErrorCode perturb_solution(KSP ksp, Vec, Vec x, void* context) noexcept {
    try {
        auto& p = *static_cast<Perturbation*>(context);
        KSPType type = nullptr;
        KSPNormType norm;
        PetscReal rtol = 0, atol = 0;
        PetscInt maxits = 0, iterations = 0;
        PetscBool nonzero = PETSC_FALSE;
        petsc(KSPGetType(ksp, &type));
        petsc(KSPGetNormType(ksp, &norm));
        petsc(KSPGetTolerances(ksp, &rtol, &atol, nullptr, &maxits));
        petsc(KSPGetInitialGuessNonzero(ksp, &nonzero));
        p.segment_configuration &= type && std::strcmp(type, KSPCG) == 0 &&
                                   norm == KSP_NORM_UNPRECONDITIONED &&
                                   std::abs(rtol - 1e-12) <= 1e-27 && std::abs(atol) <= 1e-30 &&
                                   maxits == 1000 - p.iterations && (p.calls == 0 || nonzero);
        petsc(KSPGetIterationNumber(ksp, &iterations));
        p.iterations += iterations;
        ++p.calls;
        if (p.remaining > 0) {
            --p.remaining;
            petsc(VecShift(x, 1e-4));
        }
        return 0;
    } catch (...) {
        return PETSC_ERR_LIB;
    }
}

void check_restarts(Checks& checks) {
    for (const int perturbations : {1, 10}) {
        auto f = small_spd();
        Solver ksp;
        petsc(KSPCreate(PETSC_COMM_SELF, ksp.put()));
        // Deliberately incompatible prior settings must be reset by every segment.
        petsc(KSPSetType(ksp, KSPGMRES));
        petsc(KSPSetNormType(ksp, KSP_NORM_NONE));
        petsc(KSPSetTolerances(ksp, 1e-3, 1e-4, PETSC_DEFAULT, 7));
        Perturbation p;
        p.remaining = perturbations;
        petsc(KSPSetPostSolve(ksp, perturb_solution, &p));
        const auto record = solve_colgmg_highar(ksp, f.b, f.x, f.input);
        const std::string prefix = perturbations == 1 ? "restart_recovery_" : "restart_cap_";
        checks.yes(prefix + "callback_called", p.calls > 0);
        checks.yes(prefix + "segment_settings", p.segment_configuration);
        checks.yes(prefix + "iteration_sum",
                   record.iterations == p.iterations && record.iterations > 0);
        checks.yes(prefix + "budget", record.iterations <= 1000);
        const auto expected = perturbations == 1 ? 1 : 3;
        checks.test(prefix + "restarts", record.restarts, expected, record.restarts == expected);
        checks.test(prefix + "segments", p.calls, expected + 1, p.calls == expected + 1);
        const double actual = true_relative(f.matrix, f.b, f.x);
        checks.upper(
            prefix + "record_residual", std::abs(record.true_rel_residual - actual), 1e-14);
        if (perturbations == 1) {
            checks.yes(prefix + "converged", record.converged && record.ksp_reason > 0);
            checks.upper(prefix + "true_residual", actual, residual_gate);
        } else {
            checks.yes(prefix + "rejected", !record.converged && actual > residual_gate);
        }
    }
    auto f = small_spd();
    Solver ksp;
    petsc(KSPCreate(PETSC_COMM_SELF, ksp.put()));
    Perturbation p;
    petsc(KSPSetConvergenceTest(ksp, force_divergence, nullptr, nullptr));
    petsc(KSPSetPostSolve(ksp, perturb_solution, &p));
    const auto record = solve_colgmg_highar(ksp, f.b, f.x, f.input);
    checks.yes("negative_reason_no_restart",
               record.ksp_reason < 0 && record.restarts == 0 && !record.converged && p.calls == 1);
    checks.yes("negative_reason_iteration_sum", record.iterations == p.iterations);
}

void check_packed_smoother(Checks& checks) {
    auto f = small_spd();
    Matrix original_matrix;
    petsc(MatDuplicate(f.matrix, MAT_COPY_VALUES, original_matrix.put()));
    auto hierarchy = build_colgmg_highar(f.input);
    const Mat original_p = hierarchy.P, original_ac = hierarchy.A_c;
    ColgmgHighArHierarchy moved(std::move(hierarchy));
    checks.yes("move_constructor_clears_source", !hierarchy.P && !hierarchy.A_c);
    ColgmgHighArHierarchy assigned;
    assigned = std::move(moved);
    checks.yes("move_assignment_clears_source", !moved.P && !moved.A_c);
    if (!checks.yes("move_preserves_operators",
                    assigned.P && assigned.A_c && assigned.P == original_p &&
                        assigned.A_c == original_ac))
        return;
    Solver ksp;
    petsc(KSPCreate(PETSC_COMM_SELF, ksp.put()));
    auto disposable_input = f.input;
    setup_colgmg_highar_ksp(ksp, disposable_input, assigned);
    petsc(KSPSetUp(ksp));
    PC pc = nullptr;
    petsc(KSPGetPC(ksp, &pc));
    PCType type = nullptr;
    petsc(PCGetType(pc, &type));
    if (!checks.yes("two_level_PCMG", type && std::strcmp(type, PCMG) == 0))
        return;
    PetscInt levels = 0;
    PCMGType cycle;
    PCMGGalerkinType galerkin;
    petsc(PCMGGetLevels(pc, &levels));
    petsc(PCMGGetType(pc, &cycle));
    petsc(PCMGGetGalerkin(pc, &galerkin));
    checks.test("MG_levels", levels, 2, levels == 2);
    checks.yes("MG_multiplicative", cycle == PC_MG_MULTIPLICATIVE);
    checks.yes("MG_explicit_Galerkin", galerkin == PC_MG_GALERKIN_NONE);
    KSP smooth = nullptr, coarse = nullptr;
    petsc(PCMGGetSmoother(pc, 1, &smooth));
    petsc(PCMGGetCoarseSolve(pc, &coarse));
    KSPType ktype = nullptr;
    petsc(KSPGetType(smooth, &ktype));
    checks.yes("fine_Chebyshev", ktype && std::strcmp(ktype, KSPCHEBYSHEV) == 0);
    KSPNormType norm;
    PetscInt degree = 0;
    petsc(KSPGetNormType(smooth, &norm));
    petsc(KSPGetTolerances(smooth, nullptr, nullptr, nullptr, &degree));
    checks.yes("fine_fixed_degree_2", norm == KSP_NORM_NONE && degree == 2);
    Mat fine_op = nullptr, coarse_op = nullptr;
    petsc(KSPGetOperators(smooth, &fine_op, nullptr));
    petsc(KSPGetOperators(coarse, &coarse_op, nullptr));
    checks.yes("fine_operator_installed", fine_op == f.input.A);
    PetscBool equal = PETSC_FALSE;
    petsc(MatEqual(coarse_op, assigned.A_c, &equal));
    checks.yes("coarse_operator_installed", equal);
    petsc(KSPGetType(coarse, &ktype));
    checks.yes("coarse_PREONLY", ktype && std::strcmp(ktype, KSPPREONLY) == 0);
    PC coarse_pc = nullptr, block_pc = nullptr;
    petsc(KSPGetPC(coarse, &coarse_pc));
    petsc(PCGetType(coarse_pc, &type));
    checks.yes("coarse_PCLU", type && std::strcmp(type, PCLU) == 0);
    MatFactorShiftType shift;
    petsc(PCFactorGetShiftType(coarse_pc, &shift));
    checks.yes("coarse_no_shift", shift == MAT_SHIFT_NONE);
    petsc(KSPGetPC(smooth, &block_pc));
    petsc(PCGetType(block_pc, &type));
    if (!checks.yes("column_PCSHELL", type && std::strcmp(type, PCSHELL) == 0))
        return;
    // Destroy the caller's hierarchy before applying the shell: its maps and
    // factors must have independent ownership. Original DOFs interleave columns.
    assigned = ColgmgHighArHierarchy{};
    disposable_input = ColgmgHighArInput{};
    Vector result;
    petsc(VecDuplicate(f.b, result.put()));
    petsc(VecSet(result, 7));
    PetscLogDouble before = 0, after = 0;
    petsc(PetscGetFlops(&before));
    petsc(PCApply(block_pc, f.b, result));
    petsc(PetscGetFlops(&after));
    const PetscScalar* b = nullptr;
    const PetscScalar* actual = nullptr;
    petsc(VecGetArrayRead(f.b, &b));
    petsc(VecGetArrayRead(result, &actual));
    double max_error = 0, expected_flops = 0;
    for (int column = 0; column < 4; ++column) {
        std::vector<PetscInt> rows;
        for (PetscInt node = column; node < 12; node += 4)
            for (PetscInt c = 0; c < 3; ++c)
                rows.push_back(3 * node + c);
        const auto n = rows.size();
        std::vector<PetscScalar> block(n * n);
        petsc(MatGetValues(f.matrix,
                           static_cast<PetscInt>(n),
                           rows.data(),
                           static_cast<PetscInt>(n),
                           rows.data(),
                           block.data()));
        std::vector<double> matrix(block.begin(), block.end()), rhs(n);
        for (std::size_t i = 0; i < n; ++i)
            rhs[i] = PetscRealPart(b[rows[i]]);
        const auto reference = dense_solve(matrix, rhs);
        for (std::size_t i = 0; i < n; ++i)
            max_error =
                std::max(max_error, std::abs(PetscRealPart(actual[rows[i]]) - reference[i]));
        expected_flops += 2 * static_cast<double>(n * n);
    }
    petsc(VecRestoreArrayRead(f.b, &b));
    petsc(VecRestoreArrayRead(result, &actual));
    checks.upper("packed_noncontiguous_column_solve", max_error, 1e-13);
    checks.upper("column_apply_flops", std::abs(after - before - expected_flops), 0.5);
    petsc(VecScale(f.b, -2));
    petsc(VecSet(f.x, -11));
    petsc(PCApply(block_pc, f.b, f.x));
    petsc(VecAXPY(f.x, 2, result));
    PetscReal repeat = 0;
    petsc(VecNorm(f.x, NORM_INFINITY, &repeat));
    checks.upper("column_scratch_reuse", repeat, 1e-13);

    // A PCApply destination is output; a Chebyshev initial guess belongs to KSP.
    petsc(VecSet(f.x, 0));
    petsc(VecSet(result, 7));
    petsc(PCApply(block_pc, f.x, result));
    petsc(VecNorm(result, NORM_INFINITY, &repeat));
    checks.upper("column_zero_rhs_overwrites_output", repeat, 1e-13);

    Vector guess, residual, correction;
    petsc(VecDuplicate(f.b, guess.put()));
    petsc(VecDuplicate(f.b, residual.put()));
    petsc(VecDuplicate(f.b, correction.put()));
    petsc(VecSet(guess, 0.125));
    petsc(MatMult(f.matrix, guess, residual));
    petsc(VecAYPX(residual, -1, f.b));
    // Fix the spectrum so both solves apply the same degree-two polynomial.
    petsc(KSPChebyshevSetEigenvalues(smooth, 2, 0.1));
    petsc(KSPSetInitialGuessNonzero(smooth, PETSC_FALSE));
    petsc(KSPSolve(smooth, residual, correction));
    petsc(VecShift(correction, 0.125));
    petsc(KSPSetInitialGuessNonzero(smooth, PETSC_TRUE));
    petsc(KSPSolve(smooth, f.b, guess));
    petsc(VecAXPY(guess, -1, correction));
    petsc(VecNorm(guess, NORM_INFINITY, &repeat));
    checks.upper("Chebyshev_preserves_initial_guess", repeat, 1e-13);
    petsc(MatEqual(f.matrix, original_matrix, &equal));
    checks.yes("operating_matrix_unchanged", equal);
    MatSolverType solver_type = nullptr;
    petsc(PCFactorGetMatSolverType(coarse_pc, &solver_type));
    checks.yes("coarse_solver_PETSc", solver_type && std::strcmp(solver_type, MATSOLVERPETSC) == 0);
}

template <typename Mutate>
void unsupported(Checks& checks,
                 const std::string& name,
                 const ColgmgHighArInput& original,
                 const std::string& field,
                 Mutate mutate) {
    auto input = original;
    mutate(input);
    bool rejected = false;
    try {
        auto h = build_colgmg_highar(input);
    } catch (const ColgmgHighArUnsupported& error) {
        rejected = std::string(error.what()).find(field) != std::string::npos;
        std::cerr << "DIAGNOSTIC " << name << ' ' << error.what() << '\n';
    }
    checks.yes("unsupported_" + name, rejected);
}

void check_invalid_inputs(Checks& checks) {
    auto f = small_spd();
    const auto& in = f.input;
    unsupported(checks, "null_A", in, "A", [](auto& x) { x.A = nullptr; });
    unsupported(checks, "empty_nodes", in, "column_id", [](auto& x) {
        x.column_id.clear();
        x.x.clear();
        x.y.clear();
        x.z.clear();
    });
    unsupported(checks, "column_length", in, "column_id", [](auto& x) { x.column_id.pop_back(); });
    unsupported(checks, "x_length", in, "x", [](auto& x) { x.x.pop_back(); });
    unsupported(checks, "y_length", in, "y", [](auto& x) { x.y.pop_back(); });
    unsupported(checks, "z_length", in, "z", [](auto& x) { x.z.pop_back(); });
    unsupported(checks, "nan_x", in, "x", [](auto& x) {
        x.x[0] = std::numeric_limits<double>::quiet_NaN();
    });
    unsupported(checks, "inf_y", in, "y", [](auto& x) {
        x.y[0] = std::numeric_limits<double>::infinity();
    });
    unsupported(checks, "nan_z", in, "z", [](auto& x) {
        x.z[0] = std::numeric_limits<double>::quiet_NaN();
    });
    unsupported(checks, "missing_constraint", in, "essential_dofs", [](auto& x) {
        x.essential_dofs.pop_back();
    });
    unsupported(checks, "extra_constraint", in, "essential_dofs", [](auto& x) {
        x.essential_dofs.push_back(7);
    });
    unsupported(checks, "duplicate_constraint", in, "essential_dofs", [](auto& x) {
        x.essential_dofs[5] = 0;
    });
    unsupported(checks, "negative_constraint", in, "essential_dofs", [](auto& x) {
        x.essential_dofs[5] = -1;
    });
    unsupported(checks, "out_of_range_constraint", in, "essential_dofs", [](auto& x) {
        x.essential_dofs[5] = 36;
    });
    unsupported(checks, "negative_column", in, "column_id", [](auto& x) { x.column_id[0] = -1; });
    unsupported(checks, "missing_column", in, "column_id", [](auto& x) {
        for (auto& id : x.column_id)
            if (id >= 2)
                ++id;
    });
    unsupported(checks, "inconsistent_x", in, "x", [](auto& x) { x.x[8] += 0.1; });
    unsupported(checks, "inconsistent_y", in, "y", [](auto& x) { x.y[8] += 0.1; });
    unsupported(checks, "rank5_support", in, "column_id", [](auto& x) {
        x.essential_dofs = {0, 1, 2, 12, 13, 14};
    });
    unsupported(
        checks, "degenerate_QR", in, "column_id", [](auto& x) { x.z[0] = x.z[4] = x.z[8] = 0; });
    unsupported(checks, "near_degenerate_QR", in, "column_id", [](auto& x) {
        for (auto& z : x.z)
            z *= 1e-15;
    });
    Matrix rectangular, wrong_size, dense;
    petsc(MatCreateSeqAIJ(PETSC_COMM_SELF, 36, 35, 1, nullptr, rectangular.put()));
    petsc(MatCreateSeqAIJ(PETSC_COMM_SELF, 35, 35, 1, nullptr, wrong_size.put()));
    petsc(MatCreateSeqDense(PETSC_COMM_SELF, 36, 36, nullptr, dense.put()));
    for (Mat a : {rectangular.value, wrong_size.value, dense.value}) {
        petsc(MatAssemblyBegin(a, MAT_FINAL_ASSEMBLY));
        petsc(MatAssemblyEnd(a, MAT_FINAL_ASSEMBLY));
    }
    unsupported(checks, "rectangular_A", in, "A", [&](auto& x) { x.A = rectangular; });
    unsupported(checks, "wrong_A_dimension", in, "A", [&](auto& x) { x.A = wrong_size; });
    unsupported(checks, "non_AIJ", in, "A", [&](auto& x) { x.A = dense; });
    auto singleton = in;
    singleton.column_id[10] = 4;
    singleton.column_id[11] = 5;
    singleton.x[10] = 4;
    singleton.x[11] = 5;
    auto h = build_colgmg_highar(singleton);
    checks.test("singleton_rank3_count", h.n_rank3_aggregates, 2, h.n_rank3_aggregates == 2);
    checks.test("singleton_coarse_dimension", h.coarse_n, 32, h.coarse_n == 32);
    unsupported(checks, "rank3_support", singleton, "column_id", [](auto& x) {
        x.essential_dofs = {0, 1, 2, 30, 31, 32};
    });
}

struct ChildResult {
    int code = 0;
    std::string output;
};
ChildResult invoke(const fs::path& executable, const std::vector<std::string>& args) {
    int descriptors[2];
    require(pipe(descriptors) == 0, "CLI oracle: pipe failed");
    posix_spawn_file_actions_t actions;
    require(posix_spawn_file_actions_init(&actions) == 0, "CLI oracle: spawn actions failed");
    posix_spawn_file_actions_adddup2(&actions, descriptors[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, descriptors[1], STDERR_FILENO);
    posix_spawn_file_actions_addclose(&actions, descriptors[0]);
    posix_spawn_file_actions_addclose(&actions, descriptors[1]);
    std::vector<std::string> words{executable.string()};
    words.insert(words.end(), args.begin(), args.end());
    std::vector<char*> argv;
    for (auto& word : words)
        argv.push_back(word.data());
    argv.push_back(nullptr);
    pid_t pid = 0;
    const int error = posix_spawn(&pid, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(descriptors[1]);
    require(error == 0, "CLI oracle: posix_spawn failed");
    ChildResult result;
    std::array<char, 4096> buffer{};
    ssize_t count = 0;
    while ((count = read(descriptors[0], buffer.data(), buffer.size())) > 0)
        result.output.append(buffer.data(), static_cast<std::size_t>(count));
    close(descriptors[0]);
    int status = 0;
    require(waitpid(pid, &status, 0) == pid, "CLI oracle: waitpid failed");
    result.code = WIFEXITED(status) ? WEXITSTATUS(status) : 128;
    return result;
}
std::set<fs::path> json_files(const fs::path& dir) {
    std::set<fs::path> result;
    for (const auto& entry : fs::directory_iterator(dir))
        if (entry.is_regular_file() && entry.path().extension() == ".json")
            result.insert(entry.path().filename());
    return result;
}
void check_cli(const fs::path& executable, Checks& checks) {
    const auto before = json_files(fs::current_path());
    const std::vector<std::vector<std::string>> invalid{{},
                                                        {"AR-scan"},
                                                        {"Rbm"},
                                                        {"rap_spd"},
                                                        {"unknown"},
                                                        {"ar-scan"},
                                                        {"ar-scan", "--out"},
                                                        {"ar-scan", "--out", "unused", "extra"},
                                                        {"maps", "extra"},
                                                        {"rbm", "extra"},
                                                        {"rap-spd", "extra"},
                                                        {"analytic", "extra"},
                                                        {"ar-scan", "--OUT", "unused"}};
    for (std::size_t i = 0; i < invalid.size(); ++i) {
        const auto child = invoke(executable, invalid[i]);
        checks.test("CLI_invalid_" + std::to_string(i), child.code, 2, child.code == 2);
        checks.yes("CLI_error_text_" + std::to_string(i),
                   child.output.find("ERROR ") != std::string::npos);
    }
    const auto blocker = fs::current_path() / "colgmg-highar-output-blocker.tmp";
    {
        std::ofstream file(blocker);
        file << "file blocks directory creation\n";
    }
    const auto child = invoke(executable, {"ar-scan", "--out", blocker.string()});
    fs::remove(blocker);
    checks.test("CLI_output_failure", child.code, 5, child.code == 5);
    checks.yes("CLI_output_error_text", child.output.find("ERROR ") != std::string::npos);
    checks.yes("CLI_invalid_no_JSON", json_files(fs::current_path()) == before);
}

void maps(Checks& checks, const fs::path& executable) {
    static_assert(!std::is_copy_constructible_v<ColgmgHighArHierarchy>);
    static_assert(!std::is_copy_assignable_v<ColgmgHighArHierarchy>);
    static_assert(std::is_nothrow_move_constructible_v<ColgmgHighArHierarchy>);
    static_assert(std::is_nothrow_move_assignable_v<ColgmgHighArHierarchy>);
    Case spec;
    spec.nx = 4;
    spec.ny = 2;
    spec.nlayers = 2;
    spec.kz = 1;
    auto f = make_fixture(spec);
    // Literal oracle: rows are (j,i) in lexicographic order, entries bottom-to-top.
    constexpr std::array<std::array<int, 5>, 45> expected{
        {{0, 0, 0, 0, 0},      {1, 1, 1, 1, 1},      {2, 2, 2, 2, 2},      {3, 3, 3, 3, 3},
         {4, 4, 4, 4, 4},      {5, 5, 5, 5, 5},      {6, 6, 6, 6, 6},      {7, 7, 7, 7, 7},
         {8, 8, 8, 8, 8},      {9, 9, 9, 9, 9},      {10, 10, 10, 10, 10}, {11, 11, 11, 11, 11},
         {12, 12, 12, 12, 12}, {13, 13, 13, 13, 13}, {14, 14, 14, 14, 14}, {15, 15, 15, 15, 15},
         {16, 16, 16, 16, 16}, {17, 17, 17, 17, 17}, {18, 18, 18, 18, 18}, {19, 19, 19, 19, 19},
         {20, 20, 20, 20, 20}, {21, 21, 21, 21, 21}, {22, 22, 22, 22, 22}, {23, 23, 23, 23, 23},
         {24, 24, 24, 24, 24}, {25, 25, 25, 25, 25}, {26, 26, 26, 26, 26}, {27, 27, 27, 27, 27},
         {28, 28, 28, 28, 28}, {29, 29, 29, 29, 29}, {30, 30, 30, 30, 30}, {31, 31, 31, 31, 31},
         {32, 32, 32, 32, 32}, {33, 33, 33, 33, 33}, {34, 34, 34, 34, 34}, {35, 35, 35, 35, 35},
         {36, 36, 36, 36, 36}, {37, 37, 37, 37, 37}, {38, 38, 38, 38, 38}, {39, 39, 39, 39, 39},
         {40, 40, 40, 40, 40}, {41, 41, 41, 41, 41}, {42, 42, 42, 42, 42}, {43, 43, 43, 43, 43},
         {44, 44, 44, 44, 44}}};
    std::array<std::array<int, 5>, 45> actual;
    for (auto& column : actual)
        column.fill(-1);
    std::array<std::array<bool, 5>, 45> seen{};
    for (std::size_t node = 0; node < f.input.x.size(); ++node) {
        const auto i = static_cast<std::size_t>(std::lround(f.input.x[node] * 8));
        const auto j = static_cast<std::size_t>(std::lround(f.input.y[node] * 4 / 0.75));
        const auto k = static_cast<std::size_t>(std::lround(f.input.z[node] * 4 / f.thickness));
        require(i < 9 && j < 5 && k < 5, "fixture: Q2 coordinate out of range");
        require(!seen[9 * j + i][k], "fixture: duplicate Q2 coordinate");
        seen[9 * j + i][k] = true;
        actual[9 * j + i][k] = f.input.column_id[node];
    }
    checks.yes("literal_45_by_5_mapping", actual == expected);
    checks.test("Q2_nodes", f.input.x.size(), 225, f.input.x.size() == 225);
    auto h = build_colgmg_highar(f.input);
    checks.test("aggregates", h.n_aggregates, 45, h.n_aggregates == 45);
    checks.test("coarse_n", h.coarse_n, 231, h.coarse_n == 231);
    checks.test("rank3_aggregates", h.n_rank3_aggregates, 0, h.n_rank3_aggregates == 0);
    checks.yes("maps_P_exists", h.P != nullptr);
    check_invalid_inputs(checks);
    check_packed_smoother(checks);
    check_restarts(checks);
    check_cli(executable, checks);
}

double relative_infinity(Vec solution, const std::vector<double>& reference) {
    const PetscScalar* data = nullptr;
    petsc(VecGetArrayRead(solution, &data));
    double error = 0, norm = 0;
    for (std::size_t i = 0; i < reference.size(); ++i) {
        error = std::max(error, std::abs(PetscRealPart(data[i]) - reference[i]));
        norm = std::max(norm, std::abs(reference[i]));
    }
    petsc(VecRestoreArrayRead(solution, &data));
    require(norm > 0, "reference displacement has zero norm");
    return error / norm;
}

void analytic(Checks& checks) {
    auto f = make_fixture(Case{});
    Solver ksp;
    petsc(KSPCreate(PETSC_COMM_SELF, ksp.put()));
    const auto record = solve_colgmg_highar(ksp, f.b, f.x, f.input);
    checks.yes("S_converged", record.converged);
    checks.yes("S_positive_reason", record.ksp_reason > 0);
    checks.yes("S_iteration_budget", record.iterations > 0 && record.iterations <= 1000);
    const double residual = true_relative(f.matrix, f.b, f.x);
    checks.upper("S_true_relative_residual", residual, 1e-12);
    checks.upper("S_reported_true_residual", std::abs(record.true_rel_residual - residual), 1e-14);
    checks.upper("S_R1_all_nodes_components", relative_infinity(f.x, f.exact), 1e-6);
    Solver lu;
    Vector reference;
    petsc(KSPCreate(PETSC_COMM_SELF, lu.put()));
    petsc(VecDuplicate(f.x, reference.put()));
    configure_direct(lu, f.matrix);
    petsc(KSPSolve(lu, f.b, reference));
    checks.upper("independent_LU_analytic_fixture", relative_infinity(reference, f.exact), 1e-6);
    checks.upper("independent_LU_residual", true_relative(f.matrix, f.b, reference), 1e-10);
    const PetscScalar* data = nullptr;
    petsc(VecGetArrayRead(reference, &data));
    std::vector<double> ref(f.exact.size());
    for (std::size_t i = 0; i < ref.size(); ++i)
        ref[i] = PetscRealPart(data[i]);
    petsc(VecRestoreArrayRead(reference, &data));
    checks.upper("S_R2_same_matrix_unshifted_LU", relative_infinity(f.x, ref), 1e-6);
    double essential_error = 0;
    for (PetscInt dof : f.input.essential_dofs)
        essential_error =
            std::max(essential_error, std::abs(f.exact[static_cast<std::size_t>(dof)]));
    checks.upper("analytic_reference_homogeneous_constraints", essential_error, 1e-18);
}

double peak_rss() {
    rusage usage{};
    require(getrusage(RUSAGE_SELF, &usage) == 0, "getrusage failed");
#if defined(__APPLE__)
    return static_cast<double>(usage.ru_maxrss) / (1024 * 1024);
#else
    return static_cast<double>(usage.ru_maxrss) / 1024;
#endif
}

// Error-free TwoSum/TwoProduct accumulation for a diagnostic Dot2 residual.
// This independent diagnostic never decides convergence.
std::pair<double, double> two_sum(double a, double b) {
    const double sum = a + b, z = sum - a;
    return {sum, (a - (sum - z)) + (b - z)};
}
double dot2_residual(Mat a, Vec b, Vec x) {
    const PetscScalar* rhs = nullptr;
    const PetscScalar* solution = nullptr;
    petsc(VecGetArrayRead(b, &rhs));
    petsc(VecGetArrayRead(x, &solution));
    PetscInt n = 0;
    petsc(VecGetSize(b, &n));
    double rn = 0, bn = 0;
    for (PetscInt row = 0; row < n; ++row) {
        PetscInt count = 0;
        const PetscInt* columns = nullptr;
        const PetscScalar* values = nullptr;
        petsc(MatGetRow(a, row, &count, &columns, &values));
        double sum = 0, correction = 0;
        for (PetscInt j = 0; j < count; ++j) {
            const double v = PetscRealPart(values[j]), u = PetscRealPart(solution[columns[j]]);
            const double product = v * u;
            const auto [next, error] = two_sum(sum, product);
            correction += error + std::fma(v, u, -product);
            sum = next;
        }
        petsc(MatRestoreRow(a, row, &count, &columns, &values));
        const auto [difference, error] = two_sum(PetscRealPart(rhs[row]), -sum);
        rn = std::hypot(rn, difference + (error - correction));
        bn = std::hypot(bn, PetscRealPart(rhs[row]));
    }
    petsc(VecRestoreArrayRead(b, &rhs));
    petsc(VecRestoreArrayRead(x, &solution));
    return bn > 0 ? rn / bn : std::numeric_limits<double>::infinity();
}

void check_metrics(const Fixture& f, const ColgmgHighArRecord& record, Checks& checks) {
    const double actual = true_relative(f.matrix, f.b, f.x);
    checks.upper("record_true_residual", std::abs(actual - record.true_rel_residual), 1e-14);
    const bool accepted = record.ksp_reason > 0 && actual <= 1e-12 && record.iterations <= 1000;
    checks.yes("record_acceptance_equivalence", record.converged == accepted);
    for (auto [name, value] : std::vector<std::pair<std::string, double>>{
             {"setup_seconds", record.setup_seconds},
             {"solve_seconds", record.solve_seconds},
             {"wu_seconds", record.wu_seconds},
             {"flops_solve", record.flops_solve},
             {"peak_rss_mib", record.peak_rss_mib},
             {"coarse_factor_nnz", record.coarse_factor_nnz},
             {"coarse_factor_seconds", record.coarse_factor_seconds}})
        checks.yes("positive_finite_" + name, std::isfinite(value) && value > 0);
    checks.yes("coarse_factor_in_setup", record.setup_seconds >= record.coarse_factor_seconds);
    checks.yes("record_restart_limit", record.restarts >= 0 && record.restarts <= 3);
    checks.yes("record_iteration_limit", record.iterations >= 0 && record.iterations <= 1000);
    MatInfo info{};
    petsc(MatGetInfo(f.matrix, MAT_LOCAL, &info));
    PetscInt nonempty = 0, rows = 0;
    petsc(MatGetSize(f.matrix, &rows, nullptr));
    for (PetscInt i = 0; i < rows; ++i) {
        PetscInt count = 0;
        petsc(MatGetRow(f.matrix, i, &count, nullptr, nullptr));
        if (count > 0)
            ++nonempty;
        petsc(MatRestoreRow(f.matrix, i, &count, nullptr, nullptr));
    }
    const double digits =
        actual > 0 ? -std::log10(actual) : std::numeric_limits<double>::infinity();
    const double fmv = 2 * info.nz_used - static_cast<double>(nonempty);
    const bool valid = digits > 0 && std::isfinite(digits) && fmv > 0 && record.wu_seconds > 0;
    checks.yes("metric_denominators", valid);
    if (valid) {
        const double esolve = record.solve_seconds / (record.wu_seconds * digits);
        const double ecount = record.flops_solve / (fmv * digits);
        checks.upper("E_solve_formula",
                     std::abs(record.wu_per_digit - esolve),
                     1e-12 * std::max(1.0, std::abs(esolve)));
        checks.upper("E_count_formula",
                     std::abs(record.e_count - ecount),
                     1e-12 * std::max(1.0, std::abs(ecount)));
    }
    Vector residual;
    petsc(VecDuplicate(f.b, residual.put()));
    petsc(MatMult(f.matrix, f.x, residual));
    petsc(VecAYPX(residual, -1, f.b));
    PetscReal an = 0, xn = 0, bn = 0, rn = 0;
    petsc(MatNorm(f.matrix, NORM_INFINITY, &an));
    petsc(VecNorm(f.x, NORM_INFINITY, &xn));
    petsc(VecNorm(f.b, NORM_INFINITY, &bn));
    petsc(VecNorm(residual, NORM_INFINITY, &rn));
    const double denominator = an * xn + bn;
    if (denominator > 0 && bn > 0) {
        checks.upper("omega_inf_formula", std::abs(record.omega_inf - rn / denominator), 1e-15);
        const double floor = std::ldexp(1.0, -53) * an * xn / bn;
        checks.upper("floor_theory_formula",
                     std::abs(record.floor_theory - floor),
                     1e-12 * std::max(floor, 1e-30));
    } else
        checks.yes("diagnostic_denominators", false);
    checks.upper("record_RSS_matches_process", std::abs(record.peak_rss_mib - peak_rss()), 32);
}

void check_factor_statistics(KSP ksp,
                             const ColgmgHighArHierarchy& hierarchy,
                             const ColgmgHighArRecord& record,
                             Checks& checks) {
    if (!hierarchy.A_c)
        return;
    MatInfo coarse_info{};
    petsc(MatGetInfo(hierarchy.A_c, MAT_LOCAL, &coarse_info));
    checks.upper("record_coarse_nnz", std::abs(record.coarse_nnz - coarse_info.nz_used), 0.5);
    PC pc = nullptr;
    PCType type = nullptr;
    petsc(KSPGetPC(ksp, &pc));
    petsc(PCGetType(pc, &type));
    if (!checks.yes("solve_installs_PCMG", type && std::strcmp(type, PCMG) == 0))
        return;
    KSP coarse = nullptr;
    petsc(PCMGGetCoarseSolve(pc, &coarse));
    petsc(KSPGetPC(coarse, &pc));
    Mat factor = nullptr;
    petsc(PCFactorGetMatrix(pc, &factor));
    MatInfo factor_info{};
    petsc(MatGetInfo(factor, MAT_LOCAL, &factor_info));
    checks.upper(
        "record_factor_nnz", std::abs(record.coarse_factor_nnz - factor_info.nz_used), 0.5);
}

constexpr const char* next_steps =
    "1. 粗层过大（实板面内列数多、粗 LU "
    "填充/内存不够）：粗层再嵌套一层面内聚合，或把本卡整柱粗层作为 #362 "
    "四层的中间层（研究推断：整柱粗层是 2D "
    "板问题，再粗化需用光滑聚合以避免面内闭锁，Vaněk–Mandel–Brezina 1996）。\n"
    "2. 柱内层数不均（cut cell / die 叠层）：整柱聚合仍按「同一竖线」定义，单结点竖线秩 "
    "3；若步数退化，改按强耦合做每柱代数聚合（Gee–Hu–Tuminaro 2009）。\n";

struct OutputError : std::runtime_error {
    using std::runtime_error::runtime_error;
};
int combine_exit(int a, int b) {
    return a == 0 ? b : b == 0 ? a : std::min(a, b);
}

std::string number(double value) {
    if (!std::isfinite(value))
        return "null";
    std::ostringstream stream;
    stream << std::setprecision(17) << value;
    return stream.str();
}
std::string json_string(const std::string& value) {
    std::string result = "\"";
    for (const char c : value) {
        if (c == '\\' || c == '"')
            result += '\\';
        if (c == '\n')
            result += "\\n";
        else if (c == '\r')
            result += "\\r";
        else if (c == '\t')
            result += "\\t";
        else
            result += c;
    }
    return result + '"';
}
std::string boolean(bool value) {
    return value ? "true" : "false";
}
void write_text(const fs::path& path, const std::string& text) {
    std::ofstream file(path);
    if (!file || !(file << text) || !file.flush())
        throw OutputError("cannot write " + path.filename().string());
}

struct Outcome {
    Case spec;
    ColgmgHighArRecord record;
    PetscInt ndof = 0;
    double fine_nnz = 0, rbm_relative = std::numeric_limits<double>::infinity();
    double dot2 = std::numeric_limits<double>::infinity();
    bool correct = false, a1 = false, b = false, c = false, ccount = false;
    std::string error;
};
const std::set<std::string> json_keys{"group",
                                      "nx",
                                      "ny",
                                      "nlayers",
                                      "kz",
                                      "ar",
                                      "e_ratio",
                                      "n_dof",
                                      "fine_nnz",
                                      "iterations",
                                      "restarts",
                                      "converged",
                                      "ksp_reason",
                                      "true_rel_residual",
                                      "omega_inf",
                                      "floor_theory",
                                      "setup_seconds",
                                      "solve_seconds",
                                      "wu_seconds",
                                      "wu_per_digit",
                                      "e_count",
                                      "peak_rss_mib",
                                      "coarse_n",
                                      "coarse_nnz",
                                      "coarse_factor_nnz",
                                      "coarse_factor_seconds",
                                      "rbm_max_rel_res",
                                      "correct",
                                      "gate_a1",
                                      "gate_b",
                                      "gate_c",
                                      "gate_c_count",
                                      "error"};

std::map<std::string, std::string> json_object(const Outcome& o) {
    const auto& s = o.spec;
    const auto& r = o.record;
    return {{"group", json_string(s.group)},
            {"nx", number(s.nx)},
            {"ny", number(s.ny)},
            {"nlayers", number(s.nlayers)},
            {"kz", number(s.kz)},
            {"ar", number(s.ar)},
            {"e_ratio", number(s.e_ratio)},
            {"n_dof", number(static_cast<double>(o.ndof))},
            {"fine_nnz", number(o.fine_nnz)},
            {"iterations", number(static_cast<double>(r.iterations))},
            {"restarts", number(static_cast<double>(r.restarts))},
            {"converged", boolean(r.converged)},
            {"ksp_reason", number(r.ksp_reason)},
            {"true_rel_residual", number(r.true_rel_residual)},
            {"omega_inf", number(r.omega_inf)},
            {"floor_theory", number(r.floor_theory)},
            {"setup_seconds", number(r.setup_seconds)},
            {"solve_seconds", number(r.solve_seconds)},
            {"wu_seconds", number(r.wu_seconds)},
            {"wu_per_digit", number(r.wu_per_digit)},
            {"e_count", number(r.e_count)},
            {"peak_rss_mib", number(r.peak_rss_mib)},
            {"coarse_n", number(static_cast<double>(r.coarse_n))},
            {"coarse_nnz", number(static_cast<double>(r.coarse_nnz))},
            {"coarse_factor_nnz", number(r.coarse_factor_nnz)},
            {"coarse_factor_seconds", number(r.coarse_factor_seconds)},
            {"rbm_max_rel_res", number(o.rbm_relative)},
            {"correct", boolean(o.correct)},
            {"gate_a1", boolean(o.a1)},
            {"gate_b", boolean(o.b)},
            {"gate_c", boolean(o.c)},
            {"gate_c_count", boolean(o.ccount)},
            {"error", o.error.empty() ? "null" : json_string(o.error)}};
}
void write_json(const fs::path& directory, const Outcome& o, Checks& checks) {
    const auto object = json_object(o);
    std::set<std::string> keys;
    std::ostringstream text;
    text << "{\n";
    for (auto it = object.begin(); it != object.end(); ++it) {
        keys.insert(it->first);
        text << "  " << json_string(it->first) << ": " << it->second
             << (std::next(it) == object.end() ? "\n" : ",\n");
    }
    text << "}\n";
    checks.yes(o.spec.name + "_exact_JSON_keys", keys == json_keys);
    const auto path = directory / (o.spec.name + ".json");
    write_text(path, text.str());
    std::ifstream readback(path);
    const std::string contents((std::istreambuf_iterator<char>(readback)),
                               std::istreambuf_iterator<char>());
    checks.yes(o.spec.name + "_JSON_readback", contents == text.str());
}

std::vector<Case> scan_cases() {
    return {{"A-ar3.3-e1", "A", 20, 12, 3, 2, 3.3, 1, false},
            {"A-ar33-e1", "A", 20, 12, 3, 2, 33, 1, false},
            {"A-ar167-e1", "A", 20, 12, 3, 2, 167, 1, false},
            {"A-ar33-e47000", "A", 20, 12, 3, 2, 33, 47000, false},
            {"H-ar33-40x24", "H", 40, 24, 3, 2, 33, 1, false},
            {"L-20x12", "L", 20, 12, 17, 1, 93, 46.8, true},
            {"L-40x24", "L", 40, 24, 17, 1, 93, 46.8, true}};
}

void prepare_output(const fs::path& directory) {
    try {
        fs::create_directories(directory);
        for (const auto& entry : fs::directory_iterator(directory))
            if (entry.is_regular_file() &&
                (entry.path().extension() == ".json" || entry.path().filename() == "report.md"))
                fs::remove(entry.path());
    } catch (const fs::filesystem_error& error) {
        throw OutputError(std::string("cannot prepare output directory: ") +
                          error.code().message());
    }
}

void check_output_contract(Checks& checks) {
    struct TemporaryDirectory {
        fs::path path;
        ~TemporaryDirectory() {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    };
    auto pattern = (fs::temp_directory_path() / "chipcae-colgmg-output-XXXXXX").string();
    require(mkdtemp(pattern.data()) != nullptr, "output oracle: mkdtemp failed");
    TemporaryDirectory temporary{pattern};
    const auto& directory = temporary.path;
    write_text(directory / "stale.json", "{}\n");
    write_text(directory / "report.md", "stale report\n");
    write_text(directory / "keep.txt", "preserve unrelated files\n");
    fs::create_directory(directory / "nested");
    write_text(directory / "nested" / "keep.json", "{}\n");
    prepare_output(directory);
    checks.yes("output_removes_prior_JSON_report",
               json_files(directory).empty() && !fs::exists(directory / "report.md"));
    checks.yes("output_preserves_unrelated_files",
               fs::exists(directory / "keep.txt") &&
                   fs::exists(directory / "nested" / "keep.json"));
    Outcome error_record;
    error_record.spec = scan_cases().front();
    error_record.error = "column_id: synthetic unsupported input";
    write_json(directory, error_record, checks);
    write_text(directory / "report.md", std::string("red\n") + next_steps);
    std::ifstream file(directory / (error_record.spec.name + ".json"));
    const std::string contents((std::istreambuf_iterator<char>(file)),
                               std::istreambuf_iterator<char>());
    checks.yes("output_preserves_error_record",
               contents.find("\"error\": " + json_string(error_record.error)) != std::string::npos);
    bool write_failed = false;
    try {
        write_text(directory, "cannot write a directory");
    } catch (const OutputError&) {
        write_failed = true;
    }
    checks.yes("output_write_failure_is_error", write_failed);
}

int ar_scan(const fs::path& directory, Checks& all) {
    prepare_output(directory);
    check_output_contract(all);
    std::vector<Outcome> outcomes;
    int result = 0;
    // Literal truth table for mixed exit categories, independent of combine_exit.
    constexpr std::array<int, 6> codes{0, 2, 3, 4, 5, 6};
    constexpr int expected_exit[6][6] = {{0, 2, 3, 4, 5, 6},
                                         {2, 2, 2, 2, 2, 2},
                                         {3, 2, 3, 3, 3, 3},
                                         {4, 2, 3, 4, 4, 4},
                                         {5, 2, 3, 4, 5, 5},
                                         {6, 2, 3, 4, 5, 6}};
    bool precedence = true;
    for (std::size_t i = 0; i < codes.size(); ++i)
        for (std::size_t j = 0; j < codes.size(); ++j)
            precedence &= combine_exit(codes[i], codes[j]) == expected_exit[i][j];
    all.yes("exit_precedence_2_3_4_5_6", precedence);
    for (const auto& spec : scan_cases()) {
        Outcome outcome;
        outcome.spec = spec;
        Checks checks;
        try {
            require(peak_rss() < 4096, "4096 MiB safety ceiling reached");
            auto f = make_fixture(spec);
            require(peak_rss() < 4096, "4096 MiB safety ceiling reached after assembly");
            petsc(MatGetSize(f.matrix, &outcome.ndof, nullptr));
            MatInfo info{};
            petsc(MatGetInfo(f.matrix, MAT_LOCAL, &info));
            outcome.fine_nnz = info.nz_used;
            // Solve first: WU measurement inside the component must immediately
            // follow its solve; independent correctness work happens afterward.
            Solver ksp;
            petsc(KSPCreate(PETSC_COMM_SELF, ksp.put()));
            outcome.record = solve_colgmg_highar(ksp, f.b, f.x, f.input);
            require(peak_rss() < 4096, "4096 MiB safety ceiling reached after solve");
            check_metrics(f, outcome.record, checks);
            auto hierarchy = build_colgmg_highar(f.input);
            Checks correctness;
            const auto projection = check_projection(f.input, hierarchy, correctness, false);
            outcome.rbm_relative = projection.max_relative;
            const bool spd = check_spd(hierarchy, correctness);
            check_rap(f.input, hierarchy, correctness);
            outcome.correct = projection.correct && spd && correctness.passed;
            check_factor_statistics(ksp, hierarchy, outcome.record, checks);
            const double residual = true_relative(f.matrix, f.b, f.x);
            outcome.a1 = outcome.record.converged && outcome.record.ksp_reason > 0 &&
                         residual <= 1e-12 && outcome.record.iterations <= 1000;
            outcome.b = std::isfinite(outcome.record.peak_rss_mib) &&
                        outcome.record.peak_rss_mib > 0 && outcome.record.peak_rss_mib <= 15360;
            outcome.c = std::isfinite(outcome.record.wu_per_digit) &&
                        outcome.record.wu_per_digit > 0 && outcome.record.wu_per_digit <= 15;
            outcome.ccount = std::isfinite(outcome.record.e_count) && outcome.record.e_count > 0 &&
                             outcome.record.e_count <= 15;
            const PetscInt expected_coarse = 5 * (2 * spec.nx + 1) * (2 * spec.ny + 1) + 6;
            checks.test("scan_coarse_n",
                        outcome.record.coarse_n,
                        expected_coarse,
                        outcome.record.coarse_n == expected_coarse);
            outcome.dot2 = dot2_residual(f.matrix, f.b, f.x);
            std::cerr << "Dot2 " << spec.name << ' ' << outcome.dot2 << '\n';
            require(peak_rss() < 4096, "4096 MiB safety ceiling reached during checks");
        } catch (const std::exception& error) {
            outcome.error = error.what();
            std::cerr << "ERROR " << outcome.error << '\n';
            result = combine_exit(result, 3);
        }
        checks.yes(spec.name + "_correct", outcome.correct);
        checks.yes(spec.name + "_converged", outcome.record.converged);
        checks.yes(spec.name + "_gate_a1", outcome.a1);
        checks.yes(spec.name + "_gate_b", outcome.b);
        checks.yes(spec.name + "_gate_c", outcome.c);
        checks.yes(spec.name + "_gate_c_count", outcome.ccount);
        if (!outcome.correct)
            result = combine_exit(result, 4);
        else if (!checks.passed)
            result = combine_exit(result, 6);
        try {
            write_json(directory, outcome, all);
        } catch (const OutputError& error) {
            std::cerr << "ERROR " << error.what() << '\n';
            result = combine_exit(result, 5);
        }
        outcomes.push_back(std::move(outcome));
        // Preserve the required error JSON before honoring a hard stop.
        if (!outcomes.back().error.empty())
            break;
    }
    std::ostringstream report;
    report
        << "# High-AR acceptance — 实测\n\n"
        << "Synthetic temperature: alpha=1e-5, theta0=10, g=1 K/model-length.\n"
        << "L ar=max(dx/dz_element); e_ratio=max(E)/min(E).\n"
        << "RSS is the cumulative process peak; gate_b uses 15360 MiB.\n\n"
        << "|case|N|restarts|residual|E_solve|E_count|RSS MiB|correct|a1|b|c|c_count|Dot2|error|\n"
        << "|---|---:|---:|---:|---:|---:|---:|---|---|---|---|---|---:|---|\n";
    for (const auto& o : outcomes) {
        const auto& r = o.record;
        report << '|' << o.spec.name << '|' << r.iterations << '|' << r.restarts << '|'
               << number(r.true_rel_residual) << '|' << number(r.wu_per_digit) << '|'
               << number(r.e_count) << '|' << number(r.peak_rss_mib) << '|' << boolean(o.correct)
               << '|' << boolean(o.a1) << '|' << boolean(o.b) << '|' << boolean(o.c) << '|'
               << boolean(o.ccount) << '|' << number(o.dot2) << '|' << o.error << "|\n";
    }
    const bool complete = outcomes.size() == 7;
    const bool memory_passed =
        complete &&
        std::all_of(outcomes.begin(), outcomes.end(), [](const Outcome& o) { return o.b; });
    report << "\ngate_b: "
           << (memory_passed ? "过（本卡规模恒过；实板内存门以 K1/E8 为准）" : "FAIL") << "\n\n"
           << "|case|omega_inf|floor_theory|setup_seconds|solve_seconds|wu_seconds|flops_solve|"
              "coarse_n|coarse_nnz|coarse_factor_nnz|coarse_factor_seconds|\n"
           << "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|\n";
    for (const auto& o : outcomes) {
        const auto& r = o.record;
        report << '|' << o.spec.name << '|' << number(r.omega_inf) << '|' << number(r.floor_theory)
               << '|' << number(r.setup_seconds) << '|' << number(r.solve_seconds) << '|'
               << number(r.wu_seconds) << '|' << number(r.flops_solve) << '|' << r.coarse_n << '|'
               << r.coarse_nnz << '|' << number(r.coarse_factor_nnz) << '|'
               << number(r.coarse_factor_seconds) << "|\n";
    }
    all.test("scan_case_count", outcomes.size(), 7, complete);
    const auto iterations = [&](std::size_t i) {
        return static_cast<double>(outcomes.at(i).record.iterations);
    };
    const bool valid_counts =
        complete && std::all_of(outcomes.begin(), outcomes.end(), [](const Outcome& o) {
            return o.record.iterations > 0 && o.a1;
        });
    Checks cross_case_gates;
    const auto gate = [&](const std::string& name, double measured, double limit, bool valid) {
        const bool passed = valid && std::isfinite(measured) && measured <= limit;
        cross_case_gates.test(name, measured, limit, passed);
        report << "\n"
               << name << " " << number(measured) << " <= " << number(limit) << ' '
               << (passed ? "PASS" : "FAIL") << '\n';
        if (!passed)
            result = combine_exit(result, 6);
    };
    const double inf = std::numeric_limits<double>::infinity();
    gate("gate_a2_AR33", valid_counts ? iterations(1) / iterations(0) : inf, 1.5, valid_counts);
    gate("gate_a2_AR167", valid_counts ? iterations(2) / iterations(0) : inf, 1.5, valid_counts);
    const bool a2 = valid_counts && iterations(1) <= 1.5 * iterations(0) &&
                    iterations(2) <= 1.5 * iterations(0);
    report << "\ngate_a2 " << boolean(a2) << '\n';
    gate("gate_a3", valid_counts ? iterations(3) / iterations(1) : inf, 1.5, valid_counts);
    gate("gate_a4_h",
         complete ? iterations(4) : inf,
         complete ? std::ceil(1.3 * iterations(1)) : 0,
         valid_counts);
    gate("gate_a4_l",
         complete ? iterations(6) : inf,
         complete ? std::ceil(1.3 * iterations(5)) : 0,
         valid_counts);
    const std::set<fs::path> expected{"A-ar3.3-e1.json",
                                      "A-ar33-e1.json",
                                      "A-ar167-e1.json",
                                      "A-ar33-e47000.json",
                                      "H-ar33-40x24.json",
                                      "L-20x12.json",
                                      "L-40x24.json"};
    all.yes("scan_exact_filenames", json_files(directory) == expected);
    if (!all.passed)
        result = combine_exit(result, 4);
    if (result != 0)
        report << "\n### 报红时下一步（本卡不实现）\n" << next_steps;
    try {
        write_text(directory / "report.md", report.str());
    } catch (const OutputError& error) {
        std::cerr << "ERROR " << error.what() << '\n';
        result = combine_exit(result, 5);
    }
    return result;
}

} // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "";
    const bool scan = mode == "ar-scan";
    const bool simple = mode == "maps" || mode == "rbm" || mode == "rap-spd" || mode == "analytic";
    if ((!simple && !scan) || (simple && argc != 2) ||
        (scan && (argc != 4 || std::string(argv[2]) != "--out" || std::string(argv[3]).empty()))) {
        std::cerr << "ERROR usage: maps|rbm|rap-spd|analytic|ar-scan --out <dir>\n";
        return 2;
    }
    // Fail directory errors before MPI startup, and classify them as output errors.
    if (scan) {
        try {
            prepare_output(argv[3]);
        } catch (const OutputError& error) {
            std::cerr << "ERROR " << error.what() << '\n';
            return 5;
        }
    }
    const fs::path executable = fs::absolute(argv[0]);
    const auto before = scan ? std::set<fs::path>{} : json_files(fs::current_path());
    if (PetscInitialize(nullptr, nullptr, nullptr, nullptr))
        return 3;
    PetscPushErrorHandler(PetscReturnErrorHandler, nullptr);
    int result = 0;
    try {
        chipcae::solve::detail::KokkosSession kokkos;
        Checks checks;
        if (mode == "maps")
            maps(checks, executable);
        else if (mode == "analytic")
            analytic(checks);
        else if (mode == "rbm" || mode == "rap-spd") {
            auto fixture = make_fixture(Case{});
            auto hierarchy = build_colgmg_highar(fixture.input);
            if (mode == "rbm")
                check_projection(fixture.input, hierarchy, checks, true);
            else {
                check_spd(hierarchy, checks);
                check_rap(fixture.input, hierarchy, checks);
            }
        } else
            result = ar_scan(argv[3], checks);
        if (!scan)
            checks.yes("non_scan_no_JSON", json_files(fs::current_path()) == before);
        if (!checks.passed)
            result = combine_exit(result, 4);
    } catch (const OutputError& error) {
        std::cerr << "ERROR " << error.what() << '\n';
        result = combine_exit(result, 5);
    } catch (const std::exception& error) {
        std::cerr << "ERROR " << error.what() << '\n';
        result = combine_exit(result, 3);
    }
    PetscPopErrorHandler();
    if (PetscFinalize())
        result = combine_exit(result, 3);
    return result;
}
