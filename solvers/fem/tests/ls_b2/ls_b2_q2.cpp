#include "../../../../apps/chipcae-solve/src/kokkos_session.hpp"
#include "colgmg_highar.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <mfem.hpp>
#include <numeric>
#include <petscksp.h>
#include <petsclog.h>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
using Point = std::array<double, 3>;
using Index = PetscInt;
constexpr double tolerance = 1e-12;
constexpr double alpha = 1e-5;
constexpr int budget = 1000;

struct Failure : std::runtime_error {
    int code;
    Failure(int c, const std::string& message) : std::runtime_error(message), code(c) {}
};
void require(bool condition, const std::string& message, int code = 2) {
    if (!condition)
        throw Failure(code, message);
}
void check(PetscErrorCode code, int exit_code = 2) {
    if (code) {
        const char* message = nullptr;
        PetscErrorMessage(code, &message, nullptr);
        throw Failure(exit_code,
                      std::string(code == PETSC_ERR_SUP ? "PETSC_ERR_SUP: " : "") +
                          (message ? message : "PETSc error"));
    }
}
template <typename T, PetscErrorCode (*Destroy)(T*)>
class Handle {
    T value = nullptr;

public:
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
    Handle& operator=(Handle&& other) noexcept {
        if (this != &other) {
            if (value)
                Destroy(&value);
            value = std::exchange(other.value, nullptr);
        }
        return *this;
    }
    ~Handle() {
        if (value)
            Destroy(&value);
    }
    operator T() const { return value; }
    T* out() { return &value; }
};
using Matrix = Handle<Mat, MatDestroy>;
using Vector = Handle<Vec, VecDestroy>;
using Solver = Handle<KSP, KSPDestroy>;
using NullSpace = Handle<MatNullSpace, MatNullSpaceDestroy>;
using Viewer = Handle<PetscViewer, PetscViewerDestroy>;

// A small serializer keeps this standalone target independent of product JSON helpers.
struct Json {
    using Object = std::map<std::string, Json>;
    using Array = std::vector<Json>;
    std::variant<std::nullptr_t, bool, double, std::string, Object, Array> value = nullptr;
    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool v) : value(v) {}
    Json(int v) : value(static_cast<double>(v)) {}
    Json(long v) : value(static_cast<double>(v)) {}
    Json(long long v) : value(static_cast<double>(v)) {}
    Json(double v) : value(std::isfinite(v) ? decltype(value)(v) : decltype(value)(nullptr)) {}
    Json(const char* v) : value(std::string(v)) {}
    Json(std::string v) : value(std::move(v)) {}
    Json(Object v) : value(std::move(v)) {}
    Json(Array v) : value(std::move(v)) {}
    Json& operator[](const std::string& key) {
        if (!std::holds_alternative<Object>(value))
            value = Object{};
        return std::get<Object>(value)[key];
    }
    void write(std::ostream& out) const {
        if (std::holds_alternative<std::nullptr_t>(value))
            out << "null";
        else if (auto p = std::get_if<bool>(&value))
            out << (*p ? "true" : "false");
        else if (auto p = std::get_if<double>(&value))
            out << std::setprecision(17) << *p;
        else if (auto p = std::get_if<std::string>(&value)) {
            out << '"';
            for (unsigned char c : *p) {
                if (c == '"' || c == '\\')
                    out << '\\' << static_cast<char>(c);
                else if (c < 32)
                    out << "\\u" << std::hex << std::setw(4) << std::setfill('0')
                        << static_cast<int>(c) << std::dec << std::setfill(' ');
                else
                    out << static_cast<char>(c);
            }
            out << '"';
        } else if (auto p = std::get_if<Object>(&value)) {
            out << '{';
            bool first = true;
            for (const auto& [key, v] : *p) {
                if (!std::exchange(first, false))
                    out << ',';
                Json(key).write(out);
                out << ':';
                v.write(out);
            }
            out << '}';
        } else {
            out << '[';
            bool first = true;
            for (const auto& v : std::get<Array>(value)) {
                if (!std::exchange(first, false))
                    out << ',';
                v.write(out);
            }
            out << ']';
        }
    }
};

struct Config {
    std::string group = "A", method, variant, format = "aij", json, selftest, diag_gamg;
    int nx = 0, ny = 0, kz = 2;
    double ar = 3.3, ratio = 1;
    bool diagnostic = false;
    bool highar() const { return variant == "colgmg_highar" || variant == "colgmg_highar_ir"; }
    bool b_reference() const { return group == "B" && (method == "lu" || highar()); }
    bool untimed() const { return diagnostic || !diag_gamg.empty(); }
    int layers() const { return group == "A" ? 2 : 15; }
    int nz() const { return layers() * kz; }
    double ly() const { return group == "A" ? 1. / 3 : .75; }
    double height() const { return static_cast<double>(nz()) / (nx * ar); }
};
Config parse(int argc, char** argv) {
    std::map<std::string, std::string> args;
    for (int i = 1; i < argc; ++i) {
        std::string key = argv[i];
        require(key.starts_with("--"), "unknown parameter " + key);
        require(!args.contains(key), "duplicate parameter " + key);
        if (key == "--floor-diagnostic")
            args[key] = "true";
        else {
            require(i + 1 < argc && !std::string(argv[i + 1]).starts_with("--"),
                    "missing value for " + key);
            args[key] = argv[++i];
        }
    }
    const std::set<std::string> allowed{"--group",
                                        "--nx",
                                        "--ny",
                                        "--ar",
                                        "--e-ratio",
                                        "--kz",
                                        "--method",
                                        "--variant",
                                        "--format",
                                        "--json",
                                        "--floor-diagnostic",
                                        "--diag-gamg",
                                        "--selftest"};
    for (const auto& [k, v] : args) {
        (void)v;
        require(allowed.contains(k), "unknown parameter " + k);
    }
    Config c;
    if (args.contains("--selftest")) {
        require(args.size() == 1, "--selftest cannot be combined with other parameters");
        c.selftest = args.at("--selftest");
        require(c.selftest == "transfer" || c.selftest == "rbm" || c.selftest == "lineartemp-rhs",
                "unknown --selftest");
        c.nx = 4;
        c.ny = 2;
        return c;
    }
    for (const char* key : {"--group", "--nx", "--ny", "--method", "--json"})
        require(args.contains(key), std::string("missing ") + key);
    c.group = args.at("--group");
    require(c.group == "A" || c.group == "B", "unknown --group");
    auto numeric = [&](const std::string& key) {
        try {
            std::size_t used = 0;
            double v = std::stod(args.at(key), &used);
            require(used == args.at(key).size() && std::isfinite(v), "invalid " + key);
            return v;
        } catch (const std::exception&) {
            throw Failure(2, "invalid " + key);
        }
    };
    auto integer = [&](const std::string& key) {
        const auto& text = args.at(key);
        require(!text.empty() && text.find_first_not_of("0123456789") == std::string::npos,
                "invalid integer " + key);
        double v = numeric(key);
        require(v <= std::numeric_limits<int>::max(), "out of range " + key);
        return static_cast<int>(v);
    };
    c.nx = integer("--nx");
    c.ny = integer("--ny");
    require(c.nx >= 2 && c.ny >= 2, "--nx and --ny must be >=2");
    if (c.group == "A") {
        require(args.contains("--ar") && args.contains("--e-ratio"), "missing --ar or --e-ratio");
        require(!args.contains("--kz"), "--kz is B-only");
        c.ar = numeric("--ar");
        c.ratio = numeric("--e-ratio");
        require(c.ar > 0 && c.ratio >= 1, "--ar must be >0 and --e-ratio >=1");
    } else {
        require(!args.contains("--ar") && !args.contains("--e-ratio"), "--ar/--e-ratio are A-only");
        require(args.contains("--kz"), "missing --kz");
        c.kz = integer("--kz");
        require(c.kz == 1 || c.kz == 2, "--kz must be 1 or 2");
        c.ar = 167;
        c.ratio = 47;
    }
    c.method = args.at("--method");
    const std::set<std::string> methods{"lu", "gamg", "gamg_tuned", "boomeramg", "pmg_colagg"};
    require(methods.contains(c.method), "unknown --method " + c.method);
    if (args.contains("--variant"))
        c.variant = args.at("--variant");
    if (c.method == "pmg_colagg" && !args.contains("--variant"))
        c.variant = "pbj";
    if (args.contains("--diag-gamg")) {
        c.diag_gamg = args.at("--diag-gamg");
        require(!c.diag_gamg.empty(), "empty --diag-gamg directory");
    }
    const bool diag_variant =
        c.variant == "d2j" || c.variant == "d2s" || c.variant == "d3a" || c.variant == "d3m";
    require(!diag_variant || !c.diag_gamg.empty(), "diagnostic --variant requires --diag-gamg");
    require((c.method == "pmg_colagg" && (c.variant == "pbj" || c.variant == "sj" || c.highar())) ||
                (c.method == "gamg_tuned" &&
                 (c.variant == "t01" || c.variant == "t05" || c.variant == "t01l1" ||
                  c.variant == "t05l1" || diag_variant)) ||
                (c.method == "boomeramg" && (c.variant == "s05" || c.variant == "s08")) ||
                ((c.method == "lu" || c.method == "gamg") && !args.contains("--variant")),
            "--variant missing or incompatible with --method");
    if (args.contains("--format"))
        c.format = args.at("--format");
    require(c.format == "aij" || c.format == "baij", "unknown --format");
    c.diagnostic = args.contains("--floor-diagnostic");
    require(c.diag_gamg.empty() ||
                (c.group == "A" && c.method == "gamg_tuned" && !c.diagnostic && c.format == "aij"),
            "--diag-gamg requires A gamg_tuned aij without --floor-diagnostic");
    if (c.highar())
        require(c.group == "B" && c.format == "aij" && !c.untimed(),
                "pmg_colagg colgmg_highar requires B aij without diagnostics");
    c.json = args.at("--json");
    require(std::isfinite(c.height()) && c.height() > 0, "unrepresentable --ar geometry");
    const double dofs = 3. * (2. * c.nx + 1) * (2. * c.ny + 1) * (2 * c.nz() + 1);
    require(!c.b_reference() || dofs <= 80000, "B LU reference is limited to 80000 DOFs");
    require(dofs < std::numeric_limits<int>::max() / 400.,
            "mesh exceeds supported CSR index range");
    if (!c.diag_gamg.empty()) {
        const auto directory = std::filesystem::path(c.diag_gamg);
        std::error_code error;
        std::filesystem::create_directories(directory, error);
        require(!error && std::filesystem::is_directory(directory),
                "unwritable --diag-gamg directory");
        // A unique probe cannot truncate an existing diagnostic artifact.
        const auto probe_path =
            directory / (".write-probe-" + std::to_string(Clock::now().time_since_epoch().count()));
        std::ofstream probe(probe_path);
        require(probe.good(), "unwritable --diag-gamg directory");
        probe.close();
        std::filesystem::remove(probe_path);
    }
    std::ofstream probe(c.json);
    require(probe.good(), "unwritable --json " + c.json);
    probe.close();
    // Validation failures above do not create a result; successful validation probes writability.
    std::remove(c.json.c_str());
    return c;
}

double seconds(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}
double memory_usage() {
    PetscLogDouble bytes = 0;
    check(PetscMemoryGetCurrentUsage(&bytes));
    return bytes;
}
double peak_rss() {
    rusage usage{};
    require(getrusage(RUSAGE_SELF, &usage) == 0, "getrusage failed");
#if defined(__APPLE__)
    return static_cast<double>(usage.ru_maxrss) / 1048576.;
#else
    return static_cast<double>(usage.ru_maxrss) / 1024.;
#endif
}
Vector vector(Index n) {
    Vector v;
    check(VecCreateSeq(PETSC_COMM_SELF, n, v.out()));
    return v;
}
Vector duplicate(Vec v) {
    Vector out;
    check(VecDuplicate(v, out.out()));
    return out;
}
Vector from_values(const std::vector<double>& values) {
    require(values.size() <= static_cast<std::size_t>(std::numeric_limits<Index>::max()),
            "vector index overflow");
    auto v = vector(static_cast<Index>(values.size()));
    PetscScalar* p = nullptr;
    check(VecGetArray(v, &p));
    std::copy(values.begin(), values.end(), p);
    check(VecRestoreArray(v, &p));
    return v;
}
double norm(Vec v, NormType type) {
    PetscReal result = 0;
    check(VecNorm(v, type, &result));
    return result;
}
MatInfo info(Mat a) {
    MatInfo result{};
    check(MatGetInfo(a, MAT_LOCAL, &result));
    return result;
}
Index rows(Mat a) {
    Index n = 0;
    check(MatGetSize(a, &n, nullptr));
    return n;
}
Matrix copy_csr(const mfem::SparseMatrix& a, int block_size = 1) {
    require(a.Finalized(), "CSR must be finalized");
    std::vector<Index> i(static_cast<std::size_t>(a.Height()) + 1);
    std::vector<Index> j(static_cast<std::size_t>(a.NumNonZeroElems()));
    for (std::size_t k = 0; k < i.size(); ++k) {
        require(std::in_range<Index>(a.GetI()[k]), "CSR row index overflow");
        i[k] = static_cast<Index>(a.GetI()[k]);
    }
    for (std::size_t k = 0; k < j.size(); ++k) {
        require(std::in_range<Index>(a.GetJ()[k]), "CSR column index overflow");
        j[k] = static_cast<Index>(a.GetJ()[k]);
    }
    Matrix out;
    check(MatCreate(PETSC_COMM_SELF, out.out()));
    check(MatSetSizes(out, a.Height(), a.Width(), a.Height(), a.Width()));
    check(MatSetType(out, MATSEQAIJ));
    check(MatSetBlockSize(out, block_size));
    check(MatSeqAIJSetPreallocationCSR(out, i.data(), j.data(), a.GetData()));
    return out;
}

