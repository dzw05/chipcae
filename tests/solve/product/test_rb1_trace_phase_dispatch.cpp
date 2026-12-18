#include "chipcae/io/event_log.hpp"
#include "chipcae/io/vtkhdf_results_reader.hpp"
#include "copper_guard.hpp"
#include "fvm_pipeline.hpp"
#include "fvm_test_util.hpp"
#include "product_pipeline.hpp"
#include "vertical_mixing.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <jsoncons/json.hpp>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

namespace {
namespace app = chipcae::solve;
namespace mesh = chipcae::mesh;
namespace fv = chipcae::solvers::fvm;
using app::Material;
using fvm_test::take;
using Real = long double;
using Matrix = std::array<std::array<Real, 6>, 6>;

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

Real near(Real actual, Real expected, const std::string& field, Real tolerance) {
    if (expected == 0) {
        require(std::isfinite(actual) && std::abs(actual) <= 0, field + ": expected exact zero");
        return 0;
    }
    const Real scale = std::abs(expected);
    if (!std::isfinite(actual) || !std::isfinite(expected) ||
        std::abs(actual - expected) > tolerance * scale) {
        std::ostringstream message;
        message << std::setprecision(18) << field << ": actual=" << actual
                << " expected=" << expected
                << " relative error=" << std::abs(actual - expected) / scale;
        throw std::runtime_error(message.str());
    }
    return std::abs(actual - expected) / scale;
}

// Independent normal-block adjugate and diagonal shear inversion. No MFEM or mixing helpers.
Matrix inverse(const Matrix& a) {
    Matrix result{};
    const Real a00 = a[0][0], a01 = a[0][1], a02 = a[0][2];
    const Real a11 = a[1][1], a12 = a[1][2], a22 = a[2][2];
    const Real c00 = a11 * a22 - a12 * a12;
    const Real c01 = a02 * a12 - a01 * a22;
    const Real c02 = a01 * a12 - a02 * a11;
    const Real det = a00 * c00 + a01 * c01 + a02 * c02;
    require(std::isfinite(det) && det > 0, "normal block must have positive determinant");
    result[0][0] = c00 / det;
    result[0][1] = result[1][0] = c01 / det;
    result[0][2] = result[2][0] = c02 / det;
    result[1][1] = (a00 * a22 - a02 * a02) / det;
    result[1][2] = result[2][1] = (a01 * a02 - a00 * a12) / det;
    result[2][2] = (a00 * a11 - a01 * a01) / det;
    for (int d = 3; d < 6; ++d) {
        require(std::isfinite(a[d][d]) && a[d][d] > 0, "positive engineering shear diagonal");
        result[d][d] = 1 / a[d][d];
    }
    return result;
}

struct Phase {
    Real E, nu, alpha, k, G, K, kappa;
    explicit Phase(const Material& a)
        : E(a.E), nu(a.nu), alpha(a.alpha), k(a.k), G(E / (2 * (1 + nu))),
          K(E / (2 * (1 + nu) * (1 - 2 * nu))), kappa(E / (3 * (1 - 2 * nu))) {}
};

// Closed forms for Rayleigh/Maxwell Garnett, Hashin--Rosen,
// Hill/Hashin and Levin/Rosen--Hashin. K is plane-strain bulk; kappa is 3D bulk.
// Independence is arithmetic (long double and adjugate inversion); the implementation
// and this oracle share the same frozen formulas and their modelling assumptions.
struct Expected {
    Matrix C{};
    std::array<Real, 3> alpha{}, k{};
    Real Ez, Et, nuzt, nutz, nut, Gzt, Gt, Kt;
};

Expected oracle(const Material& matrix, const Material& inclusion, Real f) {
    const Phase m(matrix), i(inclusion);
    Expected e{};
    const Real den = f / m.K + (1 - f) / i.K + 1 / m.G;
    const Real dn = i.nu - m.nu;
    e.Ez = f * i.E + (1 - f) * m.E + 4 * f * (1 - f) * dn * dn / den;
    e.nuzt = f * i.nu + (1 - f) * m.nu + f * (1 - f) * dn * (1 / m.K - 1 / i.K) / den;
    e.Gzt = m.G * (m.G * (1 - f) + i.G * (1 + f)) / (m.G * (1 + f) + i.G * (1 - f));
    e.Kt = i.K == m.K ? m.K : m.K + f / (1 / (i.K - m.K) + (1 - f) / (m.K + m.G));
    e.Gt = i.G == m.G
               ? m.G
               : m.G + f / (1 / (i.G - m.G) + (1 - f) * (m.K + 2 * m.G) / (2 * m.G * (m.K + m.G)));
    const Real factor = 1 + 4 * e.Kt * e.nuzt * e.nuzt / e.Ez;
    e.Et = 4 * e.Kt * e.Gt / (e.Kt + factor * e.Gt);
    e.nut = (e.Kt - factor * e.Gt) / (e.Kt + factor * e.Gt);
    e.nutz = e.nuzt * e.Et / e.Ez;
    Matrix S{};
    S[0][0] = S[1][1] = 1 / e.Et;
    S[2][2] = 1 / e.Ez;
    S[0][1] = S[1][0] = -e.nut / e.Et;
    S[0][2] = S[2][0] = S[1][2] = S[2][1] = -e.nuzt / e.Ez;
    S[3][3] = S[4][4] = 1 / e.Gzt; // yz, xz engineering shear
    S[5][5] = 1 / e.Gt;            // xy engineering shear
    e.C = inverse(S);
    const Matrix recovered = inverse(e.C);
    const Real amean = f * i.alpha + (1 - f) * m.alpha;
    const Real diff = 1 / i.kappa - 1 / m.kappa;
    const Real meanS = (f / i.kappa + (1 - f) / m.kappa) / 3;
    for (int d = 0; d < 3; ++d) {
        const Real row = recovered[d][0] + recovered[d][1] + recovered[d][2];
        e.alpha[d] = std::abs(diff) <= 1e-12L * std::max(1 / i.kappa, 1 / m.kappa)
                         ? amean
                         : amean + 3 * (i.alpha - m.alpha) / diff * (row - meanS);
    }
    e.k[0] = e.k[1] = m.k * (i.k + m.k + f * (i.k - m.k)) / (i.k + m.k - f * (i.k - m.k));
    e.k[2] = f * i.k + (1 - f) * m.k;
    return e;
}

Matrix stiffness(const chipcae::solve::Constitutive& value) {
    Matrix a{};
    for (int r = 0; r < 6; ++r)
        for (int c = 0; c < 6; ++c)
            a[r][c] = value.C(r, c);
    return a;
}

void bytes(double actual, double expected, const std::string& field) {
    static_assert(sizeof(double) == 8);
    require(std::memcmp(&actual, &expected, sizeof(double)) == 0, field + ": bytes differ");
}

void endpoint(const Material& m, const Material& i, double f) {
    const auto actual = chipcae::solve::mixture_vertical(m, i, f);
    const auto legacy = chipcae::solve::mixture(m, i, f);
    double k[3]{}, old[3]{};
    chipcae::solve::copper_vertical_conductivity(m.k, i.k, f, k);
    chipcae::material::copper_laminate_conductivity(m.k, i.k, f, old);
    for (int r = 0; r < 6; ++r) {
        for (int c = 0; c < 6; ++c)
            bytes(actual.C(r, c), legacy.C(r, c), "C");
        if (r < 3) {
            bytes(actual.alpha[r], legacy.alpha[r], "alpha");
            bytes(k[r], old[r], "k");
        }
    }
}

Material matrix_phase() {
    // Synthetic FR4. The boxes() material table uses "synthetic" for the dielectric.
    Material m;
    m.id = "synthetic";
    m.E = 20e9;
    m.nu = .2;
    m.alpha = 14e-6;
    m.k = .3;
    return m;
}
Material copper_phase() {
    Material m;
    m.id = "copper";
    m.E = 110e9;
    m.nu = .34;
    m.alpha = 17e-6;
    m.k = 400;
    return m;
}
struct Fixture {
    mesh::HexMeshArrays arrays;
    app::RunInputs in;
    fv::FvGrid grid;
    explicit Fixture(std::vector<double> fractions = {.5}) {
        in.grid.nx = static_cast<mesh::Local>(fractions.size());
        arrays = fvm_test::boxes({fvm_test::uniform(in.grid.nx), {0, 1}, {0, 1, 2, 3}}, true);
        arrays.copper_layer_of_layer = {-1, 0, -1};
        arrays.copper_phi = std::move(fractions);
        in.materials = {{"synthetic", matrix_phase()}, {"copper", copper_phase()}};
        in.family = "fvm";
        in.linear.preconditioner = "gamg";
        in.stack.outline.box = {0, 0, 1, 1};
        in.grid.ny = 1;
        in.grid.ranks = 1;
        for (int l = 0; l < 3; ++l) {
            mesh::Layer layer;
            layer.name = "L" + std::to_string(l);
            layer.material = "synthetic";
            layer.body = "solid";
            layer.kind = "dielectric";
            layer.thickness = 1;
            if (l == 1) {
                layer.copper.emplace();
                layer.copper->metal = "copper";
                layer.copper->fraction = in.grid.nx == 1 ? arrays.copper_phi.front() : .5;
            }
            in.stack.layers.push_back(layer);
        }
        grid = take(fv::build_grid(arrays), "synthetic three-layer grid");
        require(grid.cv_volume.size() == 3 * arrays.copper_phi.size(),
                "one CV per layer and column");
    }
};
template <class F>
app::InputError input_error(F&& fn) {
    try {
        fn();
    } catch (const app::InputError& e) {
        return e;
    }
    throw std::runtime_error("expected InputError, input was accepted");
}
void require_invalid(const app::InputError& e) {
    require(e.code == chipcae::ErrorCode::INPUT_INVALID && e.code == 14,
            "expected INPUT_INVALID (14), got " + std::to_string(e.code) + ": " + e.what());
}
template <class F>
void invalid(F&& fn, const std::string& message = {}) {
    const auto e = input_error(fn);
    require_invalid(e);
    require(std::string(e.what()).find(message) != std::string::npos,
            "wrong diagnostic: " + std::string(e.what()));
}
struct Temporary {
    std::filesystem::path path;
    Temporary() {
        auto pattern = (std::filesystem::temp_directory_path() / "chipcae-rb1-XXXXXX").string();
        require(::mkdtemp(pattern.data()) != nullptr, "create temporary directory");
        path = pattern;
    }
    ~Temporary() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};
void legacy_rejection(const Fixture& f, const std::string& field) {
    const auto diagnostic =
        "layer L1 copper " + field + " not supported until solve-via-vertical-mixing";
    invalid([&] { app::detail::require_planar_metal_copper(f.in.stack.layers[1]); }, diagnostic);
}

struct FvmCase {
    Temporary temp;
    std::filesystem::path output = temp.path / "run";

