#include "../../apps/chipcae-solve/src/kokkos_session.hpp"
#include "colgmg_highar_wire.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace chipcae::solve;
constexpr double alpha = 1e-5, theta0 = 10.0, temperature_gradient = 1.0;

// Fixture assembly adapted from solvers/fem/tests/colgmg_highar.cpp:133-349.
// Keep its independently integrated thermal load, patterned moduli and rigid adjustment.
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
    std::string name;
    int nx, ny, nlayers, kz;
    double lx, ly, dz;
    bool laminate = false;
};
const Case t_ha{"T-HA", 4, 4, 3, 1, 1, 1, 0.005};
const Case t_lo{"T-LO", 4, 4, 3, 1, 1, 1, 0.02};
const Case t_thick{"T-THICK", 4, 4, 3, 3, 1, 1, 0.005};
const Case t_33{"T-33", 4, 4, 3, 1, 2.0625, 2.0625, 1.0 / 64};
const Case l_16{"L-16", 16, 16, 17, 1, 1, 0.6, 0, true};
const Case l_32{"L-32", 32, 32, 17, 1, 1, 0.6, 0, true};

std::vector<double> interfaces_for(const Case& spec) {
    std::vector<double> interfaces(static_cast<std::size_t>(spec.nlayers * spec.kz + 1), 0);
    for (int k = 0; k < spec.nlayers * spec.kz; ++k) {
        const double microns = (k == 0 || k == 16) ? 10 : (k % 2 == 1 ? 35 : 74.3);
        const double dz = spec.laminate ? microns * 1e-6 * (spec.lx / spec.nx) / 0.93e-3 : spec.dz;
        interfaces[static_cast<std::size_t>(k + 1)] = interfaces[static_cast<std::size_t>(k)] + dz;
    }
    return interfaces;
}
std::unique_ptr<mfem::Mesh> mesh_for(const Case& spec) {
    const int nz = spec.nlayers * spec.kz;
    auto mesh = std::make_unique<mfem::Mesh>(mfem::Mesh::MakeCartesian3D(spec.nx,
                                                                         spec.ny,
                                                                         nz,
                                                                         mfem::Element::HEXAHEDRON,
                                                                         spec.lx,
                                                                         spec.ly,
                                                                         static_cast<double>(nz)));
    const auto interfaces = interfaces_for(spec);
    for (int v = 0; v < mesh->GetNV(); ++v) {
        double* p = mesh->GetVertex(v);
        p[2] = interfaces.at(static_cast<std::size_t>(std::lround(p[2])));
    }
    return mesh;
}
std::vector<int> layers_for(mfem::Mesh& mesh, const Case& spec) {
    const auto interfaces = interfaces_for(spec);
    std::vector<int> layers(static_cast<std::size_t>(mesh.GetNE()));
    for (int e = 0; e < mesh.GetNE(); ++e) {
        mfem::Vector center(3);
        mesh.GetElementTransformation(e)->Transform(
            mfem::Geometries.GetCenter(mfem::Geometry::CUBE), center);
        const auto k = std::upper_bound(interfaces.begin(), interfaces.end(), center[2]) -
                       interfaces.begin() - 1;
        layers[static_cast<std::size_t>(e)] = static_cast<int>(k) / spec.kz;
    }
    return layers;
}