struct Lattice {
    int nx, ny, nz;
    std::vector<int> scalar;
    std::vector<std::array<int, 3>> vdof;
    std::vector<Point> xyz;
    int slot(int i, int j, int k) const { return i + (nx + 1) * (j + (ny + 1) * k); }
    int dof(int i, int j, int k, int c) const { return vdof.at(slot(i, j, k)).at(c); }
};
Lattice lattice(mfem::FiniteElementSpace& fes, const Config& c, int order) {
    Lattice l{order * c.nx, order * c.ny, order * c.nz(), {}, {}, {}};
    l.scalar.assign(static_cast<std::size_t>(fes.GetNDofs()), -1);
    l.vdof.resize(l.scalar.size());
    l.xyz.resize(l.scalar.size());
    mfem::GridFunction coordinates(&fes);
    mfem::VectorFunctionCoefficient identity(3,
                                             [](const mfem::Vector& p, mfem::Vector& v) { v = p; });
    coordinates.ProjectCoefficient(identity);
    for (int s = 0; s < fes.GetNDofs(); ++s) {
        Point p{};
        for (int d = 0; d < 3; ++d)
            p[d] = coordinates[fes.DofToVDof(s, d)];
        const int i = static_cast<int>(std::lround(p[0] * l.nx));
        const int j = static_cast<int>(std::lround(p[1] * l.ny / c.ly()));
        const int k = static_cast<int>(std::lround(p[2] * l.nz / c.height()));
        require(i >= 0 && i <= l.nx && j >= 0 && j <= l.ny && k >= 0 && k <= l.nz,
                "projected coordinate outside lattice");
        const int pos = l.slot(i, j, k);
        require(l.scalar.at(pos) < 0, "duplicate lattice coordinate");
        l.scalar[pos] = s;
        l.xyz[pos] = p;
        for (int d = 0; d < 3; ++d)
            l.vdof[pos][d] = fes.DofToVDof(s, d);
    }
    require(std::find(l.scalar.begin(), l.scalar.end(), -1) == l.scalar.end(),
            "incomplete lattice");
    return l;
}
struct Geometry {
    mfem::Mesh mesh;
    mfem::H1_FECollection q1{1, 3}, q2{2, 3};
    mfem::FiniteElementSpace f1, f2;
    Lattice l1, l2;
    explicit Geometry(const Config& c)
        : mesh(mfem::Mesh::MakeCartesian3D(
              c.nx, c.ny, c.nz(), mfem::Element::HEXAHEDRON, 1., c.ly(), c.height())),
          f1(&mesh, &q1, 3, mfem::Ordering::byVDIM), f2(&mesh, &q2, 3, mfem::Ordering::byVDIM),
          l1(lattice(f1, c, 1)), l2(lattice(f2, c, 2)) {
        for (int e = 0; e < mesh.GetNE(); ++e) {
            mfem::Vector center(3);
            mesh.GetElementTransformation(e)->Transform(
                mfem::Geometries.GetCenter(mfem::Geometry::CUBE), center);
            const int layer =
                std::min(c.layers() - 1, static_cast<int>(center[2] / c.height() * c.layers()));
            mesh.GetElement(e)->SetAttribute(layer + 1);
        }
        mesh.SetAttributes();
    }
};
Point exact(const Point& p, double height) {
    // Same polynomial as test_fem_thermal_bow.py:47-52, a=b=alpha.
    const auto [x, y, z] = p;
    const double g = 50. / height;
    return {alpha * (10 + g * z) * x,
            alpha * (10 + g * z) * y,
            alpha * (10 * z + g * z * z / 2 - g * (x * x + y * y) / 2)};
}
std::vector<double> nodal_exact(const Geometry& g, const Config& c) {
    std::vector<double> v(static_cast<std::size_t>(g.f2.GetVSize()));
    for (std::size_t s = 0; s < g.l2.xyz.size(); ++s) {
        auto u = exact(g.l2.xyz[s], c.height());
        for (int d = 0; d < 3; ++d)
            v[g.l2.vdof[s][d]] = u[d];
    }
    return v;
}
class ThermalLoad : public mfem::LinearFormIntegrator {
    mfem::Coefficient& lambda;
    mfem::Coefficient& mu;
    double height;

public:
    ThermalLoad(mfem::Coefficient& l, mfem::Coefficient& m, double h)
        : lambda(l), mu(m), height(h) {}
    using mfem::LinearFormIntegrator::AssembleRHSElementVect;
    void AssembleRHSElementVect(const mfem::FiniteElement& el,
                                mfem::ElementTransformation& t,
                                mfem::Vector& v) override {
        const int n = el.GetDof();
        mfem::DenseMatrix grad(n, 3);
        mfem::Vector p(3);
        v.SetSize(3 * n);
        v = 0.;
        const auto& rule = mfem::IntRules.Get(mfem::Geometry::CUBE, 7);
        for (int q = 0; q < rule.GetNPoints(); ++q) {
            const auto& ip = rule.IntPoint(q);
            t.SetIntPoint(&ip);
            t.Transform(ip, p);
            el.CalcPhysDShape(t, grad);
            const double stress =
                (3 * lambda.Eval(t, ip) + 2 * mu.Eval(t, ip)) * alpha * (10 + 50 * p[2] / height);
            const double w = ip.weight * t.Weight() * stress;
            for (int d = 0; d < 3; ++d)
                for (int s = 0; s < n; ++s)
                    v[s + d * n] += w * grad(s, d);
        }
    }
};
struct AssembledSystem {
    Matrix a;
    Vector b, analytic;
    std::vector<int> essential;
    Json checkpoints;
    double mfem_bytes = 0;
};
AssembledSystem assemble(Geometry& g, const Config& c, bool eliminate = true) {
    AssembledSystem out;
    out.checkpoints["mesh_fes"] = memory_usage();
    {
        mfem::Vector l(c.layers()), m(c.layers());
        for (int layer = 0; layer < c.layers(); ++layer) {
            const double e = 25e9 / ((c.group == "A" ? layer > 0 : layer % 2 != 0) ? c.ratio : 1.);
            l[layer] = e * .3 / (1.3 * .4);
            m[layer] = e / 2.6;
        }
        mfem::PWConstCoefficient lambda(l), mu(m);
        mfem::BilinearForm stiffness(&g.f2);
        auto* integrator = new mfem::ElasticityIntegrator(lambda, mu);
        integrator->SetIntRule(&mfem::IntRules.Get(mfem::Geometry::CUBE, 7));
        stiffness.AddDomainIntegrator(integrator);
        stiffness.SetDiagonalPolicy(mfem::Operator::DIAG_ONE);
        stiffness.Assemble();
        stiffness.Finalize(0);
        mfem::LinearForm rhs(&g.f2);
        rhs.AddDomainIntegrator(new ThermalLoad(lambda, mu, c.height()));
        rhs.Assemble();
        auto u = nodal_exact(g, c);
        out.analytic = from_values(u);
        out.essential = {g.l2.dof(0, 0, 0, 0),
                         g.l2.dof(0, 0, 0, 1),
                         g.l2.dof(0, 0, 0, 2),
                         g.l2.dof(g.l2.nx, 0, 0, 1),
                         g.l2.dof(g.l2.nx, 0, 0, 2),
                         g.l2.dof(0, g.l2.ny, 0, 2)};
        mfem::Array<int> ess;
        if (eliminate)
            for (int d : out.essential)
                ess.Append(d);
        mfem::GridFunction field(&g.f2);
        std::copy(u.begin(), u.end(), field.GetData());
        mfem::Vector x, b;
        mfem::OperatorPtr op;
        out.checkpoints["mfem_assembled"] = memory_usage();
        stiffness.FormLinearSystem(ess, field, rhs, op, x, b);
        auto* a = op.As<mfem::SparseMatrix>();
        require(a != nullptr, "expected serial sparse matrix");
        out.mfem_bytes = a->NumNonZeroElems() * 12. + (a->Height() + 1.) * 4.;
        out.a = copy_csr(*a, 3);
        out.b = from_values(std::vector<double>(b.GetData(), b.GetData() + b.Size()));
        out.checkpoints["petsc_copied"] = memory_usage();
    }
    out.checkpoints["mfem_released"] = memory_usage();
    if (c.format == "baij") {
        Matrix converted;
        check(MatConvert(out.a, MATSEQBAIJ, MAT_INITIAL_MATRIX, converted.out()));
        Index block_size = 0;
        check(MatGetBlockSize(converted, &block_size));
        require(block_size == 3, "BAIJ block size is not 3");
        out.a = std::move(converted);
    }
    return out;
}
Matrix transfer21(const Geometry& g) {
    mfem::SparseMatrix p(g.f2.GetVSize(), g.f1.GetVSize());
    const auto& f = g.l2;
    const auto& c = g.l1;
    for (int k = 0; k <= f.nz; ++k)
        for (int j = 0; j <= f.ny; ++j)
            for (int i = 0; i <= f.nx; ++i)
                for (int z = 0; z <= k % 2; ++z)
                    for (int y = 0; y <= j % 2; ++y)
                        for (int x = 0; x <= i % 2; ++x) {
                            const double w = (i % 2 ? .5 : 1) * (j % 2 ? .5 : 1) * (k % 2 ? .5 : 1);
                            for (int d = 0; d < 3; ++d)
                                p.Add(f.dof(i, j, k, d),
                                      c.dof(i / 2 + x, j / 2 + y, k / 2 + z, d),
                                      w);
                        }
    p.Finalize(0);
    return copy_csr(p, 3);
}
struct Aggregate {
    std::vector<int> nodes;
    std::vector<std::vector<double>> trial, q;
};
struct Aggregation {
    Matrix p;
    std::vector<int> layer_lo, layer_hi, column_id;
    std::vector<Aggregate> aggregates;
    int singletons = 0;
};
Aggregation transfer10(const Geometry& g, const Config& c) {
    Aggregation out;
    const auto& l = g.l1;
    const int columns = (l.nx + 1) * (l.ny + 1);
    out.aggregates.resize(static_cast<std::size_t>(columns * c.layers()));
    out.layer_lo.resize(l.scalar.size());
    out.layer_hi.resize(l.scalar.size());
    out.column_id.resize(l.scalar.size());
    for (int k = 0; k <= l.nz; ++k)
        for (int j = 0; j <= l.ny; ++j)
            for (int i = 0; i <= l.nx; ++i) {
                const int pos = l.slot(i, j, k);
                const int col = i + (l.nx + 1) * j;
                const int lo = k == 0 ? 0 : (k - 1) / c.kz;
                const int hi = std::min(c.layers() - 1, k / c.kz);
                const int s = l.scalar[pos];
                out.layer_lo[s] = lo;
                out.layer_hi[s] = hi;
                out.column_id[s] = col;
                out.aggregates[col * c.layers() + lo].nodes.push_back(pos);
            }
    int total = 0;
    for (auto& a : out.aggregates) {
        require(!a.nodes.empty(), "empty column-layer aggregate", 4);
        const int count = static_cast<int>(a.nodes.size());
        const int rank = count == 1 ? 3 : 5;
        out.singletons += count == 1 ? 1 : 0;
        double zc = 0;
        for (int pos : a.nodes)
            zc += l.xyz[pos][2] / count;
        a.trial.assign(static_cast<std::size_t>(rank), std::vector<double>(3 * a.nodes.size()));
        for (int n = 0; n < count; ++n) {
            for (int d = 0; d < 3; ++d)
                a.trial[d][3 * n + d] = 1;
            if (rank == 5) {
                a.trial[3][3 * n + 1] = -(l.xyz[a.nodes[n]][2] - zc);
                a.trial[4][3 * n] = l.xyz[a.nodes[n]][2] - zc;
            }
        }
        double max_diag = 0;
        for (const auto& t : a.trial) {
            auto q = t;
            // Reorthogonalized modified Gram-Schmidt for these at most five columns.
            for (int pass = 0; pass < 2; ++pass)
                for (const auto& prev : a.q) {
                    const double dot = std::inner_product(q.begin(), q.end(), prev.begin(), 0.);
                    for (std::size_t n = 0; n < q.size(); ++n)
                        q[n] -= dot * prev[n];
                }
            const double diag = std::sqrt(std::inner_product(q.begin(), q.end(), q.begin(), 0.));
            max_diag = std::max(max_diag, diag);
            require(
                std::isfinite(diag) && diag > 1e-12 * max_diag, "aggregate QR diagonal failed", 4);
            for (double& v : q)
                v /= diag;
            a.q.push_back(std::move(q));
        }
        total += rank;
    }
    mfem::SparseMatrix p(g.f1.GetVSize(), total);
    int col = 0;
    for (const auto& a : out.aggregates)
        for (const auto& q : a.q) {
            for (std::size_t n = 0; n < a.nodes.size(); ++n)
                for (int d = 0; d < 3; ++d)
                    if (std::abs(q[3 * n + d]) > 0)
                        p.Add(l.vdof[a.nodes[n]][d], col, q[3 * n + d]);
            ++col;
        }
    p.Finalize(0);
    out.p = copy_csr(p);
    return out;
}
std::vector<std::vector<double>> rigid_modes(const Geometry& g) {
    std::vector<std::vector<double>> modes(
        6, std::vector<double>(static_cast<std::size_t>(g.f2.GetVSize())));
    for (std::size_t s = 0; s < g.l2.xyz.size(); ++s) {
        const auto [x, y, z] = g.l2.xyz[s];
        const auto& d = g.l2.vdof[s];
        for (int c = 0; c < 3; ++c)
            modes[c][d[c]] = 1;
        modes[3][d[1]] = -z;
        modes[3][d[2]] = y;
        modes[4][d[0]] = z;
        modes[4][d[2]] = -x;
        modes[5][d[0]] = -y;
        modes[5][d[1]] = x;
    }
    return modes;
}
void selftest_restart_budget();
void selftest_gamg_setup_export();
void selftest_near_nullspace();
void selftest_dot2_residual();
void selftest_a_reference();
void selftest_failure_record(bool diagnostic);
void selftest_petsc_error_classification() {
    for (const auto code : {PETSC_ERR_SUP, PETSC_ERR_ARG_OUTOFRANGE, PETSC_ERR_MEM}) {
        bool caught = false;
        try {
            check(code);
        } catch (const Failure& error) {
            const bool unsupported = std::string(error.what()).starts_with("PETSC_ERR_SUP: ");
            require(error.code == 2 && unsupported == (code == PETSC_ERR_SUP),
                    "only PETSC_ERR_SUP may identify an unsupported operation",
                    5);
            caught = true;
        }
        require(caught, "PETSc error must remain a driver failure", 5);
    }
}
int selftest(const Config& c) {
    Geometry g(c);
    if (c.selftest == "transfer") {
        auto p = transfer21(g);
        mfem::PRefinementTransferOperator oracle(g.f1, g.f2);
        mfem::Vector x(g.f1.GetVSize()), y(g.f2.GetVSize());
        std::mt19937_64 random(20261127);
        std::uniform_real_distribution<double> dist(-1, 1);
        double max_diff = 0, reproduction = 0;
        for (int trial = 0; trial < 101; ++trial) {
            if (trial < 100)
                for (int i = 0; i < x.Size(); ++i)
                    x[i] = dist(random);
            else
                for (std::size_t s = 0; s < g.l1.xyz.size(); ++s) {
                    const auto [px, py, pz] = g.l1.xyz[s];
                    for (int d = 0; d < 3; ++d)
                        x[g.l1.vdof[s][d]] = (d + 1.) * (1 + px) * (1 - 2 * py) * (1 + 3 * pz);
                }
            oracle.Mult(x, y);
            auto vx = from_values(std::vector<double>(x.GetData(), x.GetData() + x.Size()));
            auto vy = vector(y.Size());
            check(MatMult(p, vx, vy));
            const PetscScalar* values = nullptr;
            check(VecGetArrayRead(vy, &values));
            for (int n = 0; n < y.Size(); ++n)
                max_diff = std::max(max_diff, std::abs(values[n] - y[n]));
            if (trial == 100) {
                double scale = 0;
                for (std::size_t s = 0; s < g.l2.xyz.size(); ++s) {
                    const auto [px, py, pz] = g.l2.xyz[s];
                    for (int d = 0; d < 3; ++d) {
                        const double expected = (d + 1.) * (1 + px) * (1 - 2 * py) * (1 + 3 * pz);
                        reproduction =
                            std::max(reproduction, std::abs(values[g.l2.vdof[s][d]] - expected));
                        scale = std::max(scale, std::abs(expected));
                    }
                }
                reproduction /= scale;
            }
            check(VecRestoreArrayRead(vy, &values));
        }
        std::cout << "transfer seed=20261127 random_columns=100 max_abs=" << max_diff
                  << " trilinear_rel=" << reproduction << '\n';
        require(max_diff <= 1e-14 && reproduction <= 1e-14, "transfer selftest failed", 5);
        return 0;
    }
    auto a = assemble(g, c, false);
    if (c.selftest == "lineartemp-rhs") {
        selftest_petsc_error_classification();
        selftest_dot2_residual();
        selftest_a_reference();
        selftest_restart_budget();
        selftest_gamg_setup_export();
        selftest_failure_record(true);
        selftest_failure_record(false);
        auto action = duplicate(a.b);
        check(MatMult(a.a, a.analytic, action));
        const PetscScalar *f = nullptr, *ku = nullptr;
        check(VecGetArrayRead(a.b, &f));
        check(VecGetArrayRead(action, &ku));
        std::array<double, 3> error{}, scale{};
        for (const auto& vdof : g.l2.vdof)
            for (int d = 0; d < 3; ++d) {
                error[d] = std::max(error[d], std::abs(f[vdof[d]] - ku[vdof[d]]));
                scale[d] = std::max({scale[d], std::abs(f[vdof[d]]), std::abs(ku[vdof[d]])});
            }
        check(VecRestoreArrayRead(action, &ku));
        check(VecRestoreArrayRead(a.b, &f));
        const double global = *std::max_element(scale.begin(), scale.end());
        for (int d = 0; d < 3; ++d) {
            // A zero component uses the nonzero whole-load scale, never division by zero.
            const double relative = error[d] / (scale[d] > 0 ? scale[d] : global);
            std::cout << "rhs component=" << d << " relative=" << relative << '\n';
            require(relative <= 1e-12, "thermal RHS selftest failed", 5);
        }
        return 0;
    }
    double anorm = 0, rbm_error = 0, trial_error = 0;
    check(MatNorm(a.a, NORM_INFINITY, &anorm));
    for (const auto& mode : rigid_modes(g)) {
        auto r = from_values(mode), kr = duplicate(r);
        check(MatMult(a.a, r, kr));
        rbm_error = std::max(rbm_error, norm(kr, NORM_INFINITY) / (anorm * norm(r, NORM_INFINITY)));
    }
    auto agg = transfer10(g, c);
    constexpr std::array<int, 5> expected_lo{0, 0, 0, 1, 1};
    constexpr std::array<int, 5> expected_hi{0, 0, 1, 1, 1};
    for (int k = 0; k <= g.l1.nz; ++k)
        for (int j = 0; j <= g.l1.ny; ++j)
            for (int i = 0; i <= g.l1.nx; ++i) {
                const int s = g.l1.scalar[g.l1.slot(i, j, k)];
                require(agg.layer_lo[s] == expected_lo[k] && agg.layer_hi[s] == expected_hi[k] &&
                            agg.column_id[s] == i + (g.l1.nx + 1) * j,
                        "literal layer mapping oracle failed",
                        5);
            }
    for (const auto& aggregate : agg.aggregates)
        for (const auto& t : aggregate.trial) {
            std::vector<double> recovered(t.size());
            for (const auto& q : aggregate.q) {
                const double dot = std::inner_product(t.begin(), t.end(), q.begin(), 0.);
                for (std::size_t n = 0; n < t.size(); ++n)
                    recovered[n] += dot * q[n];
            }
            for (std::size_t n = 0; n < t.size(); ++n)
                trial_error = std::max(trial_error, std::abs(recovered[n] - t[n]));
        }
    std::cout << "rbm relative_action=" << rbm_error << " trial_max_abs=" << trial_error
              << " mapping_nodes=" << g.l1.scalar.size() << '\n';
    require(rbm_error <= 1e-12 && trial_error <= 1e-14, "RBM/aggregate selftest failed", 5);
    selftest_near_nullspace();
    return 0;
}

