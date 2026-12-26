#include "chipcae/solvers/fem/product_thermoelastic.hpp"
#include "fvm_test_util.hpp"
#include "product_pipeline.hpp"
#include "vem_prism.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <petscksp.h>
#include <sstream>
#include <sys/resource.h>
#include <unistd.h>

namespace pf = chipcae::solvers::fem::product;
namespace fv = chipcae::solvers::fvm;
namespace mesh = chipcae::mesh;
namespace vk = chipcae::fem::detail;

// Private seams, intentionally absent from the installed product API. Objects
// are borrowed only during the callback: assembled=true after final assembly,
// assembled=false after setup/solve, including a failed solve. Never mutate them.
namespace chipcae::solvers::fem::product::internal {
std::string format_solver_diag(int reason,
                               int iterations,
                               double ksp_residual,
                               double true_residual,
                               const std::string& pc,
                               int levels,
                               double operator_complexity,
                               double setup_s,
                               double solve_s,
                               double rss_assembly,
                               double rss_setup,
                               double rss_solve,
                               double rhs_norm);
mesh::Expected<Result>
solve_observed(const fvm::FvGrid&,
               const fvm::ThermalResult&,
               const Problem&,
               const std::function<void(bool assembled, Mat, Vec rhs, Vec solution, KSP)>&);
mesh::Expected<Result> solve_with_restart_budget(
    const fvm::FvGrid&, const fvm::ThermalResult&, const Problem&, int, std::ostream*);
} // namespace chipcae::solvers::fem::product::internal