    explicit FvmCase(app::RunInputs& in, bool mechanical = false) {
        in.thermal = !mechanical;
        in.T_ref = 300;
        in.case_path = temp.path / "case.yaml";
        in.stack_path = temp.path / "stackup.json";
        in.fields = {"layer_id", "elem_gid", "copper_fraction", "conductivity_diag"};
        std::ofstream yaml(in.case_path);
        if (mechanical) {
            yaml << "physics: [{id: mech, solver: " << in.family << ".solid, T_ref: 300}]\n";
            in.loads = {{"uniform_temperature", "", "rise", 300, 310}};
        } else {
            yaml << "physics: [{id: thermal, solver: fvm.conduction, mode: steady}]\n";
            in.loads = {{"fixed_temperature", "face:zmin", "cold", 0, 300},
                        {"fixed_temperature", "face:zmax", "hot", 0, 310}};
        }
        require(yaml.flush().good(), "write FVM case");

        // Positive cases reload this stack. Invalid inputs go directly to
        // run_fvm so the schema cannot mask a missing solver guard.
        using Json = jsoncons::json;
        auto stack = Json::parse(R"({"id":"synthetic","unit":"m",
                                     "symmetry":"none","package_type":"test","layers":[]})");
        stack["outline"]["box"] = in.stack.outline.box;
        if (!in.stack.outline.polygon.empty())
            stack["outline"]["polygon"] = in.stack.outline.polygon;
        for (const auto& layer : in.stack.layers) {
            Json item;
            item["thickness"] = layer.thickness;
            item["n_elem_min"] = layer.n_elem_min;
            item["grading"] = layer.grading;
            item["kind"] = layer.copper ? "Patterned" : "Explicit";
            item["name"] = layer.name;
            item["body"] = layer.body;
            item["material"] = layer.material;
            if (layer.copper) {
                const auto& c = *layer.copper;
                item["copper"]["role"] = c.role;
                item["copper"]["orientation"] = c.orientation;
                item["copper"]["metal"] = c.metal;
                item["copper"]["fraction"] = c.fraction.value();
            }
            stack["layers"].push_back(item);
        }
        std::ofstream metadata(in.stack_path);
        metadata << stack;
        require(metadata.flush().good(), "write FVM stack metadata");
    }

    mesh::StackModel load_stack() const {
        const auto schema =
            std::filesystem::path(__FILE__).parent_path() / "../../../schema/stack-0.2.schema.json";
        return take(mesh::load_stack(temp.path / "stackup.json", schema),
                    "load FVM stack metadata");
    }

    void no_results(int expected_code, bool mechanical = false) const {
        namespace io = chipcae::io;
        bool running = false, exited = false;
        for (const auto& event : io::EventLogReader(output / "events.bin").read_from(0)) {
            require(!std::holds_alternative<io::OutputAvailable>(event.payload),
                    "rejected FVM entry advertised a solve step");
            if (const auto* exit = std::get_if<io::KernelExit>(&event.payload)) {
                require(exit->exit_code == expected_code && exit->last_completed_window == 0,
                        "FVM rejection must report the input error and zero completed windows");
                exited = true;
            }
            if (const auto* state = std::get_if<io::State>(&event.payload))
                running |= state->value == io::State::Value::running;
        }
        require(exited, "missing FVM rejection exit event");
        // Even a mechanical-only run constructs the thermal problem before entering
        // the running state. Both old guards produce exactly the same diagnostic.
        if (mechanical)
            require(running, "thermal guard short-circuited the FVM mechanical probe");
        if (!std::filesystem::exists(output))
            return;
        for (const auto& file : std::filesystem::recursive_directory_iterator(output)) {
            if (!file.is_regular_file() || file.path() == output / "events.bin")
                continue;
            if (mechanical && file.path() == output / "stackup.json")
                continue;
            if (mechanical && file.path() == output / "manifest.json") {
                std::ifstream manifest(file.path());
                require(jsoncons::json::parse(manifest).at("steps").empty(),
                        "rejected FVM mechanical entry published a solve step");
                continue;
            }
            throw std::runtime_error("rejected FVM entry wrote " + file.path().string());
        }
    }
};

void mechanical_rejection(bool opening, bool omit_conductivity = false) {
    Fixture f;
    auto& copper = *f.in.stack.layers[1].copper;
    if (omit_conductivity)
        f.in.materials.at(copper.metal).k = 0;
    if (opening)
        copper.role = "opening";
    else
        copper.orientation = "vertical";
    const FvmCase run(f.in, true);
    const std::string field = opening ? "role opening" : "orientation vertical";
    invalid([&] { (void)app::run_fvm(f.in, run.output); },
            "layer L1 copper " + field + " not supported until solve-via-vertical-mixing");
    run.no_results(chipcae::ErrorCode::INPUT_INVALID, true);
}