struct Count {
    long long calls = 0;
    double seconds = 0;
    void add(double elapsed) {
        ++calls;
        seconds += elapsed;
    }
};
struct LevelStats {
    Count smooth, residual, restrict_op, interp, coarse;
    long long smooth_matmult = 0;
};
enum class Phase { outer, smooth, residual, coarse };
struct Instrumentation {
    bool active = false;
    Phase phase = Phase::outer;
    int fine_level = 2;
    std::vector<LevelStats> levels;
    Count outer, fine;
    void clear() {
        for (auto& level : levels)
            level = {};
        outer = {};
        fine = {};
    }
};
struct OperatorContext {
    Mat real;
    Instrumentation* counts;
    int level;
};
struct TransferContext {
    Mat real;
    Instrumentation* counts;
    int level;
};
struct SolveContext {
    Instrumentation* counts;
    int level;
    Phase previous = Phase::outer;
    Clock::time_point start;
};
PetscErrorCode mult(Mat shell, Vec x, Vec y) {
    OperatorContext* context = nullptr;
    PetscCall(MatShellGetContext(shell, &context));
    const auto start = Clock::now();
    PetscCall(MatMult(context->real, x, y));
    const double elapsed = seconds(start);
    auto& s = *context->counts;
    if (s.active) {
        if (context->level == s.fine_level) {
            s.fine.add(elapsed);
            if (s.phase == Phase::outer)
                s.outer.add(elapsed);
        }
        if (s.phase == Phase::smooth)
            ++s.levels[context->level].smooth_matmult;
    }
    return PETSC_SUCCESS;
}
PetscErrorCode residual(Mat shell, Vec b, Vec x, Vec r) {
    OperatorContext* context = nullptr;
    PetscCall(MatShellGetContext(shell, &context));
    auto& s = *context->counts;
    const auto prev = s.phase;
    s.phase = Phase::residual;
    const auto start = Clock::now();
    // Forward through the shell, preserving the default PETSc residual semantics.
    const auto code = PCMGResidualDefault(shell, b, x, r);
    if (s.active)
        s.levels[context->level].residual.add(seconds(start));
    s.phase = prev;
    return code;
}
PetscErrorCode transfer_mult(Mat shell, Vec x, Vec y) {
    TransferContext* c = nullptr;
    PetscCall(MatShellGetContext(shell, &c));
    const auto start = Clock::now();
    PetscCall(MatMult(c->real, x, y));
    if (c->counts->active)
        c->counts->levels[c->level].interp.add(seconds(start));
    return PETSC_SUCCESS;
}
PetscErrorCode transfer_transpose(Mat shell, Vec x, Vec y) {
    TransferContext* c = nullptr;
    PetscCall(MatShellGetContext(shell, &c));
    const auto start = Clock::now();
    PetscCall(MatMultTranspose(c->real, x, y));
    if (c->counts->active)
        c->counts->levels[c->level].restrict_op.add(seconds(start));
    return PETSC_SUCCESS;
}
PetscErrorCode transfer_add(Mat shell, Vec x, Vec y, Vec z) {
    TransferContext* c = nullptr;
    PetscCall(MatShellGetContext(shell, &c));
    const auto start = Clock::now();
    // The real AIJ handles y==z; do not overwrite y with a separate MatMult.
    PetscCall(MatMultAdd(c->real, x, y, z));
    if (c->counts->active)
        c->counts->levels[c->level].interp.add(seconds(start));
    return PETSC_SUCCESS;
}
PetscErrorCode transfer_transpose_add(Mat shell, Vec x, Vec y, Vec z) {
    TransferContext* c = nullptr;
    PetscCall(MatShellGetContext(shell, &c));
    const auto start = Clock::now();
    PetscCall(MatMultTransposeAdd(c->real, x, y, z));
    if (c->counts->active)
        c->counts->levels[c->level].restrict_op.add(seconds(start));
    return PETSC_SUCCESS;
}
PetscErrorCode pre_solve(KSP, Vec, Vec, void* data) {
    auto& c = *static_cast<SolveContext*>(data);
    c.previous = c.counts->phase;
    c.counts->phase = c.level == 0 ? Phase::coarse : Phase::smooth;
    c.start = Clock::now();
    return PETSC_SUCCESS;
}
PetscErrorCode post_solve(KSP, Vec, Vec, void* data) {
    auto& c = *static_cast<SolveContext*>(data);
    if (c.counts->active) {
        auto& level = c.counts->levels[c.level];
        (c.level == 0 ? level.coarse : level.smooth).add(seconds(c.start));
    }
    c.counts->phase = c.previous;
    return PETSC_SUCCESS;
}
Matrix retain(Mat m) {
    Matrix out;
    check(PetscObjectReference(reinterpret_cast<PetscObject>(m)));
    *out.out() = m;
    return out;
}
Matrix operator_shell(OperatorContext* c) {
    Index m = 0, n = 0, block_size = 1;
    check(MatGetSize(c->real, &m, &n));
    check(MatGetBlockSize(c->real, &block_size));
    Matrix shell;
    check(MatCreateShell(PETSC_COMM_SELF, m, n, m, n, c, shell.out()));
    check(MatSetBlockSize(shell, block_size));
    check(MatShellSetOperation(shell, MATOP_MULT, reinterpret_cast<void (*)(void)>(mult)));
    MatNullSpace ns = nullptr;
    check(MatGetNearNullSpace(c->real, &ns));
    if (ns)
        check(MatSetNearNullSpace(shell, ns));
    return shell;
}
Matrix transfer_shell(TransferContext* c) {
    Index m = 0, n = 0;
    check(MatGetSize(c->real, &m, &n));
    Matrix shell;
    check(MatCreateShell(PETSC_COMM_SELF, m, n, m, n, c, shell.out()));
    check(MatShellSetOperation(shell, MATOP_MULT, reinterpret_cast<void (*)(void)>(transfer_mult)));
    check(MatShellSetOperation(
        shell, MATOP_MULT_ADD, reinterpret_cast<void (*)(void)>(transfer_add)));
    check(MatShellSetOperation(
        shell, MATOP_MULT_TRANSPOSE, reinterpret_cast<void (*)(void)>(transfer_transpose)));
    check(MatShellSetOperation(
        shell, MATOP_MULT_TRANSPOSE_ADD, reinterpret_cast<void (*)(void)>(transfer_transpose_add)));
    return shell;
}
void attach_rbm(Mat a, const Geometry& g, const std::vector<int>& essential) {
    auto modes = rigid_modes(g);
    std::vector<Vector> owned;
    std::vector<Vec> pointers;
    for (auto& mode : modes) {
        for (int d : essential)
            mode[d] = 0;
        auto v = from_values(mode);
        for (int pass = 0; pass < 2; ++pass)
            for (const auto& prev : owned) {
                PetscScalar dot = 0;
                check(VecDot(v, prev, &dot));
                check(VecAXPY(v, -dot, prev));
            }
        const double length = norm(v, NORM_2);
        require(length > 0, "zero RBM after essential elimination");
        check(VecScale(v, 1. / length));
        pointers.push_back(v);
        owned.push_back(std::move(v));
    }
    NullSpace ns;
    check(MatNullSpaceCreate(PETSC_COMM_SELF, PETSC_FALSE, 6, pointers.data(), ns.out()));
    check(MatSetBlockSize(a, 3));
    check(MatSetNearNullSpace(a, ns));
}
void configure_lu(KSP ksp, bool refine) {
    check(KSPSetType(ksp, refine ? KSPRICHARDSON : KSPPREONLY));
    if (refine) {
        // One initial correction from zero followed by at most three refinements.
        check(KSPSetNormType(ksp, KSP_NORM_UNPRECONDITIONED));
        check(KSPSetTolerances(ksp, tolerance, 0., PETSC_DEFAULT, 4));
        check(KSPSetInitialGuessNonzero(ksp, PETSC_FALSE));
    }
    PC pc = nullptr;
    check(KSPGetPC(ksp, &pc));
    check(PCSetType(pc, PCLU));
    check(PCFactorSetMatSolverType(pc, MATSOLVERPETSC));
    check(PCFactorSetMatOrderingType(pc, MATORDERINGND));
    check(PCFactorSetShiftType(pc, MAT_SHIFT_NONE));
}
void chebyshev(KSP ksp, const std::string& variant) {
    check(KSPSetType(ksp, KSPCHEBYSHEV));
    check(KSPSetTolerances(ksp, PETSC_DEFAULT, PETSC_DEFAULT, PETSC_DEFAULT, 3));
    check(KSPSetNormType(ksp, KSP_NORM_NONE));
    check(KSPSetConvergenceTest(ksp, KSPConvergedSkip, nullptr, nullptr));
    check(KSPChebyshevEstEigSet(ksp, 0, .1, 0, 1.1));
    PC pc = nullptr;
    check(KSPGetPC(ksp, &pc));
    check(PCSetType(pc, variant == "sj" ? PCJACOBI : PCPBJACOBI));
}
void set_option(const char* key, const char* value) {
    check(PetscOptionsSetValue(nullptr, key, value));
}
void fixed_options() {
    // PetscInitialize reads PETSC_OPTIONS. Retain only the allowed logging injection.
    char logging[4096]{};
    PetscBool present = PETSC_FALSE;
    check(PetscOptionsGetString(nullptr, nullptr, "-log_view", logging, sizeof(logging), &present));
    check(PetscOptionsClear(nullptr));
    if (present)
        check(PetscOptionsSetValue(nullptr, "-log_view", logging));
    check(PetscLogDefaultBegin());
}
void diagnostic_options(const Config& c, const Geometry& g, const std::vector<int>& essential) {
    if (c.diag_gamg.empty())
        return;
    auto path = [&](const char* name) {
        return (std::filesystem::path(c.diag_gamg) / name).string();
    };
    // PetscInfoSetFile appends the MPI rank (.0 in this serial benchmark).
    check(PetscInfoSetFile(path("info.log").c_str(), "w"));
    check(PetscInfoAllow(PETSC_TRUE));
    for (const char* name : {"P0.bin", "P.bin"}) {
        std::ofstream empty(path(name), std::ios::binary | std::ios::trunc);
        require(empty.good(), "cannot initialize diagnostic matrix export");
    }
    // ViewFromOptions creates/destroys a viewer at each coarsening. Its default
    // WRITE mode overwrites earlier levels, so request APPEND explicitly.
    set_option("-pc_gamg_agg_view_initial_prolongation",
               ("binary:" + path("P0.bin") + "::append").c_str());
    set_option("-pc_gamg_agg_view_prolongation", ("binary:" + path("P.bin") + "::append").c_str());
    set_option("-ksp_view_pmat", ("binary:" + path("A.bin")).c_str());
    Json::Array nodes, pinned;
    for (std::size_t i = 0; i < g.l2.xyz.size(); ++i) {
        Json::Array xyz, dofs;
        for (double v : g.l2.xyz[i])
            xyz.emplace_back(v);
        for (int d : g.l2.vdof[i])
            dofs.emplace_back(d);
        nodes.emplace_back(Json::Object{{"xyz", xyz}, {"dofs", dofs}});
    }
    for (int d : essential)
        pinned.emplace_back(d);
    std::ofstream stream(path("geom.json"));
    require(stream.good(), "cannot write diagnostic geometry");
    Json(Json::Object{{"nodes", nodes}, {"essential", pinned}}).write(stream);
    stream << '\n';
    require(stream.good(), "failed writing diagnostic geometry");
}
void export_gamg_levels(PC pc, const Config& c) {
    if (c.diag_gamg.empty())
        return;
    Index levels = 0;
    check(PCMGGetLevels(pc, &levels));
    for (Index l = 0; l < levels; ++l) {
        KSP sub = nullptr;
        Mat p = nullptr;
        check(PCMGGetSmoother(pc, l, &sub));
        check(KSPGetOperators(sub, nullptr, &p));
        Viewer viewer;
        const auto path =
            std::filesystem::path(c.diag_gamg) / ("A_level" + std::to_string(l) + ".bin");
        check(PetscViewerBinaryOpen(
            PETSC_COMM_SELF, path.string().c_str(), FILE_MODE_WRITE, viewer.out()));
        check(MatView(p, viewer));
    }
}
struct Hierarchy {
    std::vector<Matrix> real, transfers;
    Instrumentation counts;
    std::vector<std::unique_ptr<OperatorContext>> operators;
    std::vector<std::unique_ptr<TransferContext>> transfer_contexts;
    std::vector<std::unique_ptr<SolveContext>> solve_contexts;
    std::vector<Matrix> shells, transfer_shells;
    int singletons = 0;
    double coarse_factor_seconds = 0;
    // KSP/PC must die before shells, their callback contexts, and real matrices.
    Solver ksp;
};
void retain_gamg_levels(Hierarchy& h, PC pc) {
    Index levels = 0;
    check(PCMGGetLevels(pc, &levels));
    for (Index l = 0; l < levels; ++l) {
        KSP sub = nullptr;
        Mat p = nullptr;
        check(PCMGGetSmoother(pc, l, &sub));
        check(KSPGetOperators(sub, nullptr, &p));
        h.real.push_back(retain(p));
        if (l > 0) {
            Mat transfer = nullptr;
            check(PCMGGetInterpolation(pc, l, &transfer));
            h.transfers.push_back(retain(transfer));
        }
    }
}
void wrap_levels(Hierarchy& h, PC pc, bool pmg) {
    const int n = static_cast<int>(h.real.size());
    h.counts.fine_level = n - 1;
    h.counts.levels.resize(static_cast<std::size_t>(n));
    for (int l = 0; l < n; ++l) {
        auto context = std::make_unique<OperatorContext>(OperatorContext{h.real[l], &h.counts, l});
        h.shells.push_back(operator_shell(context.get()));
        h.operators.push_back(std::move(context));
        KSP sub = nullptr;
        check(PCMGGetSmoother(pc, l, &sub));
        check(KSPSetOperators(sub, h.shells.back(), h.real[l]));
        check(PCMGSetResidual(pc, l, residual, h.shells.back()));
        auto solve = std::make_unique<SolveContext>();
        solve->counts = &h.counts;
        solve->level = l;
        check(KSPSetPreSolve(sub, pre_solve, solve.get()));
        check(KSPSetPostSolve(sub, post_solve, solve.get()));
        h.solve_contexts.push_back(std::move(solve));
        if (pmg && l > 0) {
            auto transfer = std::make_unique<TransferContext>(
                TransferContext{h.transfers[l - 1], &h.counts, l});
            h.transfer_shells.push_back(transfer_shell(transfer.get()));
            h.transfer_contexts.push_back(std::move(transfer));
            check(PCMGSetInterpolation(pc, l, h.transfer_shells.back()));
        }
    }
    check(KSPSetOperators(h.ksp, h.shells.back(), h.real.back()));
}
void build_hierarchy(Hierarchy& h, AssembledSystem& s, Geometry& g, const Config& c) {
    check(KSPCreate(PETSC_COMM_SELF, h.ksp.out()));
    check(KSPSetOperators(h.ksp, s.a, s.a));
    if (c.method == "lu") {
        configure_lu(h.ksp, true);
        check(KSPSetUp(h.ksp), 3);
        return;
    }
    if (c.method == "gamg" || c.method == "gamg_tuned" || c.method == "boomeramg")
        attach_rbm(s.a, g, s.essential);
    check(KSPSetType(h.ksp, KSPCG));
    check(KSPSetNormType(h.ksp, KSP_NORM_UNPRECONDITIONED));
    check(KSPSetTolerances(h.ksp, tolerance, 0., PETSC_DEFAULT, budget));
    check(KSPSetInitialGuessNonzero(h.ksp, PETSC_FALSE));
    PC pc = nullptr;
    check(KSPGetPC(h.ksp, &pc));
    if (c.method == "pmg_colagg") {
        h.real.resize(3);
        h.transfers.resize(2);
        h.real[2] = retain(s.a);
        h.transfers[1] = transfer21(g);
        auto aggregation = transfer10(g, c);
        h.singletons = aggregation.singletons;
        h.transfers[0] = std::move(aggregation.p);
        // Do all products with real assembled matrices; never ask PETSc to PtAP shells.
        check(MatPtAP(
            h.real[2], h.transfers[1], MAT_INITIAL_MATRIX, PETSC_DETERMINE, h.real[1].out()));
        check(MatSetBlockSize(h.real[1], 3));
        check(MatPtAP(
            h.real[1], h.transfers[0], MAT_INITIAL_MATRIX, PETSC_DETERMINE, h.real[0].out()));
        check(MatSetBlockSize(h.real[0], 1));
        check(PCSetType(pc, PCMG));
        check(PCMGSetLevels(pc, 3, nullptr));
        check(PCMGSetType(pc, PC_MG_MULTIPLICATIVE));
        check(PCMGSetCycleType(pc, PC_MG_CYCLE_V));
        check(PCMGSetGalerkin(pc, PC_MG_GALERKIN_NONE));
        for (int l = 0; l < 3; ++l) {
            check(PCMGSetOperators(pc, l, h.real[l], h.real[l]));
            KSP sub = nullptr;
            check(PCMGGetSmoother(pc, l, &sub));
            if (l == 0) {
                configure_lu(sub, false);
                const auto start = Clock::now();
                check(KSPSetUp(sub), 3);
                h.coarse_factor_seconds = seconds(start);
            } else {
                chebyshev(sub, c.variant);
            }
        }
        wrap_levels(h, pc, true);
        check(KSPSetUp(h.ksp), 3);
        // Chebyshev estimates its interval on its first solve. Charge this to setup.
        for (int l = 1; l < 3; ++l) {
            KSP smoother = nullptr;
            check(PCMGGetSmoother(pc, l, &smoother));
            auto rhs = vector(rows(h.real[l])), x = duplicate(rhs);
            check(VecSet(rhs, 1.));
            check(VecSet(x, 0.));
            PetscBool previous_guess = PETSC_FALSE;
            check(KSPGetInitialGuessNonzero(smoother, &previous_guess));
            check(KSPSetInitialGuessNonzero(smoother, PETSC_FALSE));
            check(KSPSolve(smoother, rhs, x));
            check(KSPSetInitialGuessNonzero(smoother, previous_guess));
        }
    } else if (c.method == "gamg" || c.method == "gamg_tuned") {
        check(PCSetType(pc, PCGAMG));
        set_option("-pc_mg_log", "true");
        if (c.method == "gamg_tuned") {
            const bool high_threshold = c.variant == "t05" || c.variant == "t05l1";
            const bool l1 = c.variant == "t01l1" || c.variant == "t05l1";
            set_option("-pc_gamg_threshold", high_threshold ? "0.05" : "0.01");
            set_option("-pc_gamg_aggressive_coarsening", c.variant == "d3a" ? "1" : "0");
            set_option("-mg_levels_ksp_type", "chebyshev");
            set_option("-mg_levels_ksp_max_it", "3");
            set_option("-mg_levels_pc_type",
                       l1 || c.variant == "d2j" ? "jacobi"
                       : c.variant == "d2s"     ? "sor"
                                                : "pbjacobi");
            if (l1) {
                set_option("-mg_levels_pc_jacobi_type", "rowl1");
                set_option("-pc_gamg_use_sa_esteig", "false");
            }
            if (c.variant == "d3m")
                set_option("-pc_gamg_mis_k_minimum_degree_ordering", "true");
        }
        check(KSPSetFromOptions(h.ksp));
        try {
            check(KSPSetUp(h.ksp), 6);
        } catch (const Failure&) {
            // GAMG builds its matrices before setting up the smoothers. Keep
            // those diagnostics even if a smoother returns a setup error.
            try {
                export_gamg_levels(pc, c);
            } catch (const Failure& error) {
                std::cerr << "GAMG level export failed: " << error.what() << '\n';
            }
            throw; // Preserve the original setup error and exit code 6.
        }
        export_gamg_levels(pc, c);
        PCFailedReason setup_reason = PC_NOERROR;
        check(PCGetFailedReason(pc, &setup_reason));
        if (setup_reason != PC_NOERROR)
            std::cerr << "GAMG setup before wrapping: " << PCFailedReasons[setup_reason] << '\n';
        retain_gamg_levels(h, pc);
        wrap_levels(h, pc, false);
    } else {
#if defined(PETSC_HAVE_HYPRE)
        check(PCSetType(pc, PCHYPRE));
        check(PCHYPRESetType(pc, "boomeramg"));
        set_option("-pc_hypre_boomeramg_nodal_coarsen", "6");
        set_option("-pc_hypre_boomeramg_vec_interp_variant", "2");
        set_option("-pc_hypre_boomeramg_relax_type_all", "symmetric-SOR/Jacobi");
        set_option("-pc_hypre_boomeramg_strong_threshold", c.variant == "s05" ? "0.5" : "0.8");
        h.counts.levels.resize(1);
        h.counts.fine_level = 0;
        h.operators.push_back(
            std::make_unique<OperatorContext>(OperatorContext{s.a, &h.counts, 0}));
        h.shells.push_back(operator_shell(h.operators.back().get()));
        // Hypre reads near-nullspace from pc->mat (Amat), so metadata is on both.
        check(KSPSetOperators(h.ksp, h.shells.back(), s.a));
        check(KSPSetFromOptions(h.ksp));
        check(KSPSetUp(h.ksp));
#else
        throw Failure(2, "PETSc was built without hypre");
#endif
    }
    h.counts.clear();
}