struct Fixture {
    // Declaration order keeps the FE space and matrix alive until dependent objects die.
    std::unique_ptr<mfem::Mesh> mesh;
    mfem::H1_FECollection collection{2, 3};
    mfem::FiniteElementSpace space;
    std::unique_ptr<mfem::SparseMatrix> matrix;
    mfem::Array<int> essential;
    mfem::Vector b, x;
    std::vector<double> px, py, pz, exact;
    explicit Fixture(const Case& spec)
        : mesh(mesh_for(spec)), space(mesh.get(), &collection, 3, mfem::Ordering::byVDIM) {}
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

std::unique_ptr<Fixture> make_fixture(const Case& spec) {
    auto fixture = std::make_unique<Fixture>(spec);
    auto& f = *fixture;
    auto& mesh = *f.mesh;
    auto& space = f.space;
    const auto interfaces = interfaces_for(spec);
    const double dx = spec.lx / spec.nx, ly = spec.ly;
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
        double young = 25e9;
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
    const auto n = static_cast<std::size_t>(space.GetNDofs());
    f.px.resize(n);
    f.py.resize(n);
    f.pz.resize(n);
    for (int e = 0; e < mesh.GetNE(); ++e) {
        mfem::Array<int> dofs;
        space.GetElementDofs(e, dofs);
        const auto& nodes = space.GetFE(e)->GetNodes();
        for (int j = 0; j < dofs.Size(); ++j) {
            const auto i = static_cast<std::size_t>(dofs[j]);
            mfem::Vector point(3);
            mesh.GetElementTransformation(e)->Transform(nodes.IntPoint(j), point);
            f.px[i] = point[0];
            f.py[i] = point[1];
            f.pz[i] = point[2];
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
    auto& essential = f.essential;
    for (auto [v, count] : {std::pair{anchor, 3}, std::pair{along_x, 2}, std::pair{along_y, 1}}) {
        mfem::Array<int> dofs;
        space.GetVertexVDofs(v, dofs);
        for (int c = 3 - count; c < 3; ++c)
            essential.Append(dofs[c]);
    }
    essential.Sort();
    essential.Unique();
    require(essential.Size() == 6, "fixture: 3-2-1 must constrain exactly six DOFs");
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
    // Serial conforming FormLinearSystem returns form's matrix without ownership.
    // Transfer it to the fixture instead of holding a second full CSR copy.
    f.matrix.reset(form.LoseMat());
    require(f.matrix.get() == a, "fixture: FormLinearSystem matrix ownership mismatch");
    f.b = rhs;
    f.x.SetSize(rhs.Size());
    f.x = 0.0;
    // test_fem_thermal_bow.py:47 reference_u, with H = this fixture's thickness.
    f.exact.resize(3 * n);
    for (std::size_t i = 0; i < n; ++i) {
        const double x = f.px[i], y = f.py[i], z = f.pz[i];
        f.exact[3 * i] = alpha * (theta0 + temperature_gradient * z) * x;
        f.exact[3 * i + 1] = alpha * (theta0 + temperature_gradient * z) * y;
        f.exact[3 * i + 2] = alpha * (theta0 * z + temperature_gradient * z * z / 2) -
                             alpha * temperature_gradient * (x * x + y * y) / 2;
    }
    // Determine the rigid adjustment solely from the six homogeneous constraints.
    std::vector<double> rigid(36), values(6);
    for (std::size_t j = 0; j < 6; ++j) {
        const auto dof = static_cast<std::size_t>(f.essential[static_cast<int>(j)]);
        const auto i = dof / 3;
        values[j] = -f.exact[dof];
        for (int mode = 0; mode < 6; ++mode)
            rigid[6 * j + static_cast<std::size_t>(mode)] =
                rbm(f.px[i], f.py[i], f.pz[i], mode)[dof % 3];
    }
    const auto coefficients = dense_solve(rigid, values);
    for (std::size_t i = 0; i < n; ++i)
        for (int mode = 0; mode < 6; ++mode) {
            const auto motion = rbm(f.px[i], f.py[i], f.pz[i], mode);
            for (std::size_t c = 0; c < 3; ++c)
                f.exact[3 * i + c] += coefficients[static_cast<std::size_t>(mode)] * motion[c];
        }
    return fixture;
}

struct Checks {
    int code = 0;
    void fail(int failure) {
        if (code == 0 || failure < code)
            code = failure;
    }
    void yes(const std::string& name, bool ok, int failure = 4) {
        std::cerr << "CHECK " << name << (ok ? " PASS\n" : " FAIL\n");
        if (!ok)
            fail(failure);
    }
    void upper(const std::string& name, double measured, double gate, int failure = 4) {
        std::cerr << std::setprecision(17) << "VALUE " << name << ' ' << measured << " <= " << gate
                  << '\n';
        yes(name, std::isfinite(measured) && measured <= gate, failure);
    }
    template <typename F>
    void attempt(F&& f) {
        try {
            f();
        } catch (const std::exception& e) {
            std::cerr << "ERROR " << e.what() << '\n';
            fail(3);
        }
    }
};

template <typename Exception, typename F>
void throws_with(Checks& checks, const std::string& name, const std::string& prefix, F&& f) {
    try {
        f();
        checks.yes(name + " throws", false);
    } catch (const Exception& e) {
        checks.yes(name + " message", std::string(e.what()).starts_with(prefix));
    }
}

void check_stack(Checks& checks,
                 const std::string& name,
                 const ColgmgHighArStack& stack,
                 double ar,
                 int count,
                 bool highar,
                 bool thin,
                 const std::string& kind) {
    std::cout << "实测 " << name << ": max_element_ar=" << std::setprecision(17)
              << stack.max_element_ar << " max_elems_per_layer=" << stack.max_elems_per_layer
              << " highar=" << stack.highar << " thin=" << stack.thin
              << " stack_class=" << stack.stack_class << '\n';
    checks.upper(name + " AR relative error", std::abs(stack.max_element_ar - ar) / ar, 1e-12);
    checks.yes(name + " material interval count", stack.max_elems_per_layer == count);
    checks.yes(name + " highar threshold", stack.highar == highar);
    checks.yes(name + " thin threshold", stack.thin == thin);
    checks.yes(name + " class", stack.stack_class == kind);
}

// Disconnected synthetic hexes allow independent endpoint perturbations without
// moving a shared vertex. Only interval counting is under test here.
std::unique_ptr<mfem::Mesh> interval_mesh(const std::vector<std::array<double, 2>>& intervals) {
    const int n = static_cast<int>(intervals.size());
    auto mesh = std::make_unique<mfem::Mesh>(3, 8 * n, n, 0, 3);
    for (int i = 0; i < n; ++i) {
        const double x = 2.0 * i;
        const auto& z = intervals[static_cast<std::size_t>(i)];
        const std::array<std::array<double, 3>, 8> vertices{{{x, 0, z[0]},
                                                             {x + 1, 0, z[0]},
                                                             {x + 1, 1, z[0]},
                                                             {x, 1, z[0]},
                                                             {x, 0, z[1]},
                                                             {x + 1, 0, z[1]},
                                                             {x + 1, 1, z[1]},
                                                             {x, 1, z[1]}}};
        for (const auto& p : vertices)
            mesh->AddVertex(p.data());
        std::array<int, 8> ids{};
        for (int j = 0; j < 8; ++j)
            ids[static_cast<std::size_t>(j)] = 8 * i + j;
        mesh->AddHex(ids.data());
    }
    mesh->FinalizeHexMesh(1, 0, false);
    return mesh;
}

void classify(Checks& checks) {
    struct Expected {
        Case spec;
        double ar;
        int count;
        bool highar, thin;
        std::string kind;
    };
    for (const auto& e : std::vector<Expected>{
             {t_ha, 50, 1, true, true, "highar+thin"},
             {t_lo, 12.5, 1, false, true, "thin"},
             {t_thick, 50, 3, true, false, "highar"},
             {t_33, 33, 1, true, true, "highar+thin"},
             {l_16, 93, 1, true, true, "highar+thin"},
             {{"T-OTHER", 4, 4, 3, 3, 1, 1, 0.02}, 12.5, 3, false, false, "other"},
             {{"T-TWO", 4, 4, 3, 2, 1, 1, 0.005}, 50, 2, true, true, "highar+thin"}}) {
        checks.attempt([&] {
            auto mesh = mesh_for(e.spec);
            const auto layers = layers_for(*mesh, e.spec);
            check_stack(checks,
                        e.spec.name,
                        classify_colgmg_highar_stack(*mesh, layers),
                        e.ar,
                        e.count,
                        e.highar,
                        e.thin,
                        e.kind);
        });
    }
    auto mesh = mesh_for(t_ha);
    for (int delta : {-1, 1}) {
        throws_with<std::invalid_argument>(
            checks, "layer length mismatch " + std::to_string(delta), "", [&] {
                (void)classify_colgmg_highar_stack(
                    *mesh, std::vector<int>(static_cast<std::size_t>(mesh->GetNE() + delta)));
            });
    }
    struct Intervals {
        std::string name;
        double lo, hi;
        int expected;
    };
    for (const auto& e :
         std::vector<Intervals>{{"both endpoints within tolerance", 0.5e-12, 1 + 0.5e-12, 1},
                                {"lower endpoint outside tolerance", 2e-12, 1, 2},
                                {"upper endpoint outside tolerance", 0, 1 + 2e-12, 2}}) {
        checks.attempt([&] {
            auto perturbed = interval_mesh({{0, 1}, {e.lo, e.hi}});
            const auto s = classify_colgmg_highar_stack(*perturbed, {7, 7});
            std::cout << "实测 " << e.name << ": count=" << s.max_elems_per_layer << '\n';
            checks.yes(e.name, s.max_elems_per_layer == e.expected);
        });
    }
    checks.attempt([&] {
        auto separated = interval_mesh({{0, 1}, {1, 2}});
        const auto same = classify_colgmg_highar_stack(*separated, {42, 42});
        const auto distinct = classify_colgmg_highar_stack(*separated, {42, 17});
        checks.yes("same material counts distinct z intervals", same.max_elems_per_layer == 2);
        checks.yes("different supplied materials count separately",
                   distinct.max_elems_per_layer == 1);
    });
}

void eligibility(Checks& checks) {
    struct Row {
        std::string name;
        int np;
        bool cut, pending, fixed, nc;
        double rtol;
        std::optional<std::string> expected;
    };
    const std::vector<Row> rows{
        {"all valid", 1, false, false, false, false, 1e-8, std::nullopt},
        {"E1", 2, false, false, false, false, 1e-8, "np=2"},
        {"E1 value", 4, false, false, false, false, 1e-8, "np=4"},
        {"E2 has cut", 1, true, false, false, false, 1e-8, "cut mesh"},
        {"E2 pending cut", 1, false, true, false, false, 1e-8, "cut mesh"},
        {"E3", 1, false, false, true, false, 1e-8, "constraints.fixed (requires rigid 3-2-1)"},
        {"E4", 1, false, false, false, true, 1e-8, "nonconforming mesh"},
        {"E5", 1, false, false, false, false, 1e-13, "rtol=1e-13 below 1e-12"},
        {"rtol boundary", 1, false, false, false, false, 1e-12, std::nullopt},
        {"rtol precision", 1, false, false, false, false, 1e-14, "rtol=1e-14 below 1e-12"},
        {"E1 precedes all", 2, true, true, true, true, 1e-13, "np=2"},
        {"E2 precedes E3-E5", 1, true, false, true, true, 1e-13, "cut mesh"},
        {"pending E2 precedes E3-E5", 1, false, true, true, true, 1e-13, "cut mesh"},
        {"E3 precedes E4-E5",
         1,
         false,
         false,
         true,
         true,
         1e-13,
         "constraints.fixed (requires rigid 3-2-1)"},
        {"E4 precedes E5", 1, false, false, false, true, 1e-13, "nonconforming mesh"}};
    for (const auto& row : rows) {
        checks.attempt([&] {
            const auto actual = colgmg_highar_unsupported(
                row.np, row.cut, row.pending, row.fixed, row.nc, row.rtol);
            std::cout << "实测 " << row.name << ": " << actual.value_or("eligible") << '\n';
            checks.yes(row.name + " exact first reason", actual == row.expected);
        });
    }
}

double relative_infinity(const mfem::Vector& actual, const std::vector<double>& expected) {
    require(actual.Size() == static_cast<int>(expected.size()), "oracle size mismatch");
    double error = 0, norm = 0;
    for (int i = 0; i < actual.Size(); ++i) {
        const double ref = expected[static_cast<std::size_t>(i)];
        if (!std::isfinite(actual[i]))
            return std::numeric_limits<double>::infinity();
        error = std::max(error, std::abs(actual[i] - ref));
        norm = std::max(norm, std::abs(ref));
    }
    require(norm > 0, "analytic displacement has zero norm");
    return error / norm;
}

double independent_residual(const Fixture& f, const mfem::Vector& x, bool product) {
    mfem::Vector residual(f.b.Size());
    f.matrix->Mult(x, residual);
    residual -= f.b;
    const double bn = f.b.Norml2();
    return residual.Norml2() / (product ? std::max(bn, 1.0) : bn);
}

void check_solution(Checks& checks,
                    const Fixture& f,
                    const ColgmgHighArProductResult& result,
                    const Case& spec,
                    const std::string& name,
                    PetscInt coarse_n,
                    bool full_gates) {
    const auto& r = result.record;
    const auto classification = classify_colgmg_highar_stack(*f.mesh, layers_for(*f.mesh, spec));
    std::cout << "实测 " << name << ": " << format_colgmg_highar_log(result, classification)
              << " residual=" << std::setprecision(17) << result.residual << '\n';
    checks.yes(name + " converged", r.converged, 6);
    checks.yes(name + " positive reason", r.ksp_reason > 0, 6);
    checks.upper(name + " true residual", r.true_rel_residual, 1e-12, 6);
    checks.yes(name + " nonnegative true residual", r.true_rel_residual >= 0, 6);
    checks.yes(name + " positive iterations", r.iterations > 0, 6);
    checks.yes(name + " product iteration budget", r.iterations <= 500, 6);
    checks.yes(name + " component iteration budget", r.iterations <= 1000, 6);
    checks.yes(name + " hand calculated coarse dimension", r.coarse_n == coarse_n);
    checks.upper(name + " analytic relative infinity error", relative_infinity(f.x, f.exact), 1e-6);
    const double expected = independent_residual(f, f.x, true);
    const double difference = (expected == 0 && result.residual == 0)
                                  ? 0
                                  : std::abs(expected - result.residual) /
                                        std::max(std::abs(expected), std::abs(result.residual));
    checks.upper(name + " independently recomputed product residual", difference, 1e-12);
    checks.yes(name + " nonnegative product residual", result.residual >= 0);
    if (full_gates) {
        checks.upper(name + " E_solve", r.wu_per_digit, 15, 6);
        checks.upper(name + " E_count", r.e_count, 15, 6);
        checks.upper(name + " RSS MiB", r.peak_rss_mib, 15360, 6);
    }
}

void formatting(Checks& checks) {
    ColgmgHighArProductResult result{};
    auto& r = result.record;
    r.iterations = 7;
    r.restarts = 2;
    r.ksp_reason = 3;
    r.true_rel_residual = 1e-12;
    r.setup_seconds = 0.1;
    r.solve_seconds = 0.125;
    r.wu_seconds = 0.25;
    r.wu_per_digit = 0.5;
    r.e_count = 1.25;
    r.peak_rss_mib = 128.5;
    r.coarse_n = 411;
    r.coarse_nnz = 1234;
    r.coarse_factor_nnz = 2345.5;
    r.coarse_factor_seconds = 0.0625;
    r.omega_inf = 0.2;
    r.floor_theory = 0.3;
    result.residual = 123; // Product residual is not a key in this component diagnostic.
    const ColgmgHighArStack stack{33, 2, true, true, "highar+thin"};
    const std::string expected =
        "U colgmg_highar iterations=7 restarts=2 ksp_reason=3"
        " true_rel_residual=9.9999999999999998e-13 setup_seconds=0.10000000000000001"
        " solve_seconds=0.125 wu_seconds=0.25 wu_per_digit=0.5 e_count=1.25"
        " peak_rss_mib=128.5 coarse_n=411 coarse_nnz=1234 coarse_factor_nnz=2345.5"
        " coarse_factor_seconds=0.0625 omega_inf=0.20000000000000001"
        " floor_theory=0.29999999999999999 max_element_ar=33 max_elems_per_layer=2"
        " stack_class=highar+thin";
    const auto actual = format_colgmg_highar_log(result, stack);
    std::cout << "实测 format: " << actual << '\n';
    checks.yes("all diagnostic keys, order and %.17g precision", actual == expected);
}

void adapter(Checks& checks) {
    checks.attempt([&] { formatting(checks); });
    checks.attempt([&] {
        auto f = make_fixture(t_ha);
        // An unsorted input must be copied/sorted privately, never changed in place.
        std::reverse(f->essential.begin(), f->essential.end());
        const std::vector<int> before(f->essential.begin(), f->essential.end());
        const auto result =
            solve_colgmg_highar_product(f->space, *f->matrix, f->essential, f->b, f->x, 1e-8, 500);
        check_solution(checks, *f, result, t_ha, "T-HA", 411, false);
        checks.yes("caller essential order preserved",
                   std::equal(before.begin(), before.end(), f->essential.begin()));
    });
}

void check_zero_record(Checks& checks, const ColgmgHighArProductResult& result) {
    const auto& r = result.record;
    checks.yes("zero RHS integer record",
               r.iterations == 0 && r.restarts == 0 && r.ksp_reason == 0 && !r.converged &&
                   r.coarse_n == 0 && r.coarse_nnz == 0);
    const std::array<double, 13> values{r.true_rel_residual,
                                        r.omega_inf,
                                        r.floor_theory,
                                        r.setup_seconds,
                                        r.solve_seconds,
                                        r.wu_seconds,
                                        r.wu_per_digit,
                                        r.flops_solve,
                                        r.e_count,
                                        r.peak_rss_mib,
                                        r.coarse_factor_nnz,
                                        r.coarse_factor_seconds,
                                        result.residual};
    for (std::size_t i = 0; i < values.size(); ++i)
        checks.upper("zero RHS scalar record " + std::to_string(i), std::abs(values[i]), 0);
}

void contract(Checks& checks) {
    auto f = make_fixture(t_ha);
    auto call = [&](const mfem::FiniteElementSpace& space,
                    const mfem::SparseMatrix& a,
                    const mfem::Array<int>& essential,
                    const mfem::Vector& b,
                    mfem::Vector& x,
                    double rtol,
                    int budget) {
        return solve_colgmg_highar_product(space, a, essential, b, x, rtol, budget);
    };
    checks.attempt([&] {
        mfem::Vector zero(f->b.Size());
        zero = 0.0;
        f->x = 7.0;
        const auto result = call(f->space, *f->matrix, f->essential, zero, f->x, 1e-8, 500);
        std::cout << "实测 zero RHS: iterations=" << result.record.iterations
                  << " coarse_n=" << result.record.coarse_n << " x_inf=" << f->x.Normlinf() << '\n';
        checks.upper("zero RHS overwrites nonzero x", f->x.Normlinf(), 0);
        check_zero_record(checks, result);
    });
    checks.attempt([&] {
        mfem::Vector tiny(f->b.Size());
        tiny = 0.0;
        tiny[0] = 1e-200;
        tiny[1] = -1e-200;
        checks.yes("tiny RHS is nonzero", tiny.Normlinf() > 0);
        checks.upper(
            "tiny RHS squared magnitude underflows", tiny[0] * tiny[0] + tiny[1] * tiny[1], 0);
        // Duplicate constraints make component entry observable before its numeric solve.
        // A nonzero RHS must reach that validation even when its L2 norm underflows.
        mfem::Array<int> duplicate(f->essential);
        duplicate[1] = duplicate[0];
        f->x = 7.0;
        throws_with<chipcae::fem::detail::ColgmgHighArUnsupported>(
            checks, "tiny nonzero RHS reaches component validation", "colgmg_highar:", [&] {
                (void)call(f->space, *f->matrix, duplicate, tiny, f->x, 1e-8, 500);
            });
        mfem::Vector change(f->x);
        change -= 7.0;
        checks.upper("tiny RHS validation preserves nonzero x", change.Normlinf(), 0);
    });
    const std::string invalid = "colgmg_highar adapter: ";
    const auto invalid_call = [&](const std::string& name, auto&& action) {
        checks.attempt([&] { throws_with<std::invalid_argument>(checks, name, invalid, action); });
    };
    for (double value : {0.0, 1.0}) {
        checks.attempt([&] {
            const int n = f->b.Size();
            mfem::Vector storage(2 * n);
            storage = value;
            const mfem::Vector before(storage);
            mfem::Vector rhs(storage.GetData(), n);
            const std::string prefix = "colgmg_highar adapter: RHS and solution";
            throws_with<std::invalid_argument>(checks, "same vector object", prefix, [&] {
                (void)call(f->space, *f->matrix, f->essential, rhs, rhs, 1e-8, 500);
            });
            for (int offset : {0, 1}) {
                mfem::Vector solution(storage.GetData() + offset, n);
                throws_with<std::invalid_argument>(
                    checks, "shared/overlapping buffers", prefix, [&] {
                        (void)call(f->space, *f->matrix, f->essential, rhs, solution, 1e-8, 500);
                    });
                throws_with<std::invalid_argument>(
                    checks, "reversed overlapping buffers", prefix, [&] {
                        (void)call(f->space, *f->matrix, f->essential, solution, rhs, 1e-8, 500);
                    });
            }
            storage -= before;
            checks.upper("alias rejection preserves buffers", storage.Normlinf(), 0);
        });
    }
    checks.attempt([&] {
        const int n = f->b.Size();
        mfem::Vector storage(2 * n);
        storage = 0.0;
        mfem::Vector rhs(storage.GetData(), n), solution(storage.GetData() + n, n);
        solution = 7.0;
        const auto result = call(f->space, *f->matrix, f->essential, rhs, solution, 1e-8, 500);
        checks.upper("adjacent disjoint buffers accepted", solution.Normlinf(), 0);
        check_zero_record(checks, result);
    });
    checks.attempt([&] {
        f->x = 0.0;
        throws_with<std::runtime_error>(
            checks, "postsolve max_iter=1", "colgmg_highar failed: ", [&] {
                (void)call(f->space, *f->matrix, f->essential, f->b, f->x, 1e-8, 1);
            });
    });
    for (double rtol : {1e-13, std::numeric_limits<double>::quiet_NaN()})
        invalid_call("invalid rtol", [&] {
            (void)call(f->space, *f->matrix, f->essential, f->b, f->x, rtol, 500);
        });
    mfem::Array<int> five(5);
    std::copy_n(f->essential.begin(), 5, five.begin());
    invalid_call("five essential DOFs",
                 [&] { (void)call(f->space, *f->matrix, five, f->b, f->x, 1e-8, 500); });
    mfem::FiniteElementSpace nodes(f->mesh.get(), &f->collection, 3, mfem::Ordering::byNODES);
    invalid_call("byNODES",
                 [&] { (void)call(nodes, *f->matrix, f->essential, f->b, f->x, 1e-8, 500); });
    mfem::H1_FECollection q1(1, 3);
    mfem::FiniteElementSpace first_order(f->mesh.get(), &q1, 3, mfem::Ordering::byVDIM);
    // Matching Q1 matrix/vector sizes ensure this catches FE order, not size mismatch.
    mfem::SparseMatrix q1_matrix(first_order.GetVSize());
    for (int i = 0; i < first_order.GetVSize(); ++i)
        q1_matrix.Add(i, i, 1.0);
    q1_matrix.Finalize();
    mfem::Vector q1_b(first_order.GetVSize()), q1_x(first_order.GetVSize());
    q1_b = 1.0;
    q1_x = 0.0;
    invalid_call("H1 order one",
                 [&] { (void)call(first_order, q1_matrix, f->essential, q1_b, q1_x, 1e-8, 500); });
    mfem::L2_FECollection l2(2, 3);
    mfem::FiniteElementSpace discontinuous(f->mesh.get(), &l2, 3, mfem::Ordering::byVDIM);
    mfem::SparseMatrix l2_matrix(discontinuous.GetVSize());
    for (int i = 0; i < discontinuous.GetVSize(); ++i)
        l2_matrix.Add(i, i, 1.0);
    l2_matrix.Finalize();
    mfem::Vector l2_b(discontinuous.GetVSize()), l2_x(discontinuous.GetVSize());
    l2_b = 1.0;
    l2_x = 0.0;
    invalid_call("order two without H1 continuity", [&] {
        (void)call(discontinuous, l2_matrix, f->essential, l2_b, l2_x, 1e-8, 500);
    });
    mfem::FiniteElementSpace scalar(f->mesh.get(), &f->collection, 1, mfem::Ordering::byVDIM);
    mfem::SparseMatrix scalar_matrix(scalar.GetVSize());
    for (int i = 0; i < scalar.GetVSize(); ++i)
        scalar_matrix.Add(i, i, 1.0);
    scalar_matrix.Finalize();
    mfem::Vector scalar_b(scalar.GetVSize()), scalar_x(scalar.GetVSize());
    scalar_b = 1.0;
    scalar_x = 0.0;
    invalid_call("vdim one", [&] {
        (void)call(scalar, scalar_matrix, f->essential, scalar_b, scalar_x, 1e-8, 500);
    });
    mfem::Vector short_b(f->b.Size() - 1), short_x(f->x.Size() - 1);
    short_b = 1.0;
    short_x = 0.0;
    invalid_call("RHS size mismatch",
                 [&] { (void)call(f->space, *f->matrix, f->essential, short_b, f->x, 1e-8, 500); });
    invalid_call("solution size mismatch",
                 [&] { (void)call(f->space, *f->matrix, f->essential, f->b, short_x, 1e-8, 500); });
    mfem::SparseMatrix rectangular(f->space.GetVSize(), f->space.GetVSize() - 1);
    rectangular.Finalize();
    invalid_call("nonsquare matrix",
                 [&] { (void)call(f->space, rectangular, f->essential, f->b, f->x, 1e-8, 500); });
    mfem::SparseMatrix small(3);
    small.Finalize();
    invalid_call("matrix space size mismatch",
                 [&] { (void)call(f->space, small, f->essential, f->b, f->x, 1e-8, 500); });
    for (int budget : {0, -1})
        invalid_call("nonpositive iteration budget " + std::to_string(budget), [&] {
            (void)call(f->space, *f->matrix, f->essential, f->b, f->x, 1e-8, budget);
        });
    // Precondition validation also applies before the zero-RHS fast path.
    mfem::Vector zero(f->b.Size());
    zero = 0.0;
    invalid_call("zero RHS still validates budget",
                 [&] { (void)call(f->space, *f->matrix, f->essential, zero, f->x, 1e-8, 0); });
}

// Independent unscaled PETSc matrix, following Direct::solve CSR copying.
Matrix petsc_copy(const mfem::SparseMatrix& a) {
    Matrix matrix;
    std::vector<PetscInt> rows(static_cast<std::size_t>(a.Height() + 1));
    std::vector<PetscInt> columns(static_cast<std::size_t>(a.NumNonZeroElems()));
    std::vector<PetscScalar> values(columns.size());
    for (int i = 0; i <= a.Height(); ++i)
        rows[static_cast<std::size_t>(i)] = static_cast<PetscInt>(a.GetI()[i]);
    for (int i = 0; i < a.NumNonZeroElems(); ++i) {
        columns[static_cast<std::size_t>(i)] = static_cast<PetscInt>(a.GetJ()[i]);
        values[static_cast<std::size_t>(i)] = a.GetData()[i];
    }
    petsc(MatCreateSeqAIJ(PETSC_COMM_SELF, a.Height(), a.Width(), 0, nullptr, matrix.put()));
    petsc(MatSeqAIJSetPreallocationCSR(matrix, rows.data(), columns.data(), values.data()));
    return matrix;
}

std::vector<double> lu_reference(Checks& checks, const Fixture& f) {
    auto matrix = petsc_copy(*f.matrix);
    Vector b, x;
    Solver lu;
    petsc(VecCreateSeqWithArray(PETSC_COMM_SELF, 1, f.b.Size(), f.b.GetData(), b.put()));
    petsc(VecDuplicate(b, x.put()));
    petsc(KSPCreate(PETSC_COMM_SELF, lu.put()));
    // Same unshifted PETSc LU and ND ordering as the component R2 reference.
    petsc(KSPSetOperators(lu, matrix, matrix));
    petsc(KSPSetType(lu, KSPPREONLY));
    petsc(KSPSetErrorIfNotConverged(lu, PETSC_TRUE));
    PC pc = nullptr;
    petsc(KSPGetPC(lu, &pc));
    petsc(PCSetType(pc, PCLU));
    petsc(PCFactorSetMatSolverType(pc, MATSOLVERPETSC));
    petsc(PCFactorSetMatOrderingType(pc, MATORDERINGND));
    petsc(PCFactorSetShiftType(pc, MAT_SHIFT_NONE));
    petsc(KSPSetUp(lu));
    PCFailedReason failure = PC_NOERROR;
    petsc(PCGetFailedReason(pc, &failure));
    require(failure == PC_NOERROR, "independent unshifted LU factorization failed");
    petsc(KSPSolve(lu, b, x));
    KSPConvergedReason reason{};
    petsc(KSPGetConvergedReason(lu, &reason));
    checks.yes("L-16 LU positive reason", reason > 0);
    const PetscScalar* data = nullptr;
    petsc(VecGetArrayRead(x, &data));
    std::vector<double> reference(static_cast<std::size_t>(f.x.Size()));
    mfem::Vector displacement(f.x.Size());
    for (int i = 0; i < displacement.Size(); ++i) {
        displacement[i] = PetscRealPart(data[i]);
        reference[static_cast<std::size_t>(i)] = displacement[i];
    }
    petsc(VecRestoreArrayRead(x, &data));
    checks.upper(
        "L-16 independent LU analytic error", relative_infinity(displacement, f.exact), 1e-6);
    // Component R2 checks its independent LU at 1e-10 (distinct from adapter gate).
    checks.upper(
        "L-16 independent LU residual", independent_residual(f, displacement, false), 1e-10);
    std::cout << "实测 L-16 LU: analytic_error=" << relative_infinity(displacement, f.exact)
              << " true_rel_residual=" << independent_residual(f, displacement, false) << '\n';
    return reference;
}

void stack(Checks& checks) {
    for (const auto& spec : {l_16, l_32}) {
        checks.attempt([&] {
            auto f = make_fixture(spec);
            std::vector<double> reference;
            if (spec.nx == 16)
                reference = lu_reference(checks, *f);
            for (const auto& [rtol, suffix] :
                 {std::pair{1e-8, " rtol=1e-8"}, std::pair{1e-12, " rtol=1e-12"}}) {
                checks.attempt([&] {
                    f->x = 0.0;
                    const auto result = solve_colgmg_highar_product(
                        f->space, *f->matrix, f->essential, f->b, f->x, rtol, 500);
                    const std::string name = spec.name + suffix;
                    check_solution(
                        checks, *f, result, spec, name, spec.nx == 16 ? 5451 : 21131, true);
                    if (!reference.empty())
                        checks.upper(name + " same matrix LU difference",
                                     relative_infinity(f->x, reference),
                                     1e-6);
                });
            }
        });
    }
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2)
        return 2;
    const std::string sub = argv[1];
    if (sub != "classify" && sub != "eligibility" && sub != "adapter" && sub != "contract" &&
        sub != "stack")
        return 2;
    // Leave argv for our own strict CLI; PETSc is initialized once per process.
    const auto init = PetscInitializeNoArguments();
    if (init) {
        std::cerr << "ERROR PETSc initialization failed\n";
        return 3;
    }
    Checks checks;
    checks.attempt([&] {
        chipcae::solve::detail::KokkosSession kokkos;
        if (sub == "classify")
            classify(checks);
        else if (sub == "eligibility")
            eligibility(checks);
        else if (sub == "adapter")
            adapter(checks);
        else if (sub == "contract")
            contract(checks);
        else
            stack(checks);
    });
    // All fixture and PETSc RAII objects have been destroyed before finalization.
    const auto final = PetscFinalize();
    if (final) {
        std::cerr << "ERROR PETSc finalization failed\n";
        checks.fail(3);
    }
    return checks.code;
}