namespace {
using fvm_test::near;
using fvm_test::require;
using fvm_test::take;
using Clock = std::chrono::steady_clock;
constexpr double kResidualDoor = 1e-7;
constexpr const char* kFailure = "KSP/PC failed explicit product solver contract";
constexpr std::array<const char*, 12> kFields{"reason",
                                              "iterations",
                                              "ksp_residual",
                                              "true_residual",
                                              "pc",
                                              "levels",
                                              "operator_complexity",
                                              "setup_s",
                                              "solve_s",
                                              "rss_after_assembly_mib",
                                              "rss_after_setup_mib",
                                              "rss_after_solve_mib"};

void check(PetscErrorCode error) {
    require(error == PETSC_SUCCESS, "test PETSc operation failed: " + std::to_string(error));
}
// Noncopyable PETSc ownership keeps all per-case storage bounded.
template <class T, PetscErrorCode (*Destroy)(T*)>
struct Handle {
    T value{};
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { Destroy(&value); }
    operator T() const { return value; }
};
using Matrix = Handle<Mat, MatDestroy>;
using Vector = Handle<Vec, VecDestroy>;
using Solver = Handle<KSP, KSPDestroy>;
using Options = Handle<PetscOptions, PetscOptionsDestroy>;

struct Capture {
    std::ostringstream text;
    std::streambuf* previous = std::clog.rdbuf(text.rdbuf());
    ~Capture() { std::clog.rdbuf(previous); }
};
struct Option {
    std::string name;
    explicit Option(std::string key, const char* value = nullptr) : name(std::move(key)) {
        PetscBool exists{};
        check(PetscOptionsHasName(nullptr, nullptr, name.c_str(), &exists));
        require(!exists, "isolated test option already exists: " + name);
        check(PetscOptionsSetValue(nullptr, name.c_str(), value));
    }
    ~Option() { PetscOptionsClearValue(nullptr, name.c_str()); }
};

double seconds(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}
double rss() {
    rusage usage{};
    require(getrusage(RUSAGE_SELF, &usage) == 0, "getrusage");
#if defined(__APPLE__)
    return static_cast<double>(usage.ru_maxrss) / (1024 * 1024);
#else
    return static_cast<double>(usage.ru_maxrss) / 1024;
#endif
}
struct Stop : std::runtime_error {
    using std::runtime_error::runtime_error;
};
void gate(bool ok, const std::string& why) {
    if (!ok)
        throw Stop(why);
}
double load_limit(long online_cpus) {
    const double count = static_cast<double>(online_cpus > 0 ? online_cpus : 8);
    return std::max(1.0, 0.75 * count);
}
void load_gate(double load, long online_cpus) {
    const double limit = load_limit(online_cpus);
    std::ostringstream message;
    message.imbue(std::locale::classic());
    message << std::setprecision(std::numeric_limits<double>::max_digits10)
            << "STOP resource gate: load=" << load << " exceeds limit=" << limit;
    gate(load <= limit, message.str());
}
void resource_gate() {
    gate(rss() <= 4096, "STOP resource gate: peak RSS exceeds 4096 MiB");
#if defined(__linux__)
    std::ifstream memory("/proc/meminfo");
    std::string line;
    bool found = false;
    while (std::getline(memory, line)) {
        if (line.starts_with("MemAvailable:")) {
            std::istringstream fields(line.substr(13));
            double kib{};
            fields >> kib;
            gate(fields && kib >= 4 * 1024 * 1024, "STOP resource gate: MemAvailable below 4 GiB");
            found = true;
            break;
        }
    }
    require(found, "read MemAvailable");
#endif
    double load{};
    require(getloadavg(&load, 1) == 1, "getloadavg");
    load_gate(load, sysconf(_SC_NPROCESSORS_ONLN));
}

struct Fixture {
    fv::FvGrid grid;
    fv::ThermalResult heat;
    pf::Problem problem;
    Fixture(double ar, double contrast, int nx = 48, int ny = 16, int nz = 8) {
        // Fixed before measurements: dx=dy=1, dz=1/AR, total extent
        // 48 x 16 x 8/AR. Alternating layers: E=2e6 or 2e6*contrast,
        // nu=.3, alpha=1e-5 or 2e-5 /K, rho*c=1, reference T=0.
        auto x = fvm_test::uniform(nx), y = fvm_test::uniform(ny), z = fvm_test::uniform(nz);
        for (auto& v : x)
            v *= nx;
        for (auto& v : y)
            v *= ny;
        for (auto& v : z)
            v *= nz / ar;
        const auto arrays = fvm_test::boxes({x, y, z}, true);
        grid = take(fv::build_grid(arrays), "synthetic layered FV grid");
        heat.T_cell.assign(grid.cv_volume.size(), 100);
        heat.T_face.assign(grid.faces.size(), 100);
        problem.preconditioner = "gamg";
        problem.heat_capacity.assign(grid.cv_volume.size(), 1);
        for (std::size_t cv = 0; cv < grid.cv_volume.size(); ++cv) {
            const auto e = static_cast<std::size_t>(grid.cv_elem[cv]);
            const auto lo = fvm_test::vertex(arrays, e, 0);
            const auto hi = fvm_test::vertex(arrays, e, 6);
            const auto layer = static_cast<std::size_t>(std::llround(lo[2] * ar));
            pf::Cell cell;
            cell.kind = pf::Kind::Prism1;
            cell.footprint = {{lo[0], lo[1]}, {hi[0], lo[1]}, {hi[0], hi[1]}, {lo[0], hi[1]}};
            cell.z0 = lo[2];
            cell.z1 = hi[2];
            cell.eta = 1;
            cell.material = {2e6 * (layer % 2 ? contrast : 1), .3, layer % 2 ? 2e-5 : 1e-5};
            cell.source_cv = cv;
            cell.parent_elem_gid = grid.cv_elem_gid[cv];
            problem.cells.push_back(cell);
        }
        problem.essential = [nx, ny](const pf::Point& p, std::size_t d) -> std::optional<double> {
            const bool bottom = std::abs(p[2]) < 1e-14;
            const bool left = std::abs(p[0]) < 1e-14, right = std::abs(p[0] - nx) < 1e-14;
            const bool front = std::abs(p[1]) < 1e-14, back = std::abs(p[1] - ny) < 1e-14;
            // A: xyz, B: yz, C: z, precisely six rigid-mode constraints.
            if (bottom &&
                ((left && front) || (right && front && d >= 1) || (right && back && d == 2)))
                return 0.;
            return std::nullopt;
        };
    }
};

std::map<std::string, std::string> fields(const std::string& text) {
    std::map<std::string, std::string> out;
    std::istringstream input(text);
    std::string word;
    while (input >> word) {
        const auto at = word.find('=');
        if (at != std::string::npos)
            require(out.emplace(word.substr(0, at), word.substr(at + 1)).second,
                    "duplicate diagnostic field: " + word);
    }
    for (const auto* key : kFields)
        require(out.contains(key), "missing diagnostic field " + std::string(key) + ": " + text);
    return out;
}
std::string diagnostic(const mesh::Expected<pf::Result>& result, const Capture& log) {
    if (!result) {
        require(result.error().path == "vem/solver", "solver diagnostic error path");
        require(result.error().reason.starts_with(kFailure),
                "failure must preserve contract prefix: " + result.error().reason);
        return result.error().reason;
    }
    const auto text = log.text.str();
    constexpr auto prefix = "vem/solver: diag ";
    const auto start = text.find(prefix);
    require(start != std::string::npos, "successful nonzero solve must emit vem/solver: diag");
    const auto end = text.find('\n', start);
    require(end != std::string::npos && text.find(prefix, end) == std::string::npos,
            "exactly one newline-terminated success diagnostic");
    return text.substr(start, end - start);
}

void diag() {
    struct Comma : std::numpunct<char> {
        char do_decimal_point() const override { return ','; }
    };
    struct LocaleGuard {
        std::locale saved = std::locale();
        ~LocaleGuard() { std::locale::global(saved); }
    } guard;
    std::locale::global(std::locale(std::locale::classic(), new Comma));
    const auto got = pf::internal::format_solver_diag(
        -3, 1000, .25, .5, "gamg", 4, 1.5, .5, 2, 128, 256, 512, 2);
    // Handwritten full expectation; exact binary fractions avoid decimal roundoff
    // ambiguity. The formatter must use classic locale despite the comma above.
    const std::string want =
        "KSP/PC failed explicit product solver contract reason=-3 iterations=1000 "
        "ksp_residual=0.125 true_residual=0.25 pc=gamg levels=4 operator_complexity=1.5 "
        "setup_s=0.5 solve_s=2 rss_after_assembly_mib=128 rss_after_setup_mib=256 "
        "rss_after_solve_mib=512";
    require(got == want, "complete failure diagnostic: got [" + got + "], expected [" + want + "]");
    fields(got);
    const auto setup = pf::internal::format_solver_diag(
        -11, 0, 1, 1, "gamg", 0, std::numeric_limits<double>::quiet_NaN(), 0, 0, 128, 128, 128, 1);
    require(setup == "KSP/PC failed explicit product solver contract reason=-11 iterations=0 "
                     "ksp_residual=1 true_residual=1 pc=gamg levels=0 operator_complexity=nan "
                     "setup_s=0 solve_s=0 rss_after_assembly_mib=128 rss_after_setup_mib=128 "
                     "rss_after_solve_mib=128",
            "setup failure must retain diagnostic fields and 0/nan hierarchy sentinels");
    const auto hypre = fields(pf::internal::format_solver_diag(
        2, 12, .125, .25, "boomeramg", -1, -1, .5, 2, 128, 256, 512, 1));
    require(hypre.at("levels") == "-1" && hypre.at("operator_complexity") == "-1",
            "BoomerAMG hierarchy sentinels");
    const auto zero_rhs = fields(pf::internal::format_solver_diag(
        -3, 1000, .125, .25, "gamg", 4, 1.5, .5, 2, 128, 256, 512, 0));
    require(zero_rhs.at("ksp_residual") == "0.125" && zero_rhs.at("true_residual") == "0.25",
            "zero RHS norm must report absolute residuals");
    const auto zero_residuals = fields(
        pf::internal::format_solver_diag(2, 0, 0, 0, "gamg", 4, 1.5, .5, 2, 128, 256, 512, 0));
    require(zero_residuals.at("ksp_residual") == "0" && zero_residuals.at("true_residual") == "0",
            "zero RHS norm and zero residuals must produce finite zeros");
}

// Keep reporting independent whitelist failures, but propagate a resource stop
// immediately to main instead of continuing into further measurements.
struct OptionChecks {
    int failed{};
    template <class F>
    void run(const std::string& name, F&& body) {
        try {
            body();
            std::cout << "PASS " << name << '\n';
        } catch (const Stop&) {
            throw;
        } catch (const std::exception& error) {
            ++failed;
            std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        }
    }
};

void options() {
    resource_gate();
    Fixture f(3.3, 1);
    struct Entry {
        const char* name;
        const char* value;
    };
    // Each key must be rejected even when its value agrees with product defaults.
    const std::array forbidden{Entry{"-vem_ksp_rtol", "1e-3"},
                               Entry{"-vem_pc_type", "jacobi"},
                               Entry{"-vem_ksp_type", "cg"},
                               Entry{"-vem_ksp_atol", "0"},
                               Entry{"-vem_ksp_divtol", "100"},
                               Entry{"-vem_ksp_max_it", "1000"},
                               Entry{"-vem_ksp_norm_type", "unpreconditioned"},
                               Entry{"-vem_ksp_pc_side", "left"},
                               Entry{"-vem_ksp_initial_guess_nonzero", "true"},
                               Entry{"-vem_pc_gamg_threshold", ".02"},
                               Entry{"-vem_pc_gamg_agg_nsmooths", "1"},
                               Entry{"-vem_pc_hypre_boomeramg_nodal_coarsen", "6"},
                               Entry{"-vem_pc_hypre_boomeramg_vec_interp_variant", "3"},
                               Entry{"-vem_ksp_monitor", nullptr},
                               Entry{"-vem_unknown", "1"},
                               Entry{"-vem_ksp_view_extra", nullptr}};
    OptionChecks suite;
    for (const auto& entry : forbidden) {
        suite.run(entry.name, [&] {
            resource_gate();
            Option option(entry.name, entry.value);
            const auto result = pf::solve(f.grid, f.heat, f.problem);
            require(!result, std::string(entry.name) + " must be rejected before solve");
            require(result.error().path == "vem/solver", "exact whitelist error path");
            require(result.error().reason == "diagnostic options may not change KSP/PC",
                    "exact whitelist error text, got: " + result.error().reason);
        });
    }
    for (const auto* pc : {"gamg", "boomeramg"}) {
        f.problem.preconditioner = pc;
        suite.run(std::string(pc) + " diagnostic options are observational", [&] {
            resource_gate();
            Capture baseline_log;
            const auto baseline = take(pf::solve(f.grid, f.heat, f.problem), "baseline easy solve");
            require(baseline.pc_used == pc, "baseline retains requested PC");
            const std::array allowed{"-vem_ksp_view",
                                     "-vem_ksp_monitor_true_residual",
                                     "-vem_ksp_converged_reason",
                                     "-vem_ksp_compute_eigenvalues",
                                     "-vem_ksp_compute_singularvalues"};
            for (const auto* key : allowed) {
                resource_gate();
                Option option(key);
                Capture log;
                const auto result = pf::solve(f.grid, f.heat, f.problem);
                const auto& got = take(result, std::string("allowed ") + key);
                require(got.pc_used == pc, "diagnostic must retain requested PC");
                require(got.displacement.size() == baseline.displacement.size() &&
                            std::memcmp(got.displacement.data(),
                                        baseline.displacement.data(),
                                        got.displacement.size() * sizeof(double)) == 0,
                        "diagnostic must preserve displacement bits");
                fields(diagnostic(result, log));
            }
        });
        suite.run(std::string(pc) + " ambient numerical options cannot leak", [&] {
            resource_gate();
            const auto baseline = take(pf::solve(f.grid, f.heat, f.problem), "ambient baseline");
            Option ksp("-ksp_type", "gmres"), tolerance("-ksp_rtol", ".1");
            Option pc_type("-pc_type", "jacobi"), hypre("-pc_hypre_boomeramg_nodal_coarsen", "0");
            const auto got = take(pf::solve(f.grid, f.heat, f.problem), "ambient solve");
            require(got.pc_used == pc && got.iterations == baseline.iterations,
                    "private options must isolate numerical configuration");
            require(got.displacement.size() == baseline.displacement.size() &&
                        std::memcmp(got.displacement.data(),
                                    baseline.displacement.data(),
                                    got.displacement.size() * sizeof(double)) == 0,
                    "ambient options preserve displacement bits");
        });
    }
    suite.run("zero RHS has no KSP or diagnostic", [&] {
        resource_gate();
        for (auto& c : f.problem.cells)
            c.material.alpha = 0;
        bool called = false;
        Capture log;
        const auto result = pf::internal::solve_observed(
            f.grid, f.heat, f.problem, [&](bool, Mat, Vec, Vec, KSP) { called = true; });
        const auto got = take(result, "zero RHS");
        require(got.zero_rhs && got.pc_used == "none" && !called,
                "zero RHS bypasses KSP observation");
        require(log.text.str().find("vem/solver: diag") == std::string::npos,
                "zero RHS emits no solver diagnostic");
    });
    require(suite.failed == 0,
            "diagnostic option acceptance failed: " + std::to_string(suite.failed) +
                " checks failed");
}

struct Observation {
    Matrix a;
    Vector b, x;
    bool assembled = false, solved = false;
    int reason{}, iterations{};
    double ksp_residual{}, true_residual{}, complexity{};
    int levels{};
    std::string pc, prefix, ksp_type;
    void operator()(bool assembly, Mat matrix, Vec rhs, Vec solution, KSP ksp) {
        if (assembly) {
            require(!assembled && matrix && rhs, "exactly one valid assembled observation");
            const char* type{};
            check(MatGetType(matrix, &type));
            require(type && std::string(type) == MATSEQAIJ, "actual pinned SeqAIJ");
            check(MatDuplicate(matrix, MAT_COPY_VALUES, &a.value));
            check(VecDuplicate(rhs, &b.value));
            check(VecCopy(rhs, b));
            assembled = true;
            return;
        }
        require(assembled && !solved && ksp && solution, "one solve observation after assembly");
        Mat operator_a{};
        Vec ksp_rhs{}, ksp_solution{};
        check(KSPGetOperators(ksp, &operator_a, nullptr));
        check(KSPGetRhs(ksp, &ksp_rhs));
        check(KSPGetSolution(ksp, &ksp_solution));
        require(operator_a == matrix && ksp_rhs == rhs && ksp_solution == solution,
                "observation borrows the actual product KSP objects");
        PetscBool equal{};
        check(MatEqual(a, matrix, &equal));
        require(equal == PETSC_TRUE, "product operator unchanged after assembly");
        check(VecEqual(b, rhs, &equal));
        require(equal == PETSC_TRUE, "product RHS unchanged after assembly");
        check(VecDuplicate(solution, &x.value));
        check(VecCopy(solution, x));
        KSPConvergedReason why{};
        PetscInt its{};
        check(KSPGetConvergedReason(ksp, &why));
        check(KSPGetIterationNumber(ksp, &its));
        reason = static_cast<int>(why);
        iterations = static_cast<int>(its);
        PetscReal bn{}, rn{};
        check(VecNorm(b, NORM_2, &bn));
        check(KSPGetResidualNorm(ksp, &rn));
        require(bn > 0, "nonzero synthetic RHS");
        ksp_residual = rn / bn;
        Vector residual;
        check(VecDuplicate(b, &residual.value));
        check(MatMult(a, x, residual));
        check(VecAXPY(residual, -1, b));
        check(VecNorm(residual, NORM_2, &rn));
        true_residual = rn / bn;
        const char* value{};
        check(KSPGetOptionsPrefix(ksp, &value));
        prefix = value ? value : "";
        check(KSPGetType(ksp, &value));
        ksp_type = value ? value : "";
        PetscReal rtol{}, atol{}, divtol{};
        PetscInt maxit{};
        check(KSPGetTolerances(ksp, &rtol, &atol, &divtol, &maxit));
        near(rtol, 1e-11, 0, 1e-14, "unchanged product relative tolerance");
        near(atol, 0, 0, 0, "unchanged product absolute tolerance");
        require(maxit == 1000 && ksp_type == KSPCG && prefix == "vem_",
                "CG, 1000 iteration limit and vem_ prefix");
        PC preconditioner{};
        check(KSPGetPC(ksp, &preconditioner));
        check(PCGetType(preconditioner, &value));
        pc = value ? value : "";
        levels = -1;
        complexity = -1;
        if (pc == PCHYPRE) {
            check(PCHYPREGetType(preconditioner, &value));
            pc = value ? value : "";
        } else if (pc == PCGAMG) {
            // Inspect the public multigrid hierarchy independently of the
            // production diagnostic collector (PETSc 3.26 has no PCGAMGGetGrids).
            PetscInt count{};
            check(PCMGGetLevels(preconditioner, &count));
            levels = static_cast<int>(count);
            MatInfo fine{};
            check(MatGetInfo(matrix, MAT_LOCAL, &fine));
            require(fine.nz_used > 0 && count > 0, "nonempty GAMG hierarchy");
            double total = fine.nz_used;
            for (PetscInt level = 0; level + 1 < count; ++level) {
                KSP smoother{};
                if (level == 0)
                    check(PCMGGetCoarseSolve(preconditioner, &smoother));
                else
                    check(PCMGGetSmoother(preconditioner, level, &smoother));
                Mat coarse{};
                check(KSPGetOperators(smoother, &coarse, nullptr));
                MatInfo info{};
                check(MatGetInfo(coarse, MAT_LOCAL, &info));
                total += info.nz_used;
            }
            complexity = total / fine.nz_used;
        }
        solved = true;
    }
};

// CG with PCNONE estimates the signed spectrum of A, never the AMG spectrum.
struct Spectrum {
    double low{}, high{}, sigma_low{}, sigma_high{}, time{};
    int iterations{};
};
Spectrum spectrum(Mat a) {
    const auto start = Clock::now();
    Solver cg;
    Vector rhs, x;
    check(MatCreateVecs(a, &x.value, &rhs.value));
    PetscInt n{};
    check(VecGetSize(rhs, &n));
    PetscScalar* data{};
    check(VecGetArray(rhs, &data));
    for (PetscInt i = 0; i < n; ++i)
        data[i] = std::sin(.73 * (i + 1)) + std::cos(.17 * (i + 1));
    check(VecRestoreArray(rhs, &data));
    check(KSPCreate(PETSC_COMM_SELF, &cg.value));
    check(KSPSetType(cg, KSPCG));
    check(KSPSetOperators(cg, a, a));
    PC pc{};
    check(KSPGetPC(cg, &pc));
    check(PCSetType(pc, PCNONE));
    check(KSPSetTolerances(cg, 1e-12, 0, PETSC_DEFAULT, std::min(n, PetscInt{1000})));
    check(KSPSetComputeEigenvalues(cg, PETSC_TRUE));
    check(KSPSetComputeSingularValues(cg, PETSC_TRUE));
    check(KSPSolve(cg, rhs, x));
    PetscInt its{}, count{};
    check(KSPGetIterationNumber(cg, &its));
    require(its > 0, "CG must produce Ritz estimates");
    std::vector<PetscReal> real(static_cast<std::size_t>(its)), imag(real.size());
    check(KSPComputeEigenvalues(cg, its, real.data(), imag.data(), &count));
    require(count > 0, "nonempty signed Ritz spectrum");
    Spectrum out;
    out.low = std::numeric_limits<double>::infinity();
    out.high = -out.low;
    for (PetscInt i = 0; i < count; ++i) {
        const auto at = static_cast<std::size_t>(i);
        require(std::isfinite(real[at]) && std::isfinite(imag[at]), "finite Ritz eigenvalues");
        near(imag[at], 0, 1e-12, 0, "CG Ritz values are real");
        out.low = std::min(out.low, real[at]);
        out.high = std::max(out.high, real[at]);
    }
    check(KSPComputeExtremeSingularValues(cg, &out.sigma_high, &out.sigma_low));
    out.iterations = static_cast<int>(its);
    out.time = seconds(start);
    std::cout << "spectrum lambda_min=" << out.low << " lambda_max=" << out.high
              << " kappa_ritz=" << out.high / out.low << " sigma_min=" << out.sigma_low
              << " sigma_max=" << out.sigma_high << " iterations=" << its << " seconds=" << out.time
              << '\n';
    return out;
}

void symmetry(Mat a) {
    const auto start = Clock::now();
    PetscReal norm{}, defect{};
    check(MatNorm(a, NORM_INFINITY, &norm));
    require(std::isfinite(norm) && norm > 0, "finite positive matrix infinity norm");
    PetscBool symmetric{};
    check(MatIsSymmetric(a, 1e-10 * norm, &symmetric));
    Matrix difference;
    check(MatTranspose(a, MAT_INITIAL_MATRIX, &difference.value));
    check(MatAXPY(difference, -1, a, DIFFERENT_NONZERO_PATTERN));
    check(MatNorm(difference, NORM_INFINITY, &defect));
    std::cout << "symmetry norm_inf=" << norm << " relative_defect=" << defect / norm
              << " seconds=" << seconds(start) << '\n';
    require(symmetric == PETSC_TRUE, "STOP operator gate: pinned matrix is not symmetric");
    require(defect / norm <= 1e-10, "STOP operator gate: relative symmetry defect");
    // Mutate one largest nonzero off-diagonal; A itself remains unmodified.
    Matrix bad;
    check(MatDuplicate(a, MAT_COPY_VALUES, &bad.value));
    PetscInt n{}, row_at = -1, col_at = -1;
    PetscScalar largest{};
    check(MatGetSize(a, &n, nullptr));
    for (PetscInt row = 0; row < n; ++row) {
        PetscInt count{};
        const PetscInt* columns{};
        const PetscScalar* values{};
        check(MatGetRow(a, row, &count, &columns, &values));
        for (PetscInt j = 0; j < count; ++j)
            if (columns[j] != row && std::abs(values[j]) > std::abs(largest)) {
                largest = values[j];
                row_at = row;
                col_at = columns[j];
            }
        check(MatRestoreRow(a, row, &count, &columns, &values));
    }
    require(row_at >= 0 && std::abs(largest) * 1e-6 > 1e-10 * norm,
            "off-diagonal witness exceeds symmetry tolerance");
    check(MatSetValue(bad, row_at, col_at, largest * (1 + 1e-6), INSERT_VALUES));
    check(MatAssemblyBegin(bad, MAT_FINAL_ASSEMBLY));
    check(MatAssemblyEnd(bad, MAT_FINAL_ASSEMBLY));
    check(MatIsSymmetric(bad, 1e-10 * norm, &symmetric));
    require(symmetric == PETSC_FALSE, "one-entry asymmetric counterexample must be rejected");
}

double residual(Mat a, Vec b, Vec x) {
    Vector work;
    check(VecDuplicate(b, &work.value));
    check(MatMult(a, x, work));
    check(VecAYPX(work, -1, b));
    PetscReal bn{}, rn{};
    check(VecNorm(b, NORM_2, &bn));
    check(VecNorm(work, NORM_2, &rn));
    require(bn > 0, "reference RHS nonzero");
    return rn / bn;
}

// Hager/Higham inverse infinity-norm estimate: estimate ||A^-T||_1 using
// alternating LU transpose/forward solves and sign vectors, with cycling guard.
// Storage is O(n); no dense inverse is formed.
double inverse_norm(KSP lu, Mat a) {
    Vector x, y, sign, z;
    check(MatCreateVecs(a, &x.value, &y.value));
    check(VecDuplicate(x, &sign.value));
    check(VecDuplicate(x, &z.value));
    PetscInt n{};
    check(VecGetSize(x, &n));
    check(VecSet(x, 1. / n));
    PetscReal estimate = 0;
    PetscInt previous = -1;
    for (int iteration = 0; iteration < 8; ++iteration) {
        check(KSPSolveTranspose(lu, x, y));
        PetscReal next{};
        check(VecNorm(y, NORM_1, &next));
        estimate = std::max(estimate, next);
        const PetscScalar* values{};
        PetscScalar* signs{};
        check(VecGetArrayRead(y, &values));
        check(VecGetArray(sign, &signs));
        for (PetscInt i = 0; i < n; ++i)
            signs[i] = PetscRealPart(values[i]) >= 0 ? 1 : -1;
        check(VecRestoreArray(sign, &signs));
        check(VecRestoreArrayRead(y, &values));
        check(KSPSolve(lu, sign, z));
        PetscReal maximum{};
        check(VecNorm(z, NORM_INFINITY, &maximum));
        PetscInt index = 0;
        check(VecGetArrayRead(z, &values));
        for (PetscInt i = 1; i < n; ++i)
            if (std::abs(values[i]) > std::abs(values[index]))
                index = i;
        check(VecRestoreArrayRead(z, &values));
        PetscScalar dot{};
        check(VecDot(z, x, &dot));
        if (maximum <= std::abs(dot) || index == previous)
            break;
        previous = index;
        check(VecSet(x, 0));
        check(VecSetValue(x, index, 1, INSERT_VALUES));
        check(VecAssemblyBegin(x));
        check(VecAssemblyEnd(x));
    }
    // Higham alternating-vector safeguard for an unfortunate starting vector.
    PetscScalar* values{};
    check(VecGetArray(x, &values));
    for (PetscInt i = 0; i < n; ++i)
        values[i] = (i % 2 ? -1 : 1) * (1. + static_cast<double>(i) / std::max(n - 1, PetscInt{1}));
    check(VecRestoreArray(x, &values));
    check(KSPSolveTranspose(lu, x, y));
    PetscReal alternate{};
    check(VecNorm(y, NORM_1, &alternate));
    return std::max(estimate, 2 * alternate / (3 * n));
}

void lu_reference(Mat a, Vec b, Vector& solution) {
    resource_gate();
    const auto start = Clock::now();
    Options private_options;
    Solver lu;
    check(PetscOptionsCreate(&private_options.value));
    check(KSPCreate(PETSC_COMM_SELF, &lu.value));
    check(PetscObjectSetOptions(reinterpret_cast<PetscObject>(lu.value), private_options));
    check(KSPSetType(lu, KSPPREONLY));
    check(KSPSetOperators(lu, a, a));
    PC pc{};
    check(KSPGetPC(lu, &pc));
    check(PetscObjectSetOptions(reinterpret_cast<PetscObject>(pc), private_options));
    check(PCSetType(pc, PCLU));
    PetscBool available{};
    check(MatGetFactorAvailable(a, MATSOLVERMUMPS, MAT_FACTOR_LU, &available));
    if (available)
        check(PCFactorSetMatSolverType(pc, MATSOLVERMUMPS));
    check(KSPSetUp(lu));
    resource_gate();
    check(VecDuplicate(b, &solution.value));
    check(KSPSolve(lu, b, solution));
    const auto before = residual(a, b, solution);
    PetscReal norm{};
    check(MatNorm(a, NORM_INFINITY, &norm));
    const auto kappa = norm * inverse_norm(lu, a);
    const auto ku = kappa * std::numeric_limits<double>::epsilon() / 2;
    std::cout << "LU kappa_inf=" << kappa << " kappa_u=" << ku << " residual_before=" << before
              << '\n';
    require(std::isfinite(ku) && ku < 1, "STOP precision gate: kappa_inf*u >= 1");
    Vector r, delta;
    check(VecDuplicate(b, &r.value));
    check(VecDuplicate(b, &delta.value));
    for (int step = 0; step < 3; ++step) {
        resource_gate();
        check(MatMult(a, solution, r));
        check(VecAYPX(r, -1, b));
        check(KSPSolve(lu, r, delta));
        check(VecAXPY(solution, 1, delta));
    }
    const auto after = residual(a, b, solution);
    std::cout << "LU residual_after=" << after << " refinement_steps=3 seconds=" << seconds(start)
              << " rss_mib=" << rss() << '\n';
    require(std::isfinite(after) && after <= 1e-12,
            "LU + three refinements true residual <= 1e-12");
    resource_gate();
}

void unpinned_counterexample() {
    // A single unconstrained layer, assembled directly through the private VEM
    // kernel because the product entry must reject its six rigid modes.
    Fixture f(3.3, 1, 1, 1, 1);
    // Keep a valid boundary callback while prescribing no components, so the
    // product reaches its rigid-mode check rather than rejecting missing input.
    f.problem.essential = [](const pf::Point&, std::size_t) -> std::optional<double> {
        return std::nullopt;
    };
    const auto rejected = pf::solve(f.grid, f.heat, f.problem);
    require(!rejected && rejected.error().path == "vem/constraints" &&
                rejected.error().reason ==
                    "essential constraints leave a rigid mode in a component",
            "product must continue rejecting rigid freedom");
    const auto& c = f.problem.cells.front();
    vk::PrismCellInput input{
        c.footprint, c.z0, c.z1, {c.material.young, c.material.poisson, c.material.alpha}, 1, 100};
    const auto element = take(vk::prism_element(input), "unconstrained private VEM kernel");
    const auto n = static_cast<PetscInt>(element.stiffness.Height());
    Matrix a;
    check(MatCreateSeqAIJ(PETSC_COMM_SELF, n, n, n, nullptr, &a.value));
    for (PetscInt i = 0; i < n; ++i)
        for (PetscInt j = 0; j < n; ++j)
            check(MatSetValue(a, i, j, element.stiffness(i, j), INSERT_VALUES));
    check(MatAssemblyBegin(a, MAT_FINAL_ASSEMBLY));
    check(MatAssemblyEnd(a, MAT_FINAL_ASSEMBLY));
    const auto estimates = spectrum(a);
    require(estimates.low <= 1e-8 * estimates.high,
            "signed CG Ritz estimate must expose the unpinned near-zero mode");
    // Explicit translation witness ensures the chosen matrix has a rigid mode,
    // even if finite precision CG exits before exploring all of its spectrum.
    Vector rigid, applied;
    check(MatCreateVecs(a, &rigid.value, &applied.value));
    check(VecSet(rigid, 1));
    check(MatMult(a, rigid, applied));
    PetscReal rn{}, vn{}, an{};
    check(VecNorm(applied, NORM_2, &rn));
    check(VecNorm(rigid, NORM_2, &vn));
    check(MatNorm(a, NORM_INFINITY, &an));
    require(rn <= 1e-12 * an * vn, "unconstrained translation is in the kernel");
}

void validate_record(const Observation& o,
                     const std::map<std::string, std::string>& d,
                     const std::string& requested) {
    require(o.solved, "product must observe KSP even after nonconvergence");
    require(std::stoi(d.at("reason")) == o.reason && std::stoi(d.at("iterations")) == o.iterations,
            "diagnostic reason/iterations come from actual KSP");
    near(std::stod(d.at("ksp_residual")), o.ksp_residual, 1e-15, 1e-12, "normalized KSP residual");
    near(std::stod(d.at("true_residual")),
         o.true_residual,
         1e-15,
         1e-10,
         "independent true residual");
    require(d.at("pc") == requested && o.pc == requested, "actual requested AMG PC");
    require(std::stoi(d.at("levels")) == o.levels, "actual hierarchy levels");
    near(std::stod(d.at("operator_complexity")),
         o.complexity,
         1e-12,
         1e-12,
         "actual hierarchy nnz complexity including fine level once");
    double previous = 0;
    for (const auto* key :
         {"rss_after_assembly_mib", "rss_after_setup_mib", "rss_after_solve_mib"}) {
        const auto value = std::stod(d.at(key));
        require(std::isfinite(value) && value > 0 && value >= previous && value <= rss() + 1,
                "RSS fields are cumulative process peaks in MiB");
        previous = value;
    }
    for (const auto* key : {"setup_s", "solve_s"}) {
        const auto value = std::stod(d.at(key));
        require(std::isfinite(value) && value >= 0, "finite nonnegative stage time");
    }
}

void numerical(const std::string& mode) {
    const auto all_start = Clock::now();
    for (double ar : {3.3, 33., 83.}) {
        for (double contrast : {1., 47000.}) {
            resource_gate();
            std::cout << "fixture nx=48 ny=16 nz=8 AR=" << ar << " E_ratio=" << contrast
                      << " nu=.3 alpha_soft=1e-5 alpha_stiff=2e-5 delta_T=100\n";
            Fixture f(ar, contrast);
            // Reuse the LU reference from the GAMG observation for BoomerAMG,
            // and require bit-identical actual matrices/RHS before comparison.
            Matrix reference_a;
            Vector reference_b, lu;
            for (const auto* pc : {"gamg", "boomeramg"}) {
                f.problem.preconditioner = pc;
                Observation o;
                Capture log;
                const auto result =
                    pf::internal::solve_observed(f.grid, f.heat, f.problem, std::ref(o));
                require(o.assembled,
                        "missing product observation: actual pinned matrix/RHS must be exposed; " +
                            (result ? std::string("solve returned without callback")
                                    : result.error().reason));
                if (std::string(pc) == "gamg") {
                    symmetry(o.a);
                    const auto estimates = spectrum(o.a);
                    require(std::isfinite(estimates.low) && estimates.low > 0,
                            "STOP operator gate: constrained signed lambda_min must be positive");
                    check(MatDuplicate(o.a, MAT_COPY_VALUES, &reference_a.value));
                    check(VecDuplicate(o.b, &reference_b.value));
                    check(VecCopy(o.b, reference_b));
                    lu_reference(o.a, o.b, lu);
                } else {
                    PetscBool equal{};
                    check(MatEqual(reference_a, o.a, &equal));
                    require(equal == PETSC_TRUE,
                            "two AMG branches must use identical pinned matrices");
                    check(VecEqual(reference_b, o.b, &equal));
                    require(equal == PETSC_TRUE, "two AMG branches must use identical RHS");
                }
                const auto text = diagnostic(result, log);
                std::cout << "AMG AR=" << ar << " E_ratio=" << contrast << ' ' << text << '\n';
                validate_record(o, fields(text), pc);
                if (result) {
                    require(result.value().reason > 0 && result.value().pc_used == pc,
                            "success requires positive reason and requested PC");
                    require(o.true_residual <= kResidualDoor, "successful solve passes R5");
                }
                if (o.reason > 0 && o.true_residual <= kResidualDoor) {
                    require(static_cast<bool>(result), "converged R5 solve must return success");
                    Vector difference;
                    check(VecDuplicate(lu, &difference.value));
                    check(VecWAXPY(difference, -1, lu, o.x));
                    PetscReal dn{}, xn{};
                    check(VecNorm(difference, NORM_2, &dn));
                    check(VecNorm(lu, NORM_2, &xn));
                    require(xn > 0 && std::isfinite(dn) && dn / xn <= 1e-6,
                            "converged AMG agrees with same-matrix refined LU within 1e-6");
                    std::cout << "AMG relative_solution_error=" << dn / xn << '\n';
                }
                // Nonconvergence is recorded, never hidden or converted into an
                // assertion failure for the thin AR=33/83 cases.
                resource_gate();
            }
            std::cout << "case_peak_rss_mib=" << rss() << " total_seconds=" << seconds(all_start)
                      << '\n';
            resource_gate();
            require(seconds(all_start) <= 1200,
                    "STOP resource gate: six-case budget exceeds 20 minutes");
        }
    }
    if (mode == "sym_spd")
        unpinned_counterexample();
}
// Exploratory only: record outcomes without asserting a numerical premise.
void restart_premise_probe() {
    Fixture f(2, 10, 4, 3, 2);
    auto run = [&](int budget) {
        std::ostringstream diagnostics;
        auto solved = pf::internal::solve_with_restart_budget(
            f.grid, f.heat, f.problem, budget, &diagnostics);
        std::cout << diagnostics.str();
        if (!solved) {
            std::cout << "PROBE solve error\n";
            return 0;
        }
        const auto& r = solved.value();
        // Copy the real production diagnostic field; never infer restarts from iterations.
        const auto diag = diagnostics.str();
        const auto start = diag.find(" restarts=");
        const auto end = start == std::string::npos ? start : diag.find(' ', start + 1);
        const auto restarts =
            start == std::string::npos ? "unavailable" : diag.substr(start + 10, end - start - 10);
        std::cout << std::setprecision(17) << "PROBE rtol=" << f.problem.rtol.value_or(1e-11)
                  << " budget=" << budget << " max_iter=" << f.problem.max_iter.value_or(1000)
                  << " reason=" << r.reason << " iterations=" << r.iterations
                  << " restarts=" << restarts << " ratio=" << r.residual_norm / r.rhs_norm
                  << " rhs_norm=" << r.rhs_norm << " residual_norm=" << r.residual_norm << '\n';
        return r.iterations;
    };
    // No restart means the returned iteration count is exactly that of the first segment.
    const int first_segment_iterations = run(0);
    for (double rtol : {1e-11, 1e-12, 3e-13, 1e-13, 3e-14}) {
        f.problem.rtol = rtol;
        for (int budget : {1, 3})
            run(budget);
    }
    f.problem.rtol.reset();
    f.problem.max_iter = first_segment_iterations + 2;
    run(3);
    f.problem.max_iter.reset();
    run(3);
}
void boundary(const std::string& mode) {
    Fixture f(2, 10, 4, 3, 2);
    if (mode == "zero_rhs_named") {
        std::fill(f.heat.T_cell.begin(), f.heat.T_cell.end(), 0.);
        std::fill(f.heat.T_face.begin(), f.heat.T_face.end(), 0.);
    }
    // Same default tolerances, PC, norm and initial guess as the product.
    auto solved =
        mode == "restart_budget_exhausted"
            ? pf::internal::solve_with_restart_budget(f.grid, f.heat, f.problem, 1, &std::cout)
            : pf::solve(f.grid, f.heat, f.problem);
    auto r = take(std::move(solved), "boundary real solve");
    std::cout << std::setprecision(17) << "BOUNDARY {\"reason\":" << r.reason
              << ",\"rhs_norm\":" << r.rhs_norm << ",\"iterations\":" << r.iterations
              << ",\"residual_norm\":" << r.residual_norm
              << ",\"pc_requested\":\"gamg\",\"pc_used\":\"" << r.pc_used << "\"}\n";
    if (mode == "zero_rhs_named") {
        require(r.zero_rhs && r.reason == 0 && r.iterations == 0, "explicit zero RHS bypass");
        require(r.rhs_norm == 0 && r.residual_norm == 0, "zero norms");
    } else {
        const double ratio = r.residual_norm / r.rhs_norm;
        require(r.reason > 0, "positive KSP reason");
        require(ratio > 1e-12 && ratio <= 1e-7, "actual between-gates residual required");
        if (mode == "restart_budget_exhausted")
            require(ratio > f.problem.rtol.value_or(1e-11),
                    "positive restart budget exhausted while true tolerance unmet");
    }
}
void vem_rtol() {
    // Real path: RunInputs -> product::problem -> solve_observed. For each case rtol the
    // returned field's true residual/rhs must meet that rtol (the realcase gate measures the
    // true residual); the KSP must retain the preconditioned norm.
    Fixture f(2, 10, 4, 3, 2);
    const auto arrays =
        fvm_test::boxes({fvm_test::uniform(4), fvm_test::uniform(3), fvm_test::uniform(2)}, true);
    auto grid = take(fv::build_grid(arrays), "case parameter grid");
    chipcae::solve::RunInputs inputs;
    inputs.linear.preconditioner = "gamg";
    inputs.linear.rtol_present = true;
    for (const auto& entry : arrays.attr_table.entries) {
        chipcae::mesh::Layer layer;
        layer.name = entry.layer;
        layer.material = "synthetic";
        inputs.stack.layers.push_back(layer);
    }
    chipcae::solve::Material material;
    material.E = 2e6;
    material.nu = .3;
    material.alpha = 1e-5;
    inputs.materials.emplace("synthetic", material);
    int failures = 0, norm_failures = 0;
    for (const double case_rtol : {1e-12, 1e-11, 1e-10, 1e-9, 1e-8}) {
        inputs.linear.rtol = case_rtol;
        const auto configured = chipcae::solve::product::problem(inputs, arrays, nullptr, grid);
        f.problem.rtol = configured.rtol;
        bool observed = false;
        PetscReal ksp_rtol{};
        KSPNormType norm{};
        auto result =
            take(pf::internal::solve_observed(f.grid,
                                              f.heat,
                                              f.problem,
                                              [&](bool assembled, Mat, Vec, Vec, KSP ksp) {
                                                  if (assembled)
                                                      return;
                                                  check(KSPGetTolerances(
                                                      ksp, &ksp_rtol, nullptr, nullptr, nullptr));
                                                  check(KSPGetNormType(ksp, &norm));
                                                  observed = true;
                                              }),
                 "configured VEM solve");
        require(observed, "observed actual KSP");
        near(ksp_rtol, case_rtol, 0, case_rtol * 1e-2, "configured rtol reaches KSP");
        const double ratio = result.residual_norm / result.rhs_norm;
        const bool ok = ratio <= case_rtol;
        std::cout << std::setprecision(17) << "case_rtol=" << case_rtol << " KSP rtol=" << ksp_rtol
                  << " norm_type=" << static_cast<int>(norm) << " reason=" << result.reason
                  << " iterations=" << result.iterations << " true residual/rhs=" << ratio
                  << (ok ? " OK" : " FAIL") << '\n';
        failures += ok ? 0 : 1;
        norm_failures += norm == KSP_NORM_PRECONDITIONED ? 0 : 1;
    }
    require(norm_failures == 0, "VEM must retain preconditioned residual");
    require(failures == 0, "returned field true residual/rhs <= configured case rtol");
    // Zero right-hand side (uniform T at reference): must be an explicit zero solution, never NaN.
    std::fill(f.heat.T_cell.begin(), f.heat.T_cell.end(), 0.);
    std::fill(f.heat.T_face.begin(), f.heat.T_face.end(), 0.);
    f.problem.rtol = 1e-12;
    auto zero = take(
        pf::internal::solve_observed(f.grid, f.heat, f.problem, [](bool, Mat, Vec, Vec, KSP) {}),
        "zero-rhs VEM solve");
    double max_abs = 0;
    bool finite = std::isfinite(zero.residual_norm) && std::isfinite(zero.rhs_norm);
    for (const double u : zero.displacement) {
        finite = finite && std::isfinite(u);
        max_abs = std::max(max_abs, std::abs(u));
    }
    std::cout << std::setprecision(17) << "zero rhs: reason=" << zero.reason
              << " iterations=" << zero.iterations << " residual_norm=" << zero.residual_norm
              << " rhs_norm=" << zero.rhs_norm << " max|u|=" << max_abs << '\n';
    require(finite, "zero rhs: every reported value finite (no NaN)");
    require(zero.rhs_norm == 0 && zero.residual_norm == 0,
            "zero rhs: residual and rhs exactly zero");
    // Product contract (product_thermoelastic.cpp:988 `if (!result.zero_rhs)`, test at :383):
    // an entry-wise zero RHS bypasses KSP entirely, so reason stays 0 (never set by PETSc).
    require(zero.zero_rhs && zero.pc_used == "none" && zero.iterations == 0 && zero.reason == 0,
            "zero rhs: explicit zero-solution branch, KSP bypassed");
    require(!zero.displacement.empty() && max_abs == 0, "zero rhs: explicit zero solution");
}
} // namespace

int main(int argc, char** argv) {
    fvm_test::PetscSession session(argc, argv);
    check(PetscPushErrorHandler(PetscReturnErrorHandler, nullptr));
    std::cout << std::setprecision(17);
    fvm_test::Suite suite;
    const std::string mode = argc == 2 ? argv[1] : "";
    suite.run("vem_thin_amg_" + mode, [&] {
        if (mode == "restart_premise_probe")
            restart_premise_probe();
        else if (mode == "between_gates_rejected" || mode == "restart_budget_exhausted" ||
                 mode == "zero_rhs_named")
            boundary(mode);
        else if (mode == "vem_rtol")
            vem_rtol();
        else if (mode == "diag")
            diag();
        else if (mode == "options")
            options();
        else {
            require(mode == "sym_spd" || mode == "lu_ref" || mode == "amg_record",
                    "known test mode");
            numerical(mode);
        }
    });
    check(PetscPopErrorHandler());
    return suite.finish();
}