void product_without_conductivity() {
    Fixture f;
    f.in.family = "fem_vem";
    auto& layers = f.in.stack.layers;
    layers[0].copper = layers[1].copper;
    layers[0].copper->role = "opening";
    layers[1].copper->orientation = "vertical";
    // The loader leaves k at zero for materials without a conductivity card
    // when a uniform temperature is prescribed.
    f.in.materials.at("copper").k = 0;
    f.in.materials.at("synthetic").k = 0;
    const FvmCase run(f.in, true);
    f.in.stack = run.load_stack();
    require(app::run_fvm(f.in, run.output) == 0, "mechanical-only product run failed");
    const chipcae::io::ResultsReader reader(run.output / "out" / "step-0.vtkhdf");
    const auto cells = reader.read_hex({"elem_gid", "U"});
    require(
        cells.elem_gid.size() == layers.size() && !cells.U.empty() &&
            std::all_of(cells.U.begin(), cells.U.end(), [](double u) { return std::isfinite(u); }),
        "mechanical-only product must publish finite displacements for all layers");
}

// FEM run() unconditionally finalizes PETSc. Fork before the parent initializes MPI,
// so this real entry probe cannot finalize the numerical suite's session.
bool fem_guard_subprocess(bool opening) {
    const auto pid = ::fork();
    require(pid >= 0, "fork FEM guard probe");
    if (pid == 0) {
        int status = 0;
        try {
            Fixture f;
            auto& copper = *f.in.stack.layers[1].copper;
            if (opening)
                copper.role = "opening";
            else
                copper.orientation = "vertical";
            f.in.family = "fem";
            f.in.linear.preconditioner = "direct";
            Temporary temp;
            f.in.stack_path = temp.path / "stackup.json";
            {
                std::ofstream out(f.in.stack_path);
                out << R"({"id":"synthetic-three-layer","layers":["L0","L1","L2"]})";
                require(out.flush().good(), "write FEM stack metadata");
            }
            f.in.case_path = temp.path / "case.yaml";
            {
                std::ofstream out(f.in.case_path);
                out << "physics: [{id: mech, solver: fem.solid}]\n";
                require(out.flush().good(), "write FEM case");
            }
            const std::string field = opening ? "role opening" : "orientation vertical";
            invalid([&] { (void)app::run(f.in, temp.path / "fem"); },
                    "layer L1 copper " + field + " not supported until solve-via-vertical-mixing");
            for (const auto& file : std::filesystem::recursive_directory_iterator(temp.path))
                require(!file.is_regular_file() || file.path().filename() == "case.yaml" ||
                            (file.path().filename() == "events.bin" ||
                             file.path().filename() == "stackup.json" ||
                             file.path().filename() == "manifest.json"),
                        "FEM rejection wrote solver results");
            // set_mesh() publishes metadata before the guard; no physical solve step exists.
            std::ifstream manifest(temp.path / "fem" / "manifest.json");
            const auto metadata = jsoncons::json::parse(manifest);
            require(metadata.at("steps").empty(), "rejected FEM entry published a solve step");
            const chipcae::io::EventLogReader events(temp.path / "fem" / "events.bin");
            for (const auto& event : events.read_from(0))
                require(!std::holds_alternative<chipcae::io::OutputAvailable>(event.payload),
                        "rejected FEM entry advertised a solve step");
        } catch (const std::exception& e) {
            std::cerr << "FEM entry probe: " << e.what() << std::endl;
            status = 1;
        }
        ::_exit(status);
    }
    int status = 0;
    require(::waitpid(pid, &status, 0) == pid, "wait for FEM entry probe");
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
// Independent #332 arithmetic, including engineering shear order and MFEM inversion.
app::Constitutive planar_reference(const Material& m, const Material& i, double f) {
    const double v = 1 - f, E = f * i.E + v * m.E, nu = f * i.nu + v * m.nu;
    const double gm = m.E / (2 * (1 + m.nu)), gi = i.E / (2 * (1 + i.nu));
    const double g = E / (2 * (1 + nu)), gz = 1 / (f / gi + v / gm);
    double p[9] = {E, E, E, nu, nu, nu, g, gz, gz};
    app::Constitutive result;
    if (f == 0 || f == 1) {
        const auto& a = f == 0 ? m : i;
        const double G = a.E / (2 * (1 + a.nu));
        const double endpoint_p[9] = {a.E, a.E, a.E, a.nu, a.nu, a.nu, G, G, G};
        std::copy_n(endpoint_p, 9, p);
        for (int d = 0; d < 3; ++d)
            result.alpha[d] = a.alpha;
    } else {
        const double mm = m.E / (1 - m.nu), mi = i.E / (1 - i.nu);
        result.alpha[0] = result.alpha[1] =
            (f * mi * i.alpha + v * mm * m.alpha) / (f * mi + v * mm);
        result.alpha[2] = (f * i.E * i.alpha + v * m.E * m.alpha) / E;
    }
    mfem::DenseMatrix s(6);
    s = 0.;
    for (int d = 0; d < 3; ++d)
        s(d, d) = 1 / p[d];
    s(0, 1) = s(1, 0) = -p[3] / p[0];
    s(0, 2) = s(2, 0) = -p[4] / p[0];
    s(1, 2) = s(2, 1) = -p[5] / p[1];
    s(3, 3) = 1 / p[8];
    s(4, 4) = 1 / p[7];
    s(5, 5) = 1 / p[6];
    mfem::DenseMatrixInverse inv(s);
    inv.GetInverseMatrix(result.C);
    return result;
}
void planar_bitwise_regression() {
    Fixture f({0, .25, .5, .75, 1});
    app::detail::require_planar_metal_copper(f.in.stack.layers[1]);
    const auto p = app::product::problem(f.in, f.arrays, nullptr, f.grid);
    require(p.cells.size() == 15, "all 15 product cells");
    std::set<std::size_t> parents;
    std::set<std::size_t> columns;
    bool isotropic = true;
    for (const auto& cell : p.cells) {
        const auto gid = static_cast<std::size_t>(cell.parent_elem_gid);
        require(gid < 15 && parents.insert(gid).second, "each product parent appears exactly once");
        require(f.grid.constituent_gid.at(f.grid.constituent_off.at(cell.source_cv)) ==
                    cell.parent_elem_gid,
                "parent/CV mapping");
        if (gid % 3 != 1) {
            require(!cell.material.C, "dielectric remains isotropic");
            bytes(cell.material.young, matrix_phase().E, "dielectric E");
            bytes(cell.material.poisson, matrix_phase().nu, "dielectric nu");
            bytes(cell.material.alpha, matrix_phase().alpha, "dielectric alpha");
            continue;
        }
        columns.insert(gid / 3);
        const double phi = f.arrays.copper_phi.at(gid / 3);
        const auto mix = app::mixture(matrix_phase(), copper_phase(), phi);
        const auto ref = planar_reference(matrix_phase(), copper_phase(), phi);
        require(cell.material.C.has_value(), "copper has tensor");
        for (int r = 0; r < 6; ++r)
            for (int c = 0; c < 6; ++c) {
                bytes((*cell.material.C)[static_cast<std::size_t>(6 * r + c)],
                      mix.C(r, c),
                      "product C");
                bytes(mix.C(r, c), ref.C(r, c), "#332 C");
            }
        double k[3]{};
        chipcae::material::copper_laminate_conductivity(matrix_phase().k, copper_phase().k, phi, k);
        const double legacy = phi * copper_phase().k + (1 - phi) * matrix_phase().k;
        for (int d = 0; d < 3; ++d) {
            bytes(cell.material.alpha3[d], mix.alpha[d], "product alpha");
            bytes(mix.alpha[d], ref.alpha[d], "#332 alpha");
            bytes(k[d], legacy, "#332 conductivity");
        }
        bytes(k[0], k[1], "planar kx=ky");
        require(k[0] >= k[2], "planar kx>=kz");
        if (phi > 0 && phi < 1)
            isotropic = isotropic && std::memcmp(&k[0], &k[2], sizeof(double)) == 0;
    }
    require(columns.size() == 5, "all five copper fractions covered");
    // The revised brief freezes #332's isotropic single-layer conductivity arithmetic.
    require(isotropic, "planar intermediate fractions require bitwise kx == ky == kz");
}
void positive_definite(const Matrix& C) {
    Matrix L{};
    Real scale = 0;
    for (const auto& row : C)
        for (auto x : row) {
            require(std::isfinite(x), "finite stiffness");
            scale = std::max(scale, std::abs(x));
        }
    require(scale > 0, "nonzero stiffness");
    for (int r = 0; r < 6; ++r) {
        for (int c = 0; c < 6; ++c)
            require(std::abs(C[r][c] - C[c][r]) / scale <= 1e-14L, "symmetric stiffness");
        for (int c = 0; c <= r; ++c) {
            Real pivot = C[r][c] / scale;
            for (int d = 0; d < c; ++d)
                pivot -= L[r][d] * L[c][d];
            if (r == c) {
                require(pivot > 0, "positive normalized Cholesky pivot");
                L[r][c] = std::sqrt(pivot);
            } else
                L[r][c] = pivot / L[c][c];
        }
    }
}
void thermal_column(double phi) {
    // Isolate each column so its neighbors cannot introduce lateral heat flow.
    const Fixture column({phi});
    const auto& g = column.grid;
    const auto& a = column.arrays;
    const auto fractions = fv::copper_fraction(g, a);
    fv::ThermalProblem p;
    p.k.resize(3);
    p.q_vol.assign(3, 0);
    p.rtol = 1e-14;
    p.bcs = {fvm_test::dirichlet("face:zmin", 300), fvm_test::dirichlet("face:zmax", 310)};
    const auto m = matrix_phase(), i = copper_phase();
    std::array<bool, 3> seen{};
    for (std::size_t cv = 0; cv < 3; ++cv) {
        const auto layer = static_cast<std::size_t>(g.cv_layer.at(cv) - 1);
        require(!seen.at(layer), "one CV in each thermal layer");
        seen[layer] = true;
        bytes(fractions.at(cv), layer == 1 ? phi : 0., "column copper fraction");
        if (layer == 1)
            app::copper_vertical_conductivity(m.k, i.k, fractions[cv], p.k[cv].data());
        else
            p.k[cv] = {m.k, m.k, m.k};
    }
    const auto r = take(fv::solve_thermal(g, a, p, chipcae::Communicator::world()),
                        "1D vertical thermal solve");
    require(r.face_flux.size() == g.faces.size(), "one integrated flux per face");
    require(r.k_used.size() == p.k.size(), "one conductivity tensor per CV");
    for (std::size_t cv = 0; cv < p.k.size(); ++cv)
        for (int d = 0; d < 3; ++d)
            bytes(r.k_used[cv][d], p.k[cv][d], "FVM conductivity");

    // Three unit thicknesses. Derive the reference from the prescribed fraction alone.
    const Real f = phi, kz = f * i.k + (1 - f) * m.k;
    const Real resistance = 2.L / m.k + 1 / kz;
    const Real qref = 10 / resistance, keff = 3 / resistance;
    Real bottom = 0, top = 0, ab = 0, at = 0;
    for (std::size_t face = 0; face < g.faces.size(); ++face) {
        const auto& v = g.faces[face];
        if (v.hi >= 0)
            continue;
        if (v.side == 4) {
            bottom += r.face_flux[face];
            ab += v.area;
        }
        if (v.side == 5) {
            top -= r.face_flux[face];
            at += v.area;
        }
    }
    require(ab > 0 && at > 0, "both boundary areas");
    bottom /= ab;
    top /= at;
    const Real bottom_error = near(bottom, qref, "bottom analytic flux density", 1e-12L);
    const Real top_error = near(top, qref, "top analytic flux density", 1e-12L);
    const Real imbalance = std::abs(top - bottom) / std::abs(qref);
    require(imbalance <= 1e-12L, "1D flux conservation");
    const Real keff_error =
        near((top + bottom) * 3 / 20, keff, "series effective conductivity", 1e-12L);
    std::cout << "FVM phi=" << phi << " flux_imbalance_rel=" << imbalance
              << " max_boundary_flux_rel_error=" << std::max(bottom_error, top_error)
              << " keff_rel_error=" << keff_error << '\n';
}
void vertical_guard_and_independent_reference() {
    Fixture f({0., .15, .5, .85, 1.});
    f.in.stack.layers[1].copper->orientation = "vertical";
    legacy_rejection(f, "orientation vertical");
    const auto fractions = fv::copper_fraction(f.grid, f.arrays);
    const auto m = matrix_phase(), i = copper_phase();
    std::set<std::size_t> columns;
    Real max_C_error = 0, max_alpha_error = 0, max_k_error = 0;
    for (std::size_t cv = 0; cv < f.grid.cv_volume.size(); ++cv) {
        const auto gid = static_cast<std::size_t>(f.grid.cv_elem_gid.at(cv));
        if (gid % 3 != 1)
            continue;
        require(columns.insert(gid / 3).second, "one vertical copper CV per column");
        const double phi = fractions.at(cv);
        bytes(phi, f.arrays.copper_phi.at(gid / 3), "vertical copper fraction");
        const auto actual = app::mixture_vertical(m, i, phi);
        const auto C = stiffness(actual);
        positive_definite(C);
        if (phi == 0 || phi == 1)
            endpoint(m, i, phi);
        else {
            const auto expected = oracle(m, i, phi);
            double k[3]{};
            app::copper_vertical_conductivity(m.k, i.k, phi, k);
            for (int r = 0; r < 6; ++r) {
                for (int c = 0; c < 6; ++c)
                    max_C_error = std::max(max_C_error,
                                           near(C[r][c], expected.C[r][c], "vertical C", 1e-13L));
                if (r < 3) {
                    max_alpha_error =
                        std::max(max_alpha_error,
                                 near(actual.alpha[r], expected.alpha[r], "Levin alpha", 1e-13L));
                    max_k_error = std::max(
                        max_k_error, near(k[r], expected.k[r], "cylinder conductivity", 1e-13L));
                }
            }
            const auto S = inverse(C);
            require(1 / S[2][2] > 1 / S[0][0], "Ez>Ex");
            near(1 / S[0][0], 1 / S[1][1], "Ex=Ey", 1e-13L);
            require(k[2] > k[0], "kz>kx");
            bytes(k[0], k[1], "kx=ky");
        }
        thermal_column(phi);
    }
    require(columns.size() == 5, "all five vertical copper fractions covered");
    std::cout << "vertical max relative errors C=" << max_C_error << " alpha=" << max_alpha_error
              << " k=" << max_k_error << '\n';
}
void opening_guard_and_endpoint_switch() {
    auto m = matrix_phase(), mask = matrix_phase();
    mask.id = "soldermask";
    mask.E = 3e9;
    mask.nu = .3;
    mask.alpha = 50e-6;
    mask.k = .2;
    for (const auto* orientation : {"planar", "vertical"}) {
        Fixture f({0., 1.});
        f.in.materials.emplace(mask.id, mask);
        auto& copper = *f.in.stack.layers[1].copper;
        copper.metal = mask.id;
        copper.role = "opening";
        copper.orientation = orientation;
        legacy_rejection(f, "role opening");
    }
    for (double phi : {0., 1.}) {
        endpoint(m, mask, phi);
        const auto actual = app::mixture_vertical(m, mask, phi);
        const auto& phase = phi == 0 ? m : mask;
        const Real E = phase.E, n = phase.nu;
        const Real mu = E / (2 * (1 + n)), lambda = E * n / ((1 + n) * (1 - 2 * n));
        for (int r = 0; r < 6; ++r)
            for (int c = 0; c < 6; ++c) {
                const Real want =
                    r < 3 && c < 3 ? lambda + (r == c ? 2 * mu : 0) : (r == c ? mu : 0);
                near(actual.C(r, c), want, "pure isotropic C", 1e-14L);
            }
        double k[3]{};
        app::copper_vertical_conductivity(m.k, mask.k, phi, k);
        for (int d = 0; d < 3; ++d) {
            near(actual.alpha[d], phase.alpha, "pure CTE", 1e-14L);
            near(k[d], phase.k, "pure conductivity", 1e-14L);
        }
    }
}
enum class Entry { Planar, Vertical, Opening };

Material fixture_phase(const jsoncons::json& data) {
    Material m;
    m.id = data.at("id").as<std::string>();
    m.k = data.at("k").as<double>();
    m.E = data.at("E").as<double>();
    m.nu = data.at("nu").as<double>();
    m.alpha = data.at("alpha").as<double>();
    return m;
}

void check_component(double got, double reference, const std::string& field, bool exact, Real tol) {
    require(std::isfinite(got) && std::isfinite(reference), field + ": non-finite component");
    if (exact)
        bytes(got, reference, field);
    else
        near(got, reference, field, tol);
}

void check_product_tensor(const app::product::pf::Cell& cell,
                          const app::Constitutive& ref,
                          bool exact) {
    require(cell.material.C.has_value(), "mixed product cell has a stiffness tensor");
    for (int r = 0; r < 6; ++r)
        for (int c = 0; c < 6; ++c)
            check_component((*cell.material.C)[static_cast<std::size_t>(6 * r + c)],
                            ref.C(r, c),
                            "product C",
                            exact,
                            1e-12L);
    for (int d = 0; d < 3; ++d)
        check_component(cell.material.alpha3[d], ref.alpha[d], "product alpha3", exact, 1e-12L);
}

void product_values(const Fixture& f,
                    Entry entry,
                    const Material& base,
                    const Material& inclusion) {
    const auto p = app::product::problem(f.in, f.arrays, nullptr, f.grid);
    const auto count = 3 * f.arrays.copper_phi.size();
    std::set<std::size_t> parents;
    require(p.cells.size() == count, "one product cell per layer and column");
    for (const auto& cell : p.cells) {
        const auto gid = static_cast<std::size_t>(cell.parent_elem_gid);
        require(gid < count && parents.insert(gid).second, "unique product parent GID");
        if (gid % 3 != 1) {
            require(!cell.material.C, "dielectric has scalar material");
            bytes(cell.material.young, base.E, "dielectric E");
            bytes(cell.material.poisson, base.nu, "dielectric nu");
            bytes(cell.material.alpha, base.alpha, "dielectric alpha");
            continue;
        }
        const double phi = f.arrays.copper_phi.at(gid / 3);
        const bool vertical_interior = entry == Entry::Vertical && phi > 0 && phi < 1;
        const bool exact = entry != Entry::Opening && !vertical_interior;
        const auto ref = vertical_interior ? app::mixture_vertical(base, inclusion, phi)
                                           : app::mixture(base, inclusion, phi);
        check_product_tensor(cell, ref, exact);
    }
}

chipcae::io::ResultsPartition read_thermal_stack(app::RunInputs& in) {
    const FvmCase run(in);
    const auto count = in.stack.layers.size();
    in.stack = run.load_stack();
    require(app::run_fvm(in, run.output) == 0, "thermal-only run failed");
    const chipcae::io::ResultsReader reader(run.output / "out" / "step-0.vtkhdf");
    auto cells = reader.read_hex(in.fields);
    require(cells.elem_gid.size() == count && cells.layer_id.size() == count &&
                cells.copper_fraction.size() == count &&
                cells.conductivity_diag.size() == 3 * count,
            "one GID, layer, fraction and three conductivities per thermal cell");
    std::set<std::size_t> parents;
    for (std::size_t cell = 0; cell < count; ++cell) {
        const auto gid = static_cast<std::size_t>(cells.elem_gid[cell]);
        require(gid < count && parents.insert(gid).second, "unique thermal parent GID");
        require(static_cast<std::size_t>(cells.layer_id[cell]) == gid + 1, "thermal layer/GID");
    }
    return cells;
}

void thermal_values(Fixture& f, Entry entry, const Material& base, const Material& inclusion) {
    auto& in = f.in;
    const auto mixed = in.stack.layers.at(1);
    // The same layer has a different fraction in each column. Its scalar stack
    // fraction cannot substitute for the CV fraction during dispatch.
    const auto fractions = fv::copper_fraction(f.grid, f.arrays);
    std::vector<std::array<double, 3>> column_k(f.arrays.copper_phi.size());
    for (std::size_t cv = 0; cv < f.grid.cv_volume.size(); ++cv) {
        const auto gid = static_cast<std::size_t>(f.grid.cv_elem_gid.at(cv));
        if (gid % 3 != 1)
            continue;
        const auto column = gid / 3;
        bytes(fractions.at(cv), f.arrays.copper_phi.at(column), "CV fraction by column");
        app::detail::copper_entry_conductivity(
            mixed, base.k, inclusion.k, fractions.at(cv), column_k.at(column).data());
    }

    // run_fvm rebuilds the mesh. Stack one layer per fraction between two dielectrics
    // so the expected values follow global element IDs even if output order changes.
    in.grid.nx = 1;
    in.stack.layers.resize(1);
    for (const double phi : f.arrays.copper_phi) {
        auto layer = mixed;
        layer.name = "L" + std::to_string(in.stack.layers.size());
        layer.copper->fraction = phi;
        in.stack.layers.push_back(layer);
    }
    auto last = in.stack.layers.front();
    last.name = "L" + std::to_string(in.stack.layers.size());
    in.stack.layers.push_back(last);

    const auto cells = read_thermal_stack(in);
    const auto count = in.stack.layers.size();
    for (std::size_t cell = 0; cell < count; ++cell) {
        const auto gid = static_cast<std::size_t>(cells.elem_gid[cell]);
        const bool dielectric = gid == 0 || gid + 1 == count;
        const double phi = dielectric ? 0 : f.arrays.copper_phi.at(gid - 1);
        bytes(cells.copper_fraction[cell], phi, "thermal fraction by GID");
        const bool vertical_interior = entry == Entry::Vertical && phi > 0 && phi < 1;
        double ref[3]{base.k, base.k, base.k};
        if (vertical_interior)
            app::copper_vertical_conductivity(base.k, inclusion.k, phi, ref);
        else if (!dielectric)
            chipcae::material::copper_laminate_conductivity(base.k, inclusion.k, phi, ref);
        const bool exact = dielectric || (entry != Entry::Opening && !vertical_interior);
        for (std::size_t d = 0; d < 3; ++d) {
            check_component(cells.conductivity_diag[3 * cell + d],
                            ref[d],
                            "VTKHDF conductivity_diag",
                            exact,
                            1e-13L);
            if (!dielectric)
                check_component(
                    column_k.at(gid - 1)[d], ref[d], "column conductivity", exact, 1e-13L);
        }
    }
}

void mixed_stack() {
    // All layers share a base. The first two also share the metal reference, so
    // caching the law by either material ID would misclassify the middle layer.
    Fixture f;
    auto& base = f.in.materials.at("synthetic");
    base.k = 2;
    const auto& metal = f.in.materials.at("copper");
    auto fill = base;
    fill.id = "mask-void-fill";
    fill.E = 2e7;
    fill.alpha = 0;
    fill.k = .125;
    f.in.materials.emplace(fill.id, fill);
    auto& layers = f.in.stack.layers;
    layers[0].copper = layers[1].copper;
    layers[2].copper = layers[1].copper;
    layers[1].copper->orientation = "vertical";
    layers[2].copper->role = "opening";
    layers[2].copper->metal = fill.id;
    constexpr std::array<double, 3> fractions{.25, .5, .75};
    for (std::size_t i = 0; i < layers.size(); ++i)
        layers[i].copper->fraction = fractions[i];

    f.arrays.copper_layer_of_layer = {2, 0, 1};
    f.arrays.copper_phi = {.5, .75, .25};
    f.grid = take(fv::build_grid(f.arrays), "mixed stack grid");
    const auto p = app::product::problem(f.in, f.arrays, nullptr, f.grid);
    const std::array tensors{app::mixture(base, metal, .25),
                             app::mixture_vertical(base, metal, .5),
                             app::mixture(base, fill, .75)};
    require(p.cells.size() == layers.size(), "one product cell per mixed layer");
    std::set<std::size_t> parents;
    for (const auto& cell : p.cells) {
        const auto gid = static_cast<std::size_t>(cell.parent_elem_gid);
        require(parents.insert(gid).second, "unique mixed stack parent GID");
        check_product_tensor(cell, tensors.at(gid), gid == 0);
    }

    // The two planar conductivities are exactly representable weighted sums.
    const std::array<std::array<Real, 3>, 3> conductivity{
        {{101.5, 101.5, 101.5}, oracle(base, metal, .5).k, {.59375, .59375, .59375}}};
    const auto cells = read_thermal_stack(f.in);
    for (std::size_t i = 0; i < cells.elem_gid.size(); ++i) {
        const auto gid = static_cast<std::size_t>(cells.elem_gid[i]);
        bytes(cells.copper_fraction[i], fractions.at(gid), "mixed stack fraction");
        for (std::size_t d = 0; d < 3; ++d)
            check_component(cells.conductivity_diag[3 * i + d],
                            static_cast<double>(conductivity[gid][d]),
                            "mixed stack conductivity",
                            gid == 0,
                            1e-13L);
    }
}

void cut_column_dispatch() {
    Fixture f;
    auto& in = f.in;
    in.grid.nx = 2;
    in.cut_options.export_polyhedra = true;
    // The right column retains half its volume. Its thermal CV fractions double,
    // while the product adapter must still use the original parent fractions.
    in.stack.outline.polygon = {{0, 0}, {.75, 0}, {.75, 1}, {0, 1}};
    auto& via = in.stack.layers[1];
    via.n_elem_min = 2;
    via.copper->orientation = "vertical";
    via.copper->fraction = .25;
    auto mask = matrix_phase(), fill = matrix_phase();
    mask.id = "mask";
    mask.k = .5;
    mask.E = 3e9;
    fill.id = "fill";
    fill.k = .125;
    fill.E = 2e7;
    fill.alpha = 0;
    in.materials.emplace(mask.id, mask);
    in.materials.emplace(fill.id, fill);
    auto& opening = in.stack.layers[2];
    opening.material = mask.id;
    opening.copper.emplace().role = "opening";
    opening.copper->metal = fill.id;
    opening.copper->fraction = .375;

    const FvmCase run(in);
    in.stack = run.load_stack();
    require(app::run_fvm(in, run.output) == 0, "thermal solve with a clipped column");
    const chipcae::io::ResultsReader reader(run.output / "out" / "step-0.vtkhdf");
    constexpr std::array<int, 4> layers{1, 2, 2, 3};
    const auto base = matrix_phase(), metal = copper_phase();
    Real max_k_error = 0;
    for (bool cut : {false, true}) {
        const auto cells = cut ? reader.read_cut(in.fields) : reader.read_hex(in.fields);
        require(cells.elem_gid.size() == 4 && cells.layer_id.size() == 4 &&
                    cells.copper_fraction.size() == 4 && cells.conductivity_diag.size() == 12,
                "four cells with three conductivity components per column");
        const std::array<double, 3> fractions{0., cut ? .5 : .25, cut ? .75 : .375};
        const Real opening_k = (1 - fractions[2]) * mask.k + fractions[2] * fill.k;
        const std::array<std::array<Real, 3>, 3> conductivity{{{base.k, base.k, base.k},
                                                               oracle(base, metal, fractions[1]).k,
                                                               {opening_k, opening_k, opening_k}}};
        std::set<std::size_t> parents;
        for (std::size_t i = 0; i < cells.elem_gid.size(); ++i) {
            const auto gid = static_cast<std::size_t>(cells.elem_gid[i]);
            require(gid / 4 == (cut ? 1u : 0u) && parents.insert(gid).second,
                    "parent GID belongs to the expected column");
            const int layer = layers[gid % 4];
            require(cells.layer_id[i] == layer, "layer of subdivided thermal cell");
            near(cells.copper_fraction[i], fractions[layer - 1], "thermal CV fraction", 1e-13L);
            for (std::size_t d = 0; d < 3; ++d)
                max_k_error = std::max(max_k_error,
                                       near(cells.conductivity_diag[3 * i + d],
                                            conductivity[layer - 1][d],
                                            "thermal CV conductivity",
                                            1e-13L));
        }
    }

    std::optional<mesh::cut::CutLayerArrays> cut;
    const auto arrays = app::build_mesh(in, &cut);
    require(cut.has_value(), "clipped column produces cut prisms");
    const auto grid = take(fv::build_grid(arrays, &*cut), "clipped column grid");
    const auto p = app::product::problem(in, arrays, &*cut, grid);
    const auto vertical = app::mixture_vertical(base, metal, .25);
    const auto planar = app::mixture(mask, fill, .375);
    std::set<std::size_t> parents;
    require(p.cells.size() == 8, "all subdivided product cells retained");
    for (const auto& cell : p.cells) {
        const auto gid = static_cast<std::size_t>(cell.parent_elem_gid);
        require(gid < 8 && parents.insert(gid).second, "unique subdivided product parent");
        require(grid.cv_elem_gid.at(cell.source_cv) == cell.parent_elem_gid, "source CV identity");
        using app::product::pf::Kind;
        require(cell.kind == (gid < 4 ? Kind::Hex27 : Kind::Prism2), "product cell geometry");
        const auto layer = layers[gid % 4];
        if (layer == 1)
            require(!cell.material.C, "dielectric remains scalar in both columns");
        else
            check_product_tensor(cell, layer == 2 ? vertical : planar, false);
    }
    std::cout << "clipped stack max relative conductivity error=" << max_k_error << '\n';
}

void entry_values(Entry entry, bool thermal) {
    const auto path = std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures" /
                      "via-vertical-mixing" / "inputs.json";
    std::ifstream file(path);
    require(file.good(), "open frozen mixing fixture");
    const auto data = jsoncons::json::parse(file);
    const auto fractions = data.at("volume_fractions").as<std::vector<double>>();
    for (const auto* name : {"typical", "zero_contrast"}) {
        const auto& phases = data.at("materials").at(name);
        const auto base = fixture_phase(phases.at("matrix"));
        auto inclusion = fixture_phase(phases.at("copper"));
        Fixture f(fractions);
        f.in.materials.at("synthetic") = base;
        auto& c = *f.in.stack.layers[1].copper;
        if (entry == Entry::Vertical)
            c.orientation = "vertical";
        if (entry == Entry::Opening) {
            c.role = "opening";
            c.metal = "test-fill";
            inclusion.id = c.metal;
            // Keep ordinary copper in the table as a decoy for a hard-coded lookup.
            inclusion.E *= .01;
            inclusion.k *= .001;
            inclusion.alpha *= 2;
        }
        f.in.materials[c.metal] = inclusion;
        if (thermal)
            thermal_values(f, entry, base, inclusion);
        else
            product_values(f, entry, base, inclusion);
    }
}

app::InputError rejected_entry(Fixture& f, bool thermal) {
    if (!thermal)
        return input_error([&] { (void)app::product::problem(f.in, f.arrays, nullptr, f.grid); });
    const FvmCase run(f.in);
    auto error = input_error([&] { (void)app::run_fvm(f.in, run.output); });
    run.no_results(error.code);
    return error;
}

struct InvalidEntry {
    std::string role, orientation, field, value;
    bool missing = false;
};

void entry_enums(fvm_test::Suite& suite) {
    suite.run("entry guard accepts dielectric and supported copper pairs", [] {
        mesh::Layer layer;
        layer.name = "L1";
        app::detail::validate_copper_entry(layer);
        auto& c = layer.copper.emplace();
        app::detail::validate_copper_entry(layer);
        c.orientation = "vertical";
        app::detail::validate_copper_entry(layer);
        c.orientation = "planar";
        c.role = "opening";
        app::detail::validate_copper_entry(layer);
    });
    const std::vector<InvalidEntry> cases{
        {"via", "planar", "role", "via"},
        {"unknown", "planar", "role", "unknown"},
        {"Opening", "planar", "role", "Opening"},
        {"", "planar", "role", ""},
        {"metal", "diagonal", "orientation", "diagonal"},
        {"metal", "unknown", "orientation", "unknown"},
        {"metal", "Vertical", "orientation", "Vertical"},
        {"metal", "", "orientation", ""},
        {"opening", "vertical", "opening", "vertical"},
        {"via", "diagonal", "role", "via"},
        {"via", "planar", "role", "via", true},
        {"metal", "diagonal", "orientation", "diagonal", true},
        {"opening", "vertical", "opening", "vertical", true},
    };
    for (const auto& test : cases) {
        const auto label = "reject " + test.role + "/" + test.orientation +
                           (test.missing ? " with missing material" : "");
        auto check = [&](const app::InputError& error) {
            require_invalid(error);
            const std::string message(error.what());
            require(message.find("L1") != std::string::npos &&
                        message.find(test.field) != std::string::npos,
                    "expected layer L1 and " + test.field + " in: " + message);
            // A hyphenated task name in a legacy diagnostic is not an enum value.
            if (!test.value.empty()) {
                const auto pos = message.find(test.value);
                require(pos != std::string::npos && (pos == 0 || message[pos - 1] != '-'),
                        "missing offending value '" + test.value + "' in: " + message);
            } else {
                require(message.find("''") != std::string::npos ||
                            message.find("\"\"") != std::string::npos ||
                            message.find("empty") != std::string::npos,
                        "missing empty enum value in: " + message);
            }
            if (test.role == "via" && test.orientation == "diagonal")
                require(message.find("role") < message.find("orientation"),
                        "role must be diagnosed first: " + message);
        };
        auto configure = [&](mesh::CopperSpec& c) {
            c.role = test.role;
            c.orientation = test.orientation;
            if (test.missing)
                c.metal = "unmapped-fill";
        };
        if (!test.missing) {
            suite.run("entry guard and dispatchers " + label, [&] {
                mesh::Layer layer;
                layer.name = "L1";
                configure(layer.copper.emplace());
                check(input_error([&] { app::detail::validate_copper_entry(layer); }));
                const auto base = matrix_phase(), inclusion = copper_phase();
                double k[3]{};
                check(input_error([&] {
                    app::detail::copper_entry_conductivity(layer, base.k, inclusion.k, .5, k);
                }));
                check(input_error(
                    [&] { (void)app::detail::copper_entry_mixture(layer, base, inclusion, .5); }));
            });
        }
        for (bool thermal : {false, true})
            suite.run((thermal ? "FVM thermal " : "product ") + label, [&] {
                Fixture f;
                configure(*f.in.stack.layers[1].copper);
                check(rejected_entry(f, thermal));
            });
    }
}

void entry_errors(fvm_test::Suite& suite, bool thermal) {
    const std::string prefix = thermal ? "FVM thermal " : "product ";
    for (auto entry : {Entry::Opening, Entry::Vertical, Entry::Planar}) {
        const std::string label = entry == Entry::Opening    ? "opening fill"
                                  : entry == Entry::Vertical ? "vertical metal"
                                                             : "planar metal";
        // Even a pure matrix cell must resolve the referenced inclusion.
        for (double phi : {0., .5, 1.})
            suite.run(prefix + "missing " + label + " f=" + std::to_string(phi), [&] {
                Fixture f({phi});
                auto& c = *f.in.stack.layers[1].copper;
                if (entry == Entry::Opening)
                    c.role = "opening";
                if (entry == Entry::Vertical)
                    c.orientation = "vertical";
                c.metal = entry == Entry::Opening ? "unmapped-fill" : "unmapped-metal";
                const auto error = rejected_entry(f, thermal);
                require(error.code == chipcae::ErrorCode::MATERIAL_MAPPING_MISSING &&
                            error.code == 9,
                        "expected MATERIAL_MAPPING_MISSING (9), got " + std::to_string(error.code) +
                            ": " + error.what());
                require(error.what() == "material mapping missing: " + c.metal,
                        "wrong missing material diagnostic: " + std::string(error.what()));
            });
    }
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    for (bool opening : {false, true}) {
        const auto label = prefix + (opening ? "opening" : "vertical");
        Fixture valid;
        auto& copper = *valid.in.stack.layers[1].copper;
        if (opening)
            copper.role = "opening";
        else
            copper.orientation = "vertical";
        suite.run(label + " invalid inclusion at interior fraction", [&] {
            auto f = valid;
            auto& inclusion = f.in.materials.at(copper.metal);
            if (thermal)
                inclusion.k = 0;
            else
                inclusion.nu = .5;
            require_invalid(rejected_entry(f, thermal));
        });
        for (double phi : {-0., -.1, 1.01, nan, inf, -inf})
            suite.run(label + " invalid fraction " + std::to_string(phi), [&] {
                auto f = valid;
                f.in.stack.layers[1].copper->fraction = phi;
                f.arrays.copper_phi[0] = phi;
                require_invalid(rejected_entry(f, thermal));
            });
    }
}

void dielectric_dispatch() {
    const mesh::Layer layer;
    const auto base = matrix_phase(), inclusion = copper_phase();
    double k[3]{};
    app::detail::copper_entry_conductivity(layer, base.k, inclusion.k, 0., k);
    const auto mixed = app::detail::copper_entry_mixture(layer, base, inclusion, 0.);
    const auto pure = app::mixture(base, inclusion, 0.);
    for (int d = 0; d < 3; ++d) {
        bytes(k[d], base.k, "dielectric conductivity");
        bytes(mixed.alpha[d], base.alpha, "dielectric CTE");
    }
    for (int r = 0; r < 6; ++r)
        for (int c = 0; c < 6; ++c)
            bytes(mixed.C(r, c), pure.C(r, c), "dielectric stiffness");
}

void endpoint_phases(bool opening) {
    mesh::Layer layer;
    layer.name = "L1";
    auto& copper = layer.copper.emplace();
    if (opening)
        copper.role = "opening";
    else
        copper.orientation = "vertical";
    const auto base = matrix_phase(), inclusion = copper_phase();
    auto bad = inclusion;
    bad.alpha = std::numeric_limits<double>::quiet_NaN();
    for (double f : {0., 1.}) {
        // Elastic endpoints ignore the absent phase, but the active CTE must be finite.
        const auto pure = app::detail::copper_entry_mixture(
            layer, f < 1 ? base : bad, f > 0 ? inclusion : bad, f);
        for (int d = 0; d < 3; ++d)
            bytes(pure.alpha[d], f < 1 ? base.alpha : inclusion.alpha, "pure-phase CTE");
        invalid([&] {
            (void)app::detail::copper_entry_mixture(
                layer, f < 1 ? bad : base, f > 0 ? bad : inclusion, f);
        });
        // The conductivity law requires two valid inputs even at the endpoints.
        double k[3]{};
        invalid([&] { app::detail::copper_entry_conductivity(layer, 0., inclusion.k, f, k); });
        invalid([&] { app::detail::copper_entry_conductivity(layer, base.k, 0., f, k); });
    }
}

void invalid_inputs_by_signature() {
    std::map<std::string, int> rejections;
    auto reject = [&](const std::string& category, auto&& call, const std::string& message = {}) {
        try {
            invalid(call, message);
        } catch (const std::exception& e) {
            throw std::runtime_error(category + ": " + e.what());
        }
        ++rejections[category];
    };
    for (const auto& [role, orientation] :
         std::array<std::pair<const char*, const char*>, 4>{{{"unknown", "planar"},
                                                             {"metal", "unknown"},
                                                             {"opening", "planar"},
                                                             {"opening", "vertical"}}}) {
        Fixture f;
        auto& c = *f.in.stack.layers[1].copper;
        c.role = role;
        c.orientation = orientation;
        const auto field = std::string(role) == "metal" ? "orientation " + std::string(orientation)
                                                        : "role " + std::string(role);
        const auto diagnostic =
            "layer L1 copper " + field + " not supported until solve-via-vertical-mixing";
        reject(
            "require_planar_metal_copper role/orientation",
            [&] { app::detail::require_planar_metal_copper(f.in.stack.layers[1]); },
            diagnostic);
    }
    const double nan = std::numeric_limits<double>::quiet_NaN(),
                 inf = std::numeric_limits<double>::infinity();
    const auto m = matrix_phase(), i = copper_phase();
    double k[3]{};
    const double negative_zero = -0.0;
    require(std::signbit(negative_zero), "negative zero retains sign");
    mesh::Layer opening;
    opening.name = "L1";
    opening.copper.emplace().role = "opening";
    for (double phi : {negative_zero, -.1, 1.01, nan, inf, -inf}) {
        reject("copper_vertical_conductivity fraction",
               [&] { app::copper_vertical_conductivity(m.k, i.k, phi, k); });
        reject("mixture_vertical fraction", [&] { (void)app::mixture_vertical(m, i, phi); });
        // Both pipelines also check fractions upstream. Exercise the dispatch boundary itself.
        reject("opening conductivity fraction",
               [&] { app::detail::copper_entry_conductivity(opening, m.k, i.k, phi, k); });
        reject("opening mixture fraction",
               [&] { (void)app::detail::copper_entry_mixture(opening, m, i, phi); });
    }
    for (double phi : {0., .5, 1.}) {
        for (double km : {0., -1., nan}) {
            reject("copper_vertical_conductivity km",
                   [&] { app::copper_vertical_conductivity(km, i.k, phi, k); });
            reject("opening conductivity km",
                   [&] { app::detail::copper_entry_conductivity(opening, km, i.k, phi, k); });
        }
        for (double ki : {0., -1., inf}) {
            reject("copper_vertical_conductivity ki",
                   [&] { app::copper_vertical_conductivity(m.k, ki, phi, k); });
            reject("opening conductivity ki",
                   [&] { app::detail::copper_entry_conductivity(opening, m.k, ki, phi, k); });
        }
    }
    for (bool inclusion : {false, true}) {
        auto check = [&](const Material& bad) {
            reject(inclusion ? "mixture_vertical inclusion" : "mixture_vertical matrix", [&] {
                (void)app::mixture_vertical(inclusion ? m : bad, inclusion ? bad : i, .5);
            });
            reject(inclusion ? "opening fill" : "opening matrix", [&] {
                (void)app::detail::copper_entry_mixture(
                    opening, inclusion ? m : bad, inclusion ? bad : i, .5);
            });
        };
        const auto phase = inclusion ? i : m;
        for (double E : {0., -1e9, nan}) {
            auto bad = phase;
            bad.E = E;
            check(bad);
        }
        for (double nu : {.5, -.5, .6, nan}) {
            auto bad = phase;
            bad.nu = nu;
            check(bad);
        }
        auto bad = phase;
        bad.alpha = nan;
        check(bad);
    }
    for (const auto& [category, count] : rejections)
        std::cout << "INPUT_INVALID " << category << " rejected=" << count << '\n';
}
} // namespace
int main(int argc, char** argv) {
    const auto start = std::chrono::steady_clock::now();
    const bool fem_guard_ok = fem_guard_subprocess(false);
    const bool fem_opening_guard_ok = fem_guard_subprocess(true);
    const auto fem_time = std::chrono::steady_clock::now() - start;
    fvm_test::PetscSession petsc(argc, argv);
    fvm_test::Suite suite;
    auto timed = [&](const std::string& name, auto test) {
        const auto begin = std::chrono::steady_clock::now();
        suite.run(name, test);
        std::cout << name << " wall_ms="
                  << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                               begin)
                         .count()
                  << '\n';
    };
    suite.run("isolated FEM guard", [&] {
        require(fem_guard_ok, "isolated FEM entry must reject vertical copper with INPUT_INVALID");
    });
    suite.run("isolated FEM guard rejects planar opening", [&] {
        require(fem_opening_guard_ok,
                "isolated FEM entry must reject planar opening with INPUT_INVALID");
    });
    std::cout << "isolated FEM guards wall_ms="
              << std::chrono::duration<double, std::milli>(fem_time).count() << '\n';
    timed("planar_bitwise_regression", planar_bitwise_regression);
    timed("vertical_guard_and_independent_reference", vertical_guard_and_independent_reference);
    timed("opening_guard_and_endpoint_switch", opening_guard_and_endpoint_switch);
    timed("dielectric dispatch without a copper spec", dielectric_dispatch);
    timed("vertical endpoint phases", [] { endpoint_phases(false); });
    timed("opening endpoint phases", [] { endpoint_phases(true); });
    timed("invalid_inputs_by_signature", invalid_inputs_by_signature);
    entry_enums(suite);
    timed("per-layer dispatch in a mixed stack", mixed_stack);
    timed("thermal CV and product parent fractions in a clipped column", cut_column_dispatch);
    for (bool thermal : {false, true}) {
        const std::string prefix = thermal ? "FVM thermal " : "product ";
        timed(prefix + "planar metal", [&] { entry_values(Entry::Planar, thermal); });
        timed(prefix + "vertical metal", [&] { entry_values(Entry::Vertical, thermal); });
        timed(prefix + "planar opening", [&] { entry_values(Entry::Opening, thermal); });
        entry_errors(suite, thermal);
    }
    timed("FVM mechanical rejects vertical metal", [] { mechanical_rejection(false); });
    timed("FVM mechanical rejects planar opening", [] { mechanical_rejection(true); });
    timed("FVM mechanical rejects vertical metal without conductivity",
          [] { mechanical_rejection(false, true); });
    timed("FVM mechanical rejects planar opening without conductivity",
          [] { mechanical_rejection(true, true); });
    timed("product mechanical-only without conductivity", product_without_conductivity);
    std::cout << "Entry coverage:\n"
                 "product::problem tensors and FVM thermal VTKHDF conductivity for planar metal, "
                 "vertical metal and planar opening, separately and in one stack\n"
                 "Clipped columns use thermal CV fractions and mechanical parent fractions\n"
                 "Entry guard and both adapters reject unknown enums and opening/vertical\n"
                 "Both adapters reject missing fill and metal references\n"
                 "Legacy guard, isolated FEM and mechanical-only FVM reject vertical metal and "
                 "planar opening\n"
                 "Uniform-temperature product mechanics without conductivity\n";
    std::cout << "total wall_ms="
              << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                     .count()
              << '\n';
    return suite.finish();
}