void selftest_near_nullspace() {
    struct Case {
        const char *method, *variant;
        bool near_nullspace;
    };
    const Case cases[]{
        {"pmg_colagg", "pbj", false},
        {"pmg_colagg", "sj", false},
        {"lu", "", false},
        {"gamg", "", true},
        {"gamg_tuned", "t01l1", true},
#if defined(PETSC_HAVE_HYPRE)
        {"boomeramg", "s08", true},
#endif
    };
    for (const auto& test : cases) {
        Config c;
        c.nx = 4;
        c.ny = 2;
        c.method = test.method;
        c.variant = test.variant;
        fixed_options();
        Geometry geometry(c);
        auto system = assemble(geometry, c);
        Hierarchy hierarchy;
        build_hierarchy(hierarchy, system, geometry, c);
        Mat amat = nullptr, pmat = nullptr;
        check(KSPGetOperators(hierarchy.ksp, &amat, &pmat));
        for (Mat matrix : {static_cast<Mat>(system.a), amat, pmat}) {
            Index block_size = 0;
            check(MatGetBlockSize(matrix, &block_size));
            require(block_size == 3, "fine operator must retain block size 3", 5);
            MatNullSpace ns = nullptr;
            check(MatGetNearNullSpace(matrix, &ns));
            require((ns != nullptr) == test.near_nullspace,
                    c.method + "/" + c.variant + " near-nullspace must be AMG-only",
                    5);
            if (ns) {
                PetscBool constant = PETSC_FALSE;
                Index count = 0;
                check(MatNullSpaceGetVecs(ns, &constant, &count, nullptr));
                require(!constant && count == 6, "AMG must retain six rigid-body modes", 5);
            }
        }
        std::cout << "near_nullspace method=" << c.method << " variant=" << c.variant
                  << " attached=" << test.near_nullspace << '\n';
    }
    fixed_options();
}

void selftest_gamg_setup_export() {
    // PETSc normally records this zero pivot without returning an error from
    // KSPSetUp. Force the error return to exercise export during unwinding.
    Config c;
    c.nx = 12;
    c.ny = 4;
    c.ar = 3.3;
    c.ratio = 1.;
    c.method = "gamg_tuned";
    c.variant = "t01";
    auto pattern = (std::filesystem::temp_directory_path() / "chipcae-ls-b2-XXXXXX").string();
    check(PetscMkdtemp(pattern.data()));
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    } cleanup{pattern};
    c.diag_gamg = pattern;
    set_option("-mg_levels_ksp_error_if_not_converged", "true");
    Geometry geometry(c);
    auto system = assemble(geometry, c);
    Hierarchy hierarchy;
    bool failed = false;
    try {
        build_hierarchy(hierarchy, system, geometry, c);
    } catch (const Failure& error) {
        require(error.code == 6 &&
                    std::string(error.what()).find("Zero pivot") != std::string::npos,
                "GAMG setup failure must retain its zero-pivot error and exit 6",
                5);
        failed = true;
    }
    require(failed, "GAMG fixture must return a setup error", 5);
    PC pc = nullptr;
    Index levels = 0;
    check(KSPGetPC(hierarchy.ksp, &pc));
    check(PCMGGetLevels(pc, &levels));
    require(levels > 1, "GAMG fixture must construct coarse levels", 5);
    for (Index l = 0; l < levels; ++l) {
        const auto path = cleanup.path / ("A_level" + std::to_string(l) + ".bin");
        require(std::filesystem::is_regular_file(path),
                "GAMG setup failure lost level Pmat export: " + path.filename().string(),
                5);
        Viewer viewer;
        Matrix loaded;
        check(PetscViewerBinaryOpen(
            PETSC_COMM_SELF, path.string().c_str(), FILE_MODE_READ, viewer.out()));
        check(MatCreate(PETSC_COMM_SELF, loaded.out()));
        check(MatLoad(loaded, viewer));
        KSP sub = nullptr;
        Mat pmat = nullptr;
        PetscBool equal = PETSC_FALSE;
        check(PCMGGetSmoother(pc, l, &sub));
        check(KSPGetOperators(sub, nullptr, &pmat));
        check(MatEqual(loaded, pmat, &equal));
        require(equal, "GAMG setup failure exported the wrong Pmat", 5);
    }
    // A second failure in diagnostic I/O must not replace the setup failure.
    c.diag_gamg = (cleanup.path / "missing-directory").string();
    Hierarchy unavailable_export;
    failed = false;
    try {
        build_hierarchy(unavailable_export, system, geometry, c);
    } catch (const Failure& error) {
        require(error.code == 6 &&
                    std::string(error.what()).find("Zero pivot") != std::string::npos,
                "GAMG export failure masked the setup error",
                5);
        failed = true;
    }
    require(failed, "GAMG fixture must still fail when export is unavailable", 5);
    check(PetscOptionsClearValue(nullptr, "-mg_levels_ksp_error_if_not_converged"));
    std::cout << "gamg_setup_failure exported_levels=" << levels << '\n';
}

struct Observation {
    Mat a = nullptr;
    Vec b = nullptr;
    bool diagnostic = false, cg = true;
    double bnorm = 0, max_x = 0, hs_squared = 0;
    Vector residual, solution;
    std::vector<double> true_history, objectives;
};
PetscErrorCode monitor(KSP ksp, Index it, PetscReal, void* pointer) {
    auto& o = *static_cast<Observation*>(pointer);
    if (o.cg) {
        PetscReal objective = 0;
        PetscCall(KSPCGGetObjFcn(ksp, &objective));
        if (it == 0)
            o.objectives.clear();
        o.objectives.push_back(objective);
        const auto n = o.objectives.size();
        if (n >= 5)
            o.hs_squared = std::max(0., 2 * (o.objectives[n - 5] - o.objectives[n - 1]));
    }
    if (o.diagnostic) {
        Vec x = nullptr;
        PetscCall(KSPBuildSolution(ksp, o.solution, &x));
        PetscCall(MatMult(o.a, x, o.residual));
        PetscCall(VecAYPX(o.residual, -1., o.b));
        PetscReal nr = 0, nx = 0;
        PetscCall(VecNorm(o.residual, NORM_2, &nr));
        PetscCall(VecNorm(x, NORM_INFINITY, &nx));
        o.true_history.push_back(nr / o.bnorm);
        o.max_x = std::max(o.max_x, nx);
    }
    return PETSC_SUCCESS;
}
struct RunResult {
    int iterations = 0, restarts = 0;
    int reason = 0;
    bool converged = false;
    double solve_seconds = 0, relative = 0;
};
double true_residual(Mat a, Vec b, Vec x, Vec r) {
    check(MatMult(a, x, r));
    check(VecAYPX(r, -1., b));
    return norm(r, NORM_2) / norm(b, NORM_2);
}
RunResult guarded_solve(Hierarchy& h, AssembledSystem& s, Vec x, const Config& c) {
    RunResult result;
    auto r = duplicate(s.b);
    check(VecSet(x, 0.));
    h.counts.clear();
    do {
        const auto start = Clock::now();
        h.counts.active = !c.untimed();
        const auto code = KSPSolve(h.ksp, s.b, x);
        h.counts.active = false;
        result.solve_seconds += seconds(start);
        check(code, c.method == "lu" ? 3 : 2);
        Index its = 0;
        KSPConvergedReason reason;
        check(KSPGetIterationNumber(h.ksp, &its));
        check(KSPGetConvergedReason(h.ksp, &reason));
        result.iterations += static_cast<int>(its);
        result.reason = static_cast<int>(reason);
        result.relative = true_residual(s.a, s.b, x, r);
        result.converged =
            reason > 0 && std::isfinite(result.relative) && result.relative <= tolerance;
        if (result.converged || reason <= 0 || c.method == "lu" || result.iterations >= budget ||
            !std::isfinite(result.relative) || its == 0)
            break;
        ++result.restarts;
        check(KSPSetInitialGuessNonzero(h.ksp, PETSC_TRUE));
        check(KSPSetTolerances(h.ksp, tolerance, 0., PETSC_DEFAULT, budget - result.iterations));
    } while (true);
    return result;
}

void selftest_restart_budget() {
    // Force a positive KSP reason after each single CG step. This models a
    // recursive residual accepting an iterate whose explicit residual fails.
    // The ill-conditioned SPD diagonal converges slowly under these restarts;
    // the guard must consume the specified budget rather than stop on stagnation.
    mfem::SparseMatrix diagonal(2);
    diagonal.Add(0, 0, 1.);
    diagonal.Add(1, 1, 1e-6);
    diagonal.Finalize();
    AssembledSystem system;
    system.a = copy_csr(diagonal);
    system.b = from_values({1., 1.});
    auto x = duplicate(system.b);
    Hierarchy hierarchy;
    check(KSPCreate(PETSC_COMM_SELF, hierarchy.ksp.out()));
    check(KSPSetOperators(hierarchy.ksp, system.a, system.a));
    check(KSPSetType(hierarchy.ksp, KSPCG));
    check(KSPSetNormType(hierarchy.ksp, KSP_NORM_UNPRECONDITIONED));
    check(KSPSetTolerances(hierarchy.ksp, tolerance, 0., PETSC_DEFAULT, budget));
    PC pc = nullptr;
    check(KSPGetPC(hierarchy.ksp, &pc));
    check(PCSetType(pc, PCNONE));
    check(KSPSetConvergenceTest(
        hierarchy.ksp,
        [](KSP, Index it, PetscReal, KSPConvergedReason* reason, void*) -> PetscErrorCode {
            *reason = it > 0 ? KSP_CONVERGED_ITS : KSP_CONVERGED_ITERATING;
            return PETSC_SUCCESS;
        },
        nullptr,
        nullptr));
    const auto result = guarded_solve(hierarchy, system, x, Config{});
    std::cout << "restart_guard iterations=" << result.iterations << " restarts=" << result.restarts
              << " true_rel=" << result.relative << '\n';
    require(!result.converged && result.relative > tolerance && result.iterations == budget &&
                result.restarts == budget - 1,
            "true-residual restart guard stopped before exhausting its budget",
            5);
}

double relative_difference(Vec x, Vec reference) {
    auto diff = duplicate(x);
    check(VecWAXPY(diff, -1., reference, x));
    return norm(diff, NORM_INFINITY) / norm(reference, NORM_INFINITY);
}
double pv(Vec x, const Geometry& g) {
    const PetscScalar* values = nullptr;
    check(VecGetArrayRead(x, &values));
    double sx = 0, sy = 0, su = 0, n = 0;
    const auto& l = g.l2;
    for (int j = 0; j <= l.ny; ++j)
        for (int i = 0; i <= l.nx; ++i) {
            const int s = l.slot(i, j, l.nz);
            sx += l.xyz[s][0];
            sy += l.xyz[s][1];
            su += values[l.vdof[s][2]];
            ++n;
        }
    sx /= n;
    sy /= n;
    su /= n;
    double xx = 0, yy = 0, xy = 0, xu = 0, yu = 0;
    for (int j = 0; j <= l.ny; ++j)
        for (int i = 0; i <= l.nx; ++i) {
            const int s = l.slot(i, j, l.nz);
            const double dx = l.xyz[s][0] - sx, dy = l.xyz[s][1] - sy;
            const double u = values[l.vdof[s][2]] - su;
            xx += dx * dx;
            yy += dy * dy;
            xy += dx * dy;
            xu += dx * u;
            yu += dy * u;
        }
    const double bx = (xu * yy - yu * xy) / (xx * yy - xy * xy);
    const double by = (yu * xx - xu * xy) / (xx * yy - xy * xy);
    double low = std::numeric_limits<double>::infinity(), high = -low;
    for (int j = 0; j <= l.ny; ++j)
        for (int i = 0; i <= l.nx; ++i) {
            const int s = l.slot(i, j, l.nz);
            const double v =
                values[l.vdof[s][2]] - su - bx * (l.xyz[s][0] - sx) - by * (l.xyz[s][1] - sy);
            low = std::min(low, v);
            high = std::max(high, v);
        }
    check(VecRestoreArrayRead(x, &values));
    return high - low;
}
double inverse_norm_estimate(KSP lu, Index n, const std::vector<int>& essential = {}) {
    PC pc = nullptr;
    check(KSPGetPC(lu, &pc));
    auto x = vector(n), y = duplicate(x), signs = duplicate(x), z = duplicate(x);
    auto mask = [&](Vec v) {
        PetscScalar* values = nullptr;
        check(VecGetArray(v, &values));
        for (int d : essential)
            values[d] = 0.;
        check(VecRestoreArray(v, &values));
    };
    check(VecSet(x, 1. / static_cast<double>(n - static_cast<Index>(essential.size()))));
    mask(x);
    double estimate = 0;
    Index previous = -1;
    for (int iteration = 0; iteration < 10; ++iteration) {
        check(PCApply(pc, x, y), 3);
        const double next = norm(y, NORM_1);
        if (iteration > 0 && next <= estimate)
            break;
        estimate = next;
        const PetscScalar* py = nullptr;
        PetscScalar* ps = nullptr;
        check(VecGetArrayRead(y, &py));
        check(VecGetArray(signs, &ps));
        for (Index i = 0; i < n; ++i)
            ps[i] = py[i] >= 0 ? 1. : -1.;
        check(VecRestoreArray(signs, &ps));
        check(VecRestoreArrayRead(y, &py));
        mask(signs);
        check(PCApplyTranspose(pc, signs, z), 3);
        mask(z);
        PetscScalar dot = 0;
        check(VecDot(z, x, &dot));
        const PetscScalar* pz = nullptr;
        check(VecGetArrayRead(z, &pz));
        Index index = 0;
        for (Index i = 1; i < n; ++i)
            if (std::abs(pz[i]) > std::abs(pz[index]))
                index = i;
        const double max_z = std::abs(pz[index]);
        check(VecRestoreArrayRead(z, &pz));
        if (max_z <= PetscRealPart(dot) || index == previous)
            break;
        previous = index;
        check(VecSet(x, 0.));
        check(VecSetValue(x, index, 1., INSERT_VALUES));
        check(VecAssemblyBegin(x));
        check(VecAssemblyEnd(x));
    }
    PetscScalar* px = nullptr;
    check(VecGetArray(x, &px));
    for (Index i = 0; i < n; ++i)
        px[i] = (i % 2 ? -1. : 1.) * (1. + static_cast<double>(i) / (n - 1.));
    check(VecRestoreArray(x, &px));
    mask(x);
    const double xnorm = norm(x, NORM_1);
    check(PCApply(pc, x, y), 3);
    return std::max(estimate, norm(y, NORM_1) / xnorm);
}
// The same compensated residual is used for independent LU refinement and
// the measured whole-column corrections; acceptance still uses MatMult below.
double dot2_residual(Mat a, Vec b, Vec x, Vec r) {
    // Test-local Ogita--Rump--Oishi Dot2, using only public PETSc APIs.
    // TwoProd via FMA and Knuth TwoSum each contribute to the low accumulator.
    {
        struct Arrays {
            Vec b, x, r;
            const PetscScalar *loads = nullptr, *solution = nullptr;
            PetscScalar* output = nullptr;
            ~Arrays() {
                if (output)
                    VecRestoreArray(r, &output);
                if (solution)
                    VecRestoreArrayRead(x, &solution);
                if (loads)
                    VecRestoreArrayRead(b, &loads);
            }
        } arrays{b, x, r};
        check(VecGetArrayRead(b, &arrays.loads));
        check(VecGetArrayRead(x, &arrays.solution));
        check(VecGetArray(r, &arrays.output));
        Index lo = 0, hi = 0;
        check(MatGetOwnershipRange(a, &lo, &hi));
        for (Index row = lo; row < hi; ++row) {
            Index n = 0;
            const Index* columns = nullptr;
            const PetscScalar* entries = nullptr;
            check(MatGetRow(a, row, &n, &columns, &entries));
            double high = arrays.loads[row - lo], low = 0;
            for (Index j = 0; j < n; ++j) {
                const double coefficient = -entries[j], value = arrays.solution[columns[j]];
                const double product = coefficient * value;
                const double product_error = std::fma(coefficient, value, -product);
                const double sum = high + product;
                const double part = sum - high;
                const double addition_error = (high - (sum - part)) + (product - part);
                low += addition_error + product_error;
                high = sum;
            }
            arrays.output[row - lo] = high + low;
            check(MatRestoreRow(a, row, &n, &columns, &entries));
        }
    }
    return norm(r, NORM_2) / norm(b, NORM_2);
}
void selftest_dot2_residual() {
    Matrix a;
    check(MatCreateSeqAIJ(PETSC_COMM_SELF, 4, 4, 3, nullptr, a.out()));
    check(MatSetValue(a, 0, 0, 1e16, INSERT_VALUES));
    check(MatSetValue(a, 0, 1, 1., INSERT_VALUES));
    check(MatSetValue(a, 0, 2, -1e16, INSERT_VALUES));
    check(MatSetValue(a, 1, 3, 1. + std::ldexp(1., -27), INSERT_VALUES));
    check(MatSetValue(a, 2, 2, 1., INSERT_VALUES));
    check(MatSetValue(a, 3, 3, 1., INSERT_VALUES));
    check(MatAssemblyBegin(a, MAT_FINAL_ASSEMBLY));
    check(MatAssemblyEnd(a, MAT_FINAL_ASSEMBLY));
    const double last = 1. - std::ldexp(1., -27);
    auto x = from_values({1., 1., 1., last});
    auto b = from_values({0., 1., 1., last});
    auto r = duplicate(b);
    check(VecSet(r, 42.));
    const double relative = dot2_residual(a, b, x, r);
    const PetscScalar* values = nullptr;
    check(VecGetArrayRead(r, &values));
    // Exact rows: cancellation leaves -1; (1+2^-27)(1-2^-27)=1-2^-54.
    // Absolute tolerances 1e-15 and 2^-100 retain both compensation terms.
    const bool sums = std::abs(values[0] + 1.) <= 1e-15;
    const bool products = std::abs(values[1] - std::ldexp(1., -54)) <= std::ldexp(1., -100);
    const bool zeros = std::abs(values[2]) <= 1e-15 && std::abs(values[3]) <= 1e-15;
    check(VecRestoreArrayRead(r, &values));
    require(sums && products && zeros && std::isfinite(relative),
            "Dot2 residual lost addition/product compensation or failed to write every row",
            5);
}
Vector a_reference(KSP lu, const AssembledSystem& s) {
    check(KSPSetOperators(lu, s.a, s.a));
    configure_lu(lu, false);
    check(KSPSetUp(lu), 3);
    auto x = duplicate(s.b);
    check(VecSet(x, 0.));
    check(KSPSolve(lu, s.b, x), 3);
    auto r = duplicate(s.b), correction = duplicate(s.b);
    // A rounded double residual can already pass while the LU reference still
    // loses forward accuracy. Refine before using it for the R1/R2/PV checks.
    for (int step = 0; step < 3; ++step) {
        dot2_residual(s.a, s.b, x, r);
        check(KSPSolve(lu, r, correction), 3);
        check(VecAXPY(x, 1., correction));
    }
    return x;
}
void selftest_a_reference() {
    // In exact arithmetic the second component is (3*b1-1)/(3*a11-1).
    // A double residual can vanish although LU cancellation loses this component.
    mfem::SparseMatrix a(2);
    a.Add(0, 0, 3.);
    a.Add(0, 1, 1.);
    a.Add(1, 0, 1.);
    a.Add(1, 1, 1. / 3. + std::ldexp(1., -26));
    a.Finalize();
    AssembledSystem system;
    system.a = copy_csr(a);
    system.b = from_values({1., 1. / 3.});
    auto expected = from_values({0x1.5555555c71c72p-2, -0x1.5555555c71c72p-30});
    Solver lu;
    check(KSPCreate(PETSC_COMM_SELF, lu.out()));
    auto x = a_reference(lu, system);
    require(relative_difference(x, expected) <= 1e-14,
            "A LU reference lost cancellation accuracy without refinement",
            5);
}
struct BReference {
    Vector x;
    double last_correction = 0, r1 = 0, pv_exact = 0, kappa = 0;
    double setup_seconds = 0, solve_seconds = 0, relative = 0;
};
BReference b_reference(KSP lu, AssembledSystem& s, const Geometry& g) {
    BReference ref;
    ref.x = duplicate(s.b);
    auto r = duplicate(s.b), correction = duplicate(s.b);
    check(VecSet(ref.x, 0.));
    const auto start = Clock::now();
    check(KSPSetOperators(lu, s.a, s.a));
    configure_lu(lu, false);
    check(KSPSetUp(lu), 3);
    ref.setup_seconds = seconds(start);
    s.checkpoints["pc_setup"] = memory_usage();
    const auto solve_start = Clock::now();
    check(KSPSolve(lu, s.b, ref.x), 3);
    for (int step = 0; step < 3; ++step) {
        dot2_residual(s.a, s.b, ref.x, r);
        check(KSPSolve(lu, r, correction), 3);
        check(VecAXPY(ref.x, 1., correction));
        ref.last_correction = norm(correction, NORM_INFINITY) / norm(ref.x, NORM_INFINITY);
    }
    ref.solve_seconds = seconds(solve_start);
    ref.relative = true_residual(s.a, s.b, ref.x, r);
    ref.r1 = relative_difference(ref.x, s.analytic);
    const double exact_pv = pv(s.analytic, g);
    ref.pv_exact = std::abs(pv(ref.x, g) - exact_pv) / std::abs(exact_pv);
    double anorm = 0;
    check(MatNorm(s.a, NORM_INFINITY, &anorm));
    ref.kappa = anorm * inverse_norm_estimate(lu, rows(s.a), s.essential);
    s.checkpoints["solve"] = memory_usage();
    return ref;
}
Json ir_entry(int step,
              int iterations,
              int cumulative,
              AssembledSystem& s,
              Vec x,
              Vec reference,
              const Geometry& g) {
    auto r = duplicate(s.b);
    Json row;
    row["step"] = step;
    row["ksp_iterations"] = iterations;
    row["iterations"] = cumulative;
    row["true_rel_residual"] = true_residual(s.a, s.b, x, r);
    double anorm = 0;
    check(MatNorm(s.a, NORM_INFINITY, &anorm));
    row["omega_inf"] =
        norm(r, NORM_INFINITY) / (anorm * norm(x, NORM_INFINITY) + norm(s.b, NORM_INFINITY));
    row["true_rel_residual_dot2"] = dot2_residual(s.a, s.b, x, r);
    row["r1_max_rel_err"] = relative_difference(x, s.analytic);
    row["pv_rel_err_exact"] = std::abs(pv(x, g) - pv(s.analytic, g)) / std::abs(pv(s.analytic, g));
    row["r2_max_rel_diff"] = relative_difference(x, reference);
    row["r2_pv_rel_diff"] = std::abs(pv(x, g) - pv(reference, g)) / std::abs(pv(reference, g));
    return row;
}
double work_unit(Mat a, Vec x) {
    auto y = duplicate(x);
    for (int i = 0; i < 3; ++i)
        check(MatMult(a, x, y));
    std::array<double, 20> times{};
    for (double& time : times) {
        const auto start = Clock::now();
        check(MatMult(a, x, y));
        time = seconds(start);
    }
    std::sort(times.begin(), times.end());
    return (times[9] + times[10]) / 2;
}
Json bytes(double count, double dofs) {
    return Json::Object{{"bytes", count}, {"bytes_per_dof", count / dofs}};
}
double matrix_formula(Mat a) {
    PetscBool baij = PETSC_FALSE;
    check(PetscObjectTypeCompare(reinterpret_cast<PetscObject>(a), MATSEQBAIJ, &baij));
    const double n = rows(a), nnz = info(a).nz_used;
    // MatGetInfo(BAIJ).nz_used is scalar nonzeros, not the number of dense blocks.
    // The reporting formula fixes CSR indices at 4 bytes, regardless of PetscInt.
    return baij ? (nnz / 9) * (9 * 8 + 4) + (n / 3 + 1) * 4 : nnz * (8 + 4) + (n + 1) * 4;
}
void memory_report(Json& memory, Hierarchy& h, AssembledSystem& s, const Config& c) {
    const double n = rows(s.a);
    memory["mfem_sparse"] = bytes(s.mfem_bytes, n);
    memory["petsc_fine"] = bytes(info(s.a).memory, n);
    memory["petsc_fine"]["formula_bytes"] = matrix_formula(s.a);
    memory["krylov"] = bytes(6 * 8 * n, n);
    memory["rss_checkpoints"] = s.checkpoints;
    for (const char* key : {"pc_levels", "pc_interp", "pc_coarse_factor"})
        memory[key] = nullptr;
    if (!h.real.empty()) {
        double matrices = 0, interpolation = 0;
        for (const auto& a : h.real)
            matrices += info(a).memory;
        for (const auto& p : h.transfers)
            interpolation += info(p).memory;
        memory["pc_levels"] = bytes(matrices, n);
        memory["pc_interp"] = bytes(interpolation, n);
        PC pc = nullptr;
        check(KSPGetPC(h.ksp, &pc));
        KSP coarse = nullptr;
        PC coarse_pc = nullptr;
        check(PCMGGetCoarseSolve(pc, &coarse));
        check(KSPGetPC(coarse, &coarse_pc));
        PetscBool is_lu = PETSC_FALSE;
        check(PetscObjectTypeCompare(reinterpret_cast<PetscObject>(coarse_pc), PCLU, &is_lu));
        double factor_bytes = 0;
        if (is_lu) {
            Mat factor = nullptr;
            check(PCFactorGetMatrix(coarse_pc, &factor));
            factor_bytes = info(factor).memory;
        }
        // GAMG's default serial coarse PC is BJACOBI with one LU sub-PC.
        PetscBool is_bj = PETSC_FALSE;
        check(PetscObjectTypeCompare(reinterpret_cast<PetscObject>(coarse_pc), PCBJACOBI, &is_bj));
        if (is_bj) {
            Index blocks = 0, first = 0;
            KSP* sub = nullptr;
            check(PCBJacobiGetSubKSP(coarse_pc, &blocks, &first, &sub));
            for (Index i = 0; i < blocks; ++i) {
                PC subpc = nullptr;
                Mat factor = nullptr;
                check(KSPGetPC(sub[i], &subpc));
                check(PCFactorGetMatrix(subpc, &factor));
                factor_bytes += info(factor).memory;
            }
        }
        memory["pc_coarse_factor"] = bytes(factor_bytes, n);
    }
    if (c.method == "lu") {
        PC pc = nullptr;
        Mat factor = nullptr;
        check(KSPGetPC(h.ksp, &pc));
        check(PCFactorGetMatrix(pc, &factor));
        memory["pc_coarse_factor"] = bytes(info(factor).memory, n);
    }
}
struct EventData {
    double calls = 0, seconds = 0;
};
using EventSnapshot = std::vector<std::array<EventData, 3>>;
EventSnapshot snapshot(const Hierarchy& h) {
    EventSnapshot result(h.real.size());
    PetscLogStage stage = -1;
    check(PetscLogStageGetId("MG Apply", &stage));
    if (stage < 0)
        return result;
    for (std::size_t l = 0; l < result.size(); ++l) {
        for (int kind = 0; kind < 3; ++kind) {
            if (l == 0 && kind != 0)
                continue;
            const std::array<const char*, 3> names{
                "MGSmooth Level ", "MGResid Level ", "MGInterp Level "};
            const std::string name = std::string(names[kind]) + std::to_string(l);
            PetscLogEvent event = -1;
            check(PetscLogEventGetId(name.c_str(), &event));
            if (event < 0)
                continue;
            PetscEventPerfInfo perf{};
            check(PetscLogEventGetPerfInfo(stage, event, &perf));
            result[l][kind] = {static_cast<double>(perf.count), perf.time};
        }
    }
    return result;
}
Json level_report(const Hierarchy& h,
                  const Config& c,
                  const EventSnapshot& before,
                  const EventSnapshot& after) {
    if (c.untimed() || h.real.empty())
        return nullptr;
    Json::Array levels;
    for (std::size_t l = 0; l < h.real.size(); ++l) {
        Json row;
        row["level"] = static_cast<int>(l);
        row["n_rows"] = rows(h.real[l]);
        row["nnz"] = static_cast<long long>(info(h.real[l]).nz_used);
        for (const char* key : {"smooth_calls",
                                "smooth_matmult_calls",
                                "smooth_seconds",
                                "residual_calls",
                                "residual_seconds",
                                "restrict_calls",
                                "restrict_seconds",
                                "interp_calls",
                                "interp_seconds",
                                "interp_restrict_calls",
                                "interp_restrict_seconds",
                                "coarse_solve_calls",
                                "coarse_solve_seconds"})
            row[key] = nullptr;
        if (c.highar()) {
            PC pc = nullptr;
            KSP sub = nullptr;
            Index iterations = 0;
            check(KSPGetPC(h.ksp, &pc));
            if (l == 0)
                check(PCMGGetCoarseSolve(pc, &sub));
            else
                check(PCMGGetSmoother(pc, static_cast<Index>(l), &sub));
            check(KSPGetTotalIterations(sub, &iterations));
            if (l == 0)
                row["coarse_solve_calls"] = iterations;
            else
                row["smooth_calls"] = iterations / 2; // component default Chebyshev degree
        } else if (c.method == "pmg_colagg") {
            const auto& count = h.counts.levels[l];
            row["smooth_calls"] = count.smooth.calls;
            row["smooth_matmult_calls"] = count.smooth_matmult;
            row["smooth_seconds"] = count.smooth.seconds;
            row["residual_calls"] = count.residual.calls;
            row["residual_seconds"] = count.residual.seconds;
            if (l > 0) {
                row["restrict_calls"] = count.restrict_op.calls;
                row["restrict_seconds"] = count.restrict_op.seconds;
                row["interp_calls"] = count.interp.calls;
                row["interp_seconds"] = count.interp.seconds;
            }
            if (l == 0) {
                row["coarse_solve_calls"] = count.coarse.calls;
                row["coarse_solve_seconds"] = count.coarse.seconds;
            }
        } else if (l < before.size() && l < after.size()) {
            const auto smooth_calls =
                static_cast<long long>(after[l][0].calls - before[l][0].calls);
            const double smooth_time = after[l][0].seconds - before[l][0].seconds;
            if (l == 0) {
                row["coarse_solve_calls"] = smooth_calls;
                row["coarse_solve_seconds"] = smooth_time;
                row["smooth_calls"] = 0;
                row["smooth_seconds"] = 0.;
                row["residual_calls"] = 0;
                row["residual_seconds"] = 0.;
            } else {
                row["smooth_calls"] = smooth_calls;
                row["smooth_seconds"] = smooth_time;
                row["residual_calls"] =
                    static_cast<long long>(after[l][1].calls - before[l][1].calls);
                row["residual_seconds"] = after[l][1].seconds - before[l][1].seconds;
                row["interp_restrict_calls"] =
                    static_cast<long long>(after[l][2].calls - before[l][2].calls);
                row["interp_restrict_seconds"] = after[l][2].seconds - before[l][2].seconds;
            }
        }
        levels.push_back(std::move(row));
    }
    return levels;
}
Json initial_record(const Config& c) {
    Json out;
    std::istringstream keys(
        "group method variant format floor_diagnostic nx ny kz ar e_ratio n_dof nnz iterations "
        "restarts converged ksp_reason true_rel_residual omega_inf a_norm_inf x_norm_inf "
        "b_norm_inf digits floor_measured_min floor_last20_min floor_last20_max "
        "x_iterate_max_norm_inf floor_theory floor_kappa_bound kappa_inf_est kappa_u setup_seconds "
        "solve_seconds wu_seconds wu_per_digit setup_wu peak_rss_mib operator_complexity "
        "energy_err_exact energy_err_hs_estimate colagg_rank_deficient_aggregates coarse_n "
        "coarse_nnz coarse_columns coarse_factor_nnz coarse_factor_bytes coarse_factor_seconds "
        "outer_matmult_calls outer_matmult_seconds fine_matmult_calls fine_matmult_seconds "
        "level_stats_source level_stats memory r1_max_rel_err r2_max_rel_diff r2_pv_rel_diff "
        "correct gate_role record_only_reason pv_rel_err_exact lu_ref_r1_max_rel_err "
        "lu_ref_pv_rel_err lu_ref_last_correction_rel true_rel_residual_dot2 ir_steps ir_log "
        "gate_a1 gate_b gate_c error");
    for (std::string key; keys >> key;)
        out[key] = nullptr;
    out["group"] = c.group;
    out["method"] = c.method;
    out["variant"] = c.variant.empty() ? Json() : Json(c.variant);
    out["format"] = c.format;
    out["floor_diagnostic"] = c.diagnostic;
    out["nx"] = c.nx;
    out["ny"] = c.ny;
    out["kz"] = c.kz;
    out["ar"] = c.ar;
    out["e_ratio"] = c.ratio;
    out["converged"] = false;
    out["correct"] = false;
    if (!c.untimed()) {
        std::string reason;
        if (c.group == "B") {
            if (c.method == "lu")
                reason = "m3ls-u-20261205-063-lu-b";
            else if (c.variant == "colgmg_highar")
                reason = "m3ls-u-20261205-063-colgmg-highar-b";
            else if (c.variant == "pbj")
                reason = "zhiwei-20261205-pbj-b";
        }
        out["gate_role"] = reason.empty() ? "gate" : "record_only";
        if (!reason.empty())
            out["record_only_reason"] = reason;
    }
    if (c.group == "B" && !c.highar())
        out["correct"] = nullptr;
    out["gate_a1"] = false;
    out["gate_b"] = false;
    out["iterations"] = 0;
    out["restarts"] = 0;
    out["ksp_reason"] = 0;
    if (c.method == "pmg_colagg")
        out["level_stats_source"] = c.highar() ? "ksp_totalits" : "wrapped";
    if (c.method == "gamg" || c.method == "gamg_tuned")
        out["level_stats_source"] = "pc_mg_log";
    return out;
}
void write_result(const Config& c, const Json& out) {
    std::ofstream stream(c.json);
    require(stream.good(), "cannot write --json " + c.json);
    out.write(stream);
    stream << '\n';
    require(stream.good(), "failed writing --json " + c.json);
}
int run_configured(const Config& c, Json& out) {
    AssembledSystem system;
    Observation observation;
    Hierarchy hierarchy;
    try {
        Geometry geometry(c);
        system = assemble(geometry, c);
        diagnostic_options(c, geometry, system.essential);
        auto x = duplicate(system.b);
        observation.a = system.a;
        observation.b = system.b;
        observation.bnorm = norm(system.b, NORM_2);
        observation.diagnostic = c.diagnostic;
        observation.cg = c.method != "lu";
        observation.residual = duplicate(system.b);
        observation.solution = duplicate(system.b);
        const bool highar = c.highar();
        const bool ir = c.variant == "colgmg_highar_ir";
        chipcae::fem::detail::ColgmgHighArRecord component;
        const bool gamg = c.method == "gamg" || c.method == "gamg_tuned";
        EventSnapshot before, after;
        RunResult result;
        double setup = 0;
        BReference b_ref;
        if (c.b_reference()) {
            Solver lu;
            check(KSPCreate(PETSC_COMM_SELF, lu.out()));
            b_ref = b_reference(lu, system, geometry);
            out["lu_ref_r1_max_rel_err"] = b_ref.r1;
            out["lu_ref_pv_rel_err"] = b_ref.pv_exact;
            out["lu_ref_last_correction_rel"] = b_ref.last_correction;
            out["kappa_inf_est"] = b_ref.kappa;
            out["kappa_u"] = std::ldexp(b_ref.kappa, -53);
            require(std::isfinite(b_ref.last_correction) && b_ref.last_correction <= 1e-8 &&
                        std::isfinite(b_ref.relative) && b_ref.relative <= tolerance,
                    "reference invalid: B LU third correction or double true residual exceeds gate",
                    5);
            if (c.method == "lu")
                hierarchy.ksp = std::move(lu);
            // For whole-column runs lu and its factors are destroyed here,
            // before constructing the component hierarchy. Only x_LU* remains.
        }
        if (highar) {
            system.checkpoints["pc_setup"] = nullptr;
            using namespace chipcae::fem::detail;
            ColgmgHighArInput input;
            input.A = system.a;
            const auto nodes = geometry.l2.scalar.size();
            input.column_id.resize(nodes);
            input.x.resize(nodes);
            input.y.resize(nodes);
            input.z.resize(nodes);
            // Lattice slots and MFEM node ids differ. The component arrays are
            // indexed by the latter, matching the actual byVDIM matrix rows.
            for (std::size_t slot = 0; slot < nodes; ++slot) {
                const auto node = static_cast<std::size_t>(geometry.l2.scalar[slot]);
                input.column_id[node] = static_cast<int>(
                    slot % static_cast<std::size_t>((2 * c.nx + 1) * (2 * c.ny + 1)));
                input.x[node] = geometry.l2.xyz[slot][0];
                input.y[node] = geometry.l2.xyz[slot][1];
                input.z[node] = geometry.l2.xyz[slot][2];
                for (int d = 0; d < 3; ++d)
                    require(geometry.l2.vdof[slot][d] == 3 * static_cast<int>(node) + d,
                            "colgmg_highar requires interleaved byVDIM",
                            4);
            }
            input.essential_dofs.assign(system.essential.begin(), system.essential.end());
            check(KSPCreate(PETSC_COMM_SELF, hierarchy.ksp.out()));
            check(KSPMonitorSet(hierarchy.ksp, monitor, &observation, nullptr));
            // The component owns setup. Its first outer pre-solve callback is
            // the public-API boundary at which setup memory can be sampled.
            check(KSPSetPreSolve(
                hierarchy.ksp,
                [](KSP, Vec, Vec, void* context) -> PetscErrorCode {
                    auto& checkpoint = *static_cast<Json*>(context);
                    if (std::holds_alternative<std::nullptr_t>(checkpoint.value)) {
                        PetscLogDouble usage = 0;
                        PetscCall(PetscMemoryGetCurrentUsage(&usage));
                        checkpoint = usage;
                    }
                    return PETSC_SUCCESS;
                },
                &system.checkpoints["pc_setup"]));
            try {
                component = solve_colgmg_highar(hierarchy.ksp, system.b, x, input);
            } catch (const ColgmgHighArUnsupported& error) {
                throw Failure(4, error.what());
            } catch (const std::exception& error) {
                throw Failure(3, error.what());
            }
            auto residual = duplicate(system.b);
            const double relative = true_residual(system.a, system.b, x, residual);
            std::cerr << std::setprecision(17)
                      << "colgmg_highar record true_rel_residual=" << component.true_rel_residual
                      << "; driver true_rel_residual=" << relative
                      << "; E_count=" << component.e_count << '\n';
            if (std::abs(relative - component.true_rel_residual) >
                1e-3 * std::max(std::abs(relative), std::abs(component.true_rel_residual)))
                std::cerr << "colgmg_highar residual discrepancy exceeds 1e-3\n";
            result = {static_cast<int>(component.iterations),
                      static_cast<int>(component.restarts),
                      component.ksp_reason,
                      component.ksp_reason > 0 && std::isfinite(relative) &&
                          relative <= tolerance && component.iterations <= budget,
                      component.solve_seconds,
                      relative};
            setup = component.setup_seconds;
            hierarchy.coarse_factor_seconds = component.coarse_factor_seconds;
            // Keep references only for reporting; never reconfigure the component.
            PC pc = nullptr;
            KSP coarse = nullptr;
            Mat coarse_a = nullptr, interpolation = nullptr;
            check(KSPGetPC(hierarchy.ksp, &pc));
            check(PCMGGetCoarseSolve(pc, &coarse));
            check(KSPGetOperators(coarse, &coarse_a, nullptr));
            check(PCMGGetInterpolation(pc, 1, &interpolation));
            auto retain = [](Mat a) {
                Matrix copy;
                check(PetscObjectReference(reinterpret_cast<PetscObject>(a)));
                *copy.out() = a;
                return copy;
            };
            hierarchy.real.push_back(retain(coarse_a));
            hierarchy.real.push_back(retain(system.a));
            hierarchy.transfers.push_back(retain(interpolation));
        } else if (c.group == "B" && c.method == "lu") {
            check(VecCopy(b_ref.x, x));
            result = {4,
                      0,
                      static_cast<int>(KSP_CONVERGED_ITS),
                      true,
                      b_ref.solve_seconds,
                      b_ref.relative};
            setup = b_ref.setup_seconds;
        } else {
            const auto start = Clock::now();
            build_hierarchy(hierarchy, system, geometry, c);
            setup = seconds(start);
            system.checkpoints["pc_setup"] = memory_usage();
            check(KSPMonitorSet(hierarchy.ksp, monitor, &observation, nullptr));
            if (gamg)
                before = snapshot(hierarchy);
            result = guarded_solve(hierarchy, system, x, c);
        }
        if (ir) {
            Json::Array log;
            log.push_back(
                ir_entry(0, result.iterations, result.iterations, system, x, b_ref.x, geometry));
            int steps = 0;
            auto r = duplicate(system.b), correction = duplicate(system.b);
            // Never stop early based on R1, R2, PV or either residual value.
            for (int step = 1; step <= 3 && result.reason > 0 && result.iterations < budget;
                 ++step) {
                dot2_residual(system.a, system.b, x, r);
                check(VecSet(correction, 0.));
                check(KSPSetInitialGuessNonzero(hierarchy.ksp, PETSC_FALSE));
                check(KSPSetTolerances(
                    hierarchy.ksp, tolerance, 0., PETSC_DEFAULT, budget - result.iterations));
                const auto start = Clock::now();
                check(KSPSolve(hierarchy.ksp, r, correction));
                result.solve_seconds += seconds(start);
                Index its = 0;
                KSPConvergedReason reason;
                check(KSPGetIterationNumber(hierarchy.ksp, &its));
                check(KSPGetConvergedReason(hierarchy.ksp, &reason));
                result.iterations += static_cast<int>(its);
                result.reason = static_cast<int>(reason);
                check(VecAXPY(x, 1., correction));
                steps = step;
                log.push_back(ir_entry(
                    step, static_cast<int>(its), result.iterations, system, x, b_ref.x, geometry));
            }
            result.relative = true_residual(system.a, system.b, x, r);
            result.converged = result.reason > 0 && std::isfinite(result.relative) &&
                               result.relative <= tolerance && result.iterations <= budget;
            out["ir_steps"] = steps;
            out["ir_log"] = log;
            out["true_rel_residual_dot2"] = dot2_residual(system.a, system.b, x, r);
        }
        if (c.diagnostic || result.reason == KSP_DIVERGED_PC_FAILED)
            check(KSPView(hierarchy.ksp, PETSC_VIEWER_STDOUT_SELF));
        if (result.reason == KSP_DIVERGED_PC_FAILED) {
            PC pc = nullptr;
            check(KSPGetPC(hierarchy.ksp, &pc));
            std::ostringstream failure;
            failure << "PETSc preconditioner setup failed";
            for (std::size_t l = 0; l < hierarchy.real.size(); ++l) {
                KSP sub = nullptr;
                PC subpc = nullptr;
                PCFailedReason why = PC_NOERROR;
                check(PCMGGetSmoother(pc, static_cast<Index>(l), &sub));
                check(KSPGetPC(sub, &subpc));
                check(PCGetFailedReason(subpc, &why));
                if (why != PC_NOERROR)
                    failure << "; level=" << l << " PCFailedReason=" << PCFailedReasons[why];
            }
            out["error"] = failure.str();
            std::cerr << failure.str() << '\n';
        }
        if (gamg)
            after = snapshot(hierarchy);
        system.checkpoints["solve"] = memory_usage();
        const double wu = highar && !ir ? component.wu_seconds
                          : c.untimed() ? 0
                                        : work_unit(system.a, x);
        out["n_dof"] = rows(system.a);
        out["nnz"] = static_cast<long long>(info(system.a).nz_used);
        out["iterations"] = result.iterations;
        out["restarts"] = result.restarts;
        out["ksp_reason"] = result.reason;
        out["converged"] = result.converged;
        out["gate_a1"] = result.converged;
        out["true_rel_residual"] = result.relative;
        double anorm = 0;
        check(MatNorm(system.a, NORM_INFINITY, &anorm));
        const double xnorm = norm(x, NORM_INFINITY), bnorm = norm(system.b, NORM_INFINITY);
        auto r = duplicate(system.b);
        true_residual(system.a, system.b, x, r);
        out["a_norm_inf"] = anorm;
        out["x_norm_inf"] = xnorm;
        out["b_norm_inf"] = bnorm;
        out["omega_inf"] =
            highar && !ir ? component.omega_inf : norm(r, NORM_INFINITY) / (anorm * xnorm + bnorm);
        if (highar)
            out["floor_theory"] = component.floor_theory;
        const double digits = result.relative > 0 ? -std::log10(result.relative) : 0;
        out["digits"] = digits;
        if (!c.untimed()) {
            out["setup_seconds"] = setup;
            out["solve_seconds"] = result.solve_seconds;
            out["wu_seconds"] = wu;
            out["setup_wu"] = setup / wu;
            if (result.converged && c.method != "lu") {
                const double effort =
                    highar && !ir ? component.wu_per_digit : result.solve_seconds / (wu * digits);
                out["wu_per_digit"] = effort;
                out["gate_c"] = effort <= 15;
            }
        }
        out["level_stats"] = level_report(hierarchy, c, before, after);
        if (c.method != "lu" && !c.untimed() && !highar) {
            out["outer_matmult_calls"] = hierarchy.counts.outer.calls;
            out["outer_matmult_seconds"] = hierarchy.counts.outer.seconds;
            out["fine_matmult_calls"] = hierarchy.counts.fine.calls;
            out["fine_matmult_seconds"] = hierarchy.counts.fine.seconds;
        }
        if (!hierarchy.real.empty()) {
            double total_nnz = 0;
            for (const auto& a : hierarchy.real)
                total_nnz += info(a).nz_used;
            out["operator_complexity"] = total_nnz / info(system.a).nz_used;
        }
        if (c.method == "pmg_colagg") {
            out["colagg_rank_deficient_aggregates"] = highar ? Json() : Json(hierarchy.singletons);
            out["coarse_n"] = highar ? component.coarse_n : rows(hierarchy.real[0]);
            out["coarse_nnz"] = highar ? static_cast<long long>(component.coarse_nnz)
                                       : static_cast<long long>(info(hierarchy.real[0]).nz_used);
            out["coarse_columns"] =
                highar ? (2 * c.nx + 1) * (2 * c.ny + 1) : (c.nx + 1) * (c.ny + 1);
            PC pc = nullptr, coarse_pc = nullptr;
            KSP coarse = nullptr;
            Mat factor = nullptr;
            check(KSPGetPC(hierarchy.ksp, &pc));
            check(PCMGGetCoarseSolve(pc, &coarse));
            check(KSPGetPC(coarse, &coarse_pc));
            check(PCFactorGetMatrix(coarse_pc, &factor));
            out["coarse_factor_nnz"] = highar ? static_cast<long long>(component.coarse_factor_nnz)
                                              : static_cast<long long>(info(factor).nz_used);
            out["coarse_factor_bytes"] = info(factor).memory;
            out["coarse_factor_seconds"] = hierarchy.coarse_factor_seconds;
        }
        memory_report(out["memory"], hierarchy, system, c);
        auto diff = duplicate(x), adiff = duplicate(x), analytic_action = duplicate(x);
        check(VecWAXPY(diff, -1., system.analytic, x));
        check(MatMult(system.a, diff, adiff));
        check(MatMult(system.a, system.analytic, analytic_action));
        PetscScalar energy = 0, denominator = 0;
        check(VecDot(diff, adiff, &energy));
        check(VecDot(system.analytic, analytic_action, &denominator));
        const double energy_scale = std::sqrt(std::max(0., PetscRealPart(denominator)));
        // std::max(0, NaN) returns 0: never turn a failed, nonfinite solve into
        // an apparent zero energy error. The serializer represents it as null.
        if (std::isfinite(PetscRealPart(energy)) && std::isfinite(energy_scale) && energy_scale > 0)
            out["energy_err_exact"] = std::sqrt(std::max(0., PetscRealPart(energy))) / energy_scale;
        if (observation.cg && observation.objectives.size() >= 5)
            out["energy_err_hs_estimate"] = std::sqrt(observation.hs_squared) / energy_scale;
        bool correct = result.converged;
        if (result.converged || (c.group == "B" && std::isfinite(result.relative))) {
            const double r1 = relative_difference(x, system.analytic);
            out["r1_max_rel_err"] = r1;
            out["pv_rel_err_exact"] = std::abs(pv(x, geometry) - pv(system.analytic, geometry)) /
                                      std::abs(pv(system.analytic, geometry));
            correct = c.group == "B" ? result.converged : std::isfinite(r1) && r1 <= 1e-6;
        }
        // Verification is deliberately outside setup and KSPSolve timings/counters.
        Solver reference;
        Vector ref_x;
        KSP lu = c.method == "lu" ? static_cast<KSP>(hierarchy.ksp) : nullptr;
        if (c.group == "A" && c.method != "lu") {
            check(KSPCreate(PETSC_COMM_SELF, reference.out()));
            ref_x = a_reference(reference, system);
            lu = reference;
            const double reference_r1 = relative_difference(ref_x, system.analytic);
            if (!std::isfinite(reference_r1) || reference_r1 > 1e-6) {
                // Keep the original preconditioner failure when no solution
                // was accepted; R2 is only compared for converged runs.
                if (result.converged)
                    out["error"] =
                        "reference invalid: LU failed R1; R1=" + std::to_string(reference_r1);
                correct = false;
            } else if (result.converged) {
                const double r2 = relative_difference(x, ref_x);
                const double reference_pv = pv(ref_x, geometry);
                const double pv_diff =
                    std::abs(pv(x, geometry) - reference_pv) / std::abs(reference_pv);
                out["r2_max_rel_diff"] = r2;
                out["r2_pv_rel_diff"] = pv_diff;
                correct = correct && r2 <= 1e-6 && pv_diff <= 1e-6;
            }
        }
        if (highar) {
            const double r2 = relative_difference(x, b_ref.x);
            const double pv_diff =
                std::abs(pv(x, geometry) - pv(b_ref.x, geometry)) / std::abs(pv(b_ref.x, geometry));
            out["r2_max_rel_diff"] = r2;
            out["r2_pv_rel_diff"] = pv_diff;
            correct = result.converged && std::isfinite(r2) && r2 <= 1e-6 &&
                      std::isfinite(pv_diff) && pv_diff <= 1e-6;
        }
        if (c.diagnostic && !observation.true_history.empty()) {
            const auto& v = observation.true_history;
            const auto tail =
                v.begin() + static_cast<std::ptrdiff_t>(v.size() > 20 ? v.size() - 20 : 0);
            out["floor_measured_min"] = *std::min_element(v.begin(), v.end());
            out["floor_last20_min"] = *std::min_element(tail, v.end());
            out["floor_last20_max"] = *std::max_element(tail, v.end());
            out["x_iterate_max_norm_inf"] = observation.max_x;
            out["floor_theory"] = std::ldexp(1., -53) * anorm * observation.max_x / bnorm;
            if (c.group == "A" && c.nx == 48 && c.ny == 16) {
                const double kappa = anorm * inverse_norm_estimate(lu, rows(system.a));
                out["kappa_inf_est"] = kappa;
                out["kappa_u"] = std::ldexp(kappa, -53);
                out["floor_kappa_bound"] = std::ldexp(1., -53) * kappa * observation.max_x / xnorm;
            }
        }
        out["correct"] = c.group == "B" && !highar ? Json() : Json(correct);
        const double peak = highar && !ir ? component.peak_rss_mib : peak_rss();
        out["peak_rss_mib"] = peak;
        out["gate_b"] = peak <= 15360;
        write_result(c, out);
        std::cout << c.method << ' ' << c.variant << " iterations=" << result.iterations
                  << " restarts=" << result.restarts << " true_rel=" << result.relative
                  << " correct=" << correct << '\n';
        return !result.converged ? 6 : (c.group == "B" && !highar) || correct ? 0 : 5;
    } catch (const Failure& error) {
        out["error"] = error.what();
        out["peak_rss_mib"] = peak_rss();
        // Setup may have built useful operators before failing. Capture each
        // available report independently without masking the original error.
        auto capture = [](auto&& report) {
            try {
                report();
            } catch (const Failure& detail) {
                std::cerr << "Failure diagnostics unavailable: " << detail.what() << '\n';
            }
        };
        if (system.a) {
            capture([&] {
                out["n_dof"] = rows(system.a);
                out["nnz"] = static_cast<long long>(info(system.a).nz_used);
                double anorm = 0;
                check(MatNorm(system.a, NORM_INFINITY, &anorm));
                out["a_norm_inf"] = anorm;
                out["b_norm_inf"] = norm(system.b, NORM_INFINITY);
            });
            if ((c.method == "gamg" || c.method == "gamg_tuned") && hierarchy.ksp) {
                if (hierarchy.real.empty())
                    capture([&] {
                        PC pc = nullptr;
                        check(KSPGetPC(hierarchy.ksp, &pc));
                        retain_gamg_levels(hierarchy, pc);
                    });
                if (std::holds_alternative<std::nullptr_t>(out["level_stats"].value))
                    capture([&] { out["level_stats"] = level_report(hierarchy, c, {}, {}); });
            }
            if (!hierarchy.real.empty())
                capture([&] {
                    double total_nnz = 0;
                    for (const auto& a : hierarchy.real)
                        total_nnz += info(a).nz_used;
                    out["operator_complexity"] = total_nnz / info(system.a).nz_used;
                });
            if (std::holds_alternative<std::nullptr_t>(out["memory"].value))
                capture([&] { memory_report(out["memory"], hierarchy, system, c); });
        }
        write_result(c, out);
        throw;
    }
}
int run(const Config& c) {
    fixed_options();
    Json out = initial_record(c);
    return run_configured(c, out);
}
void selftest_failure_record(bool diagnostic) {
    Config c;
    c.nx = 12;
    c.ny = 4;
    c.method = "gamg_tuned";
    c.variant = "t01";
    auto pattern = (std::filesystem::temp_directory_path() / "chipcae-ls-b2-json-XXXXXX").string();
    check(PetscMkdtemp(pattern.data()));
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    } cleanup{pattern};
    c.json = (cleanup.path / "result.json").string();
    if (diagnostic)
        c.diag_gamg = pattern;
    fixed_options();
    set_option("-mg_levels_ksp_error_if_not_converged", "true");
    Json out = initial_record(c);
    bool failed = false;
    std::string original_error;
    try {
        run_configured(c, out);
    } catch (const Failure& error) {
        require(error.code == 6 &&
                    std::string(error.what()).find("Zero pivot") != std::string::npos,
                "failure JSON must preserve the GAMG setup error and exit 6",
                5);
        original_error = error.what();
        failed = true;
    }
    check(PetscOptionsClearValue(nullptr, "-mg_levels_ksp_error_if_not_converged"));
    check(PetscInfoAllow(PETSC_FALSE));
    require(failed, "failure JSON fixture must return a GAMG setup error", 5);
    auto number = [](const Json& value) {
        const auto* result = std::get_if<double>(&value.value);
        return result ? *result : 0.;
    };
    std::ostringstream diagnostics;
    out.write(diagnostics);
    require(std::llround(number(out["n_dof"])) == 6075 && number(out["nnz"]) > 0 &&
                number(out["operator_complexity"]) > 1. && number(out["a_norm_inf"]) > 0 &&
                number(out["b_norm_inf"]) > 0 &&
                number(out["memory"]["petsc_fine"]["formula_bytes"]) > 0 &&
                // MatGetInfo may report zero bytes; distinguish that from unavailable data.
                std::holds_alternative<double>(out["memory"]["pc_levels"]["bytes"].value) &&
                std::holds_alternative<double>(out["memory"]["pc_interp"]["bytes"].value),
            "GAMG setup failure JSON lost hierarchy, size or operator diagnostics: " +
                diagnostics.str(),
            5);
    require(std::holds_alternative<std::nullptr_t>(out["solve_seconds"].value) &&
                !std::get<bool>(out["converged"].value) &&
                std::get<std::string>(out["error"].value) == original_error,
            "failed setup must retain null solve timing, failed convergence and its error",
            5);
    if (diagnostic) {
        require(std::holds_alternative<std::nullptr_t>(out["level_stats"].value),
                "untimed diagnostic must retain null level counters",
                5);
    } else {
        const auto* levels = std::get_if<Json::Array>(&out["level_stats"].value);
        require(levels && levels->size() > 1, "failed setup lost its level rows", 5);
        for (auto row : *levels)
            require(number(row["n_rows"]) > 0 && number(row["nnz"]) > 0 &&
                        std::holds_alternative<std::nullptr_t>(row["smooth_calls"].value) &&
                        std::holds_alternative<std::nullptr_t>(row["coarse_solve_calls"].value),
                    "failed setup must report level sizes without inventing solve counters",
                    5);
    }
    std::ifstream stream(c.json);
    std::ostringstream written, expected;
    written << stream.rdbuf();
    out.write(expected);
    expected << '\n';
    require(written.str() == expected.str(), "failure JSON did not serialize its diagnostics", 5);
}

} // namespace

int main(int argc, char** argv) {
    bool initialized = false;
    int code = 0;
    try {
        const auto c = parse(argc, argv);
        check(PetscInitializeNoArguments());
        initialized = true;
        chipcae::solve::detail::KokkosSession kokkos;
        check(PetscPushErrorHandler(PetscReturnErrorHandler, nullptr));
        code = c.selftest.empty() ? run(c) : selftest(c);
    } catch (const Failure& error) {
        std::cerr << error.what() << '\n';
        code = error.code;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        code = 2;
    }
    if (initialized)
        PetscFinalize();
    return code;
}
