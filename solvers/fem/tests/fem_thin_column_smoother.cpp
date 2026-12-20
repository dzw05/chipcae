#include "chipcae/solvers/fem/product_thermoelastic.hpp"
#include "fvm_test_util.hpp"
#include "product_gamg_column_smoother.hpp"

#include <chrono>
#include <cstdio>
#include <deque>
#include <memory>
#include <petscksp.h>
#include <string_view>
#include <sys/resource.h>

namespace pf = chipcae::solvers::fem::product;
namespace fv = chipcae::solvers::fvm;

// Existing internal observer. The product owns every object passed to the callback.
namespace chipcae::solvers::fem::product::internal {
mesh::Expected<Result> solve_observed(const fvm::FvGrid&,
                                      const fvm::ThermalResult&,
                                      const Problem&,
                                      const std::function<void(bool, Mat, Vec, Vec, KSP)>&);
}

namespace {
using fvm_test::near;
using fvm_test::require;
using fvm_test::take;
using Clock = std::chrono::steady_clock;

double seconds(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

void check(PetscErrorCode code) {
    require(code == PETSC_SUCCESS, "PETSc error " + std::to_string(code));
}

struct Fixture {
    fv::FvGrid grid;
    fv::ThermalResult heat;
    pf::Problem problem;

    explicit Fixture(const chipcae::mesh::HexMeshArrays& boxes) {
        grid = take(fv::build_grid(boxes), "synthetic FV grid");
        heat.T_cell.assign(grid.cv_volume.size(), 120);
        heat.T_face.assign(grid.faces.size(), 120);
        problem.reference_temperature = 20;
        problem.heat_capacity.assign(grid.cv_volume.size(), 1);
        problem.preconditioner = "gamg";
        problem.rtol = 1e-12;
        problem.max_iter = 1000;
        for (std::size_t cv = 0; cv < grid.cv_volume.size(); ++cv) {
            const auto e = static_cast<std::size_t>(grid.cv_elem[cv]);
            const auto lo = fvm_test::vertex(boxes, e, 0), hi = fvm_test::vertex(boxes, e, 6);
            pf::Cell cell;
            cell.kind = pf::Kind::Hex27;
            cell.footprint = {{lo[0], lo[1]}, {hi[0], lo[1]}, {hi[0], hi[1]}, {lo[0], hi[1]}};
            cell.z0 = lo[2];
            cell.z1 = hi[2];
            cell.eta = 1;
            cell.source_cv = cv;
            cell.parent_elem_gid = grid.cv_elem_gid[cv];
            // Use Cartesian indices, independent of the FV helper's Morton numbering.
            const auto index = [&](std::size_t d) {
                const auto& axis = boxes.axes[d];
                return std::lower_bound(axis.begin(), axis.end(), lo[d]) - axis.begin();
            };
            const bool copper = (index(0) + 2 * index(1) + index(2)) % 4 == 0;
            cell.material =
                copper ? pf::Material{110e9, .34, 17e-6} : pf::Material{25e9, .30, 14e-6};
            problem.cells.push_back(cell);
        }
        problem.essential = [lx = boxes.axes[0].back(), ly = boxes.axes[1].back()](
                                const pf::Point& x, std::size_t d) -> std::optional<double> {
            const auto at = [&](double a, double b) {
                return std::hypot(x[0] - a, x[1] - b, x[2]) < 1e-14;
            };
            if (at(0, 0) || (at(lx, 0) && d >= 1) || (at(lx, ly) && d == 2))
                return 0.;
            return std::nullopt;
        };
    }
};

Fixture thin_plate() {
    std::vector<double> xy, z{0};
    for (int i = 0; i <= 4; ++i)
        xy.push_back(i * 1250e-6);
    for (double thickness : {18., 35., 35.71, 64.29, 18., 35., 35.71, 64.29})
        z.push_back(z.back() + thickness * 1e-6);
    return Fixture(fvm_test::boxes({xy, xy, z}, true));
}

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
using Blocks = std::vector<std::vector<PetscInt>>;

double peak_mib() {
    rusage usage{};
    require(getrusage(RUSAGE_SELF, &usage) == 0, "getrusage");
#if defined(__APPLE__)
    return static_cast<double>(usage.ru_maxrss) / (1024 * 1024);
#else
    return static_cast<double>(usage.ru_maxrss) / 1024;
#endif
}

PC pc_of(KSP ksp) {
    PC pc{};
    check(KSPGetPC(ksp, &pc));
    return pc;
}

std::string type_of(PC pc) {
    PCType name{};
    check(PCGetType(pc, &name));
    return name ? name : "";
}

std::string type_of(KSP ksp) {
    KSPType name{};
    check(KSPGetType(ksp, &name));
    return name ? name : "";
}

KSP level_solver(PC mg, PetscInt level) {
    KSP ksp{};
    if (level == 0)
        check(PCMGGetCoarseSolve(mg, &ksp));
    else
        check(PCMGGetSmoother(mg, level, &ksp));
    return ksp;
}

double norm(Vec x) {
    PetscReal result{};
    check(VecNorm(x, NORM_2, &result));
    require(std::isfinite(result), "finite vector norm");
    return result;
}

double relative(double error, double scale) {
    return scale > 0 ? error / scale : error;
}

double residual(Mat a, Vec b, Vec x) {
    Vector r;
    check(VecDuplicate(b, &r.value));
    check(MatMult(a, x, r));
    check(VecAXPY(r, -1, b));
    return relative(norm(r), norm(b));
}

void same_matrix(Mat a, Mat b, const std::string& label) {
    PetscInt m{}, n{}, rows{}, cols{};
    check(MatGetSize(a, &m, &n));
    check(MatGetSize(b, &rows, &cols));
    require(m == rows && n == cols, label + " dimensions");
    PetscBool same{};
    check(MatEqual(a, b, &same));
    require(same, label + " entries");
}

std::span<const Vec> rigid_modes(Mat a) {
    MatNullSpace space{};
    check(MatGetNearNullSpace(a, &space));
    require(space, "near nullspace attached");
    const Vec* modes{};
    PetscInt count{};
    PetscBool constant{};
    check(MatNullSpaceGetVecs(space, &constant, &count, &modes));
    require(!constant && count == 6, "six explicit rigid modes without an extra constant");
    return {modes, 6};
}

struct System {
    Matrix a;
    Vector b;

    void copy(Mat matrix, Vec rhs) {
        require(!a.value && norm(rhs) > 0, "one assembly with nonzero thermal load");
        check(MatDuplicate(matrix, MAT_COPY_VALUES, &a.value));
        check(VecDuplicate(rhs, &b.value));
        check(VecCopy(rhs, b));
        // MatDuplicate alone need not give the control independent mode vectors.
        const auto source = rigid_modes(matrix);
        std::array<Vector, 6> storage;
        std::array<Vec, 6> modes{};
        for (std::size_t i = 0; i < modes.size(); ++i) {
            check(VecDuplicate(source[i], &storage[i].value));
            check(VecCopy(source[i], storage[i]));
            modes[i] = storage[i];
        }
        Handle<MatNullSpace, MatNullSpaceDestroy> space;
        check(MatNullSpaceCreate(PETSC_COMM_SELF, PETSC_FALSE, 6, modes.data(), &space.value));
        check(MatSetNearNullSpace(a, space));
        verify(matrix, rhs);
    }

    void verify(Mat matrix, Vec rhs) const {
        require(a.value != matrix && b.value != rhs, "controls own independent A and b");
        PetscInt bs{}, copy_bs{}, n{}, begin{}, end{};
        check(MatGetBlockSize(matrix, &bs));
        check(MatGetBlockSize(a, &copy_bs));
        check(MatGetSize(matrix, &n, nullptr));
        check(MatGetOwnershipRange(matrix, &begin, &end));
        int size{};
        MPI_Comm_size(PetscObjectComm(reinterpret_cast<PetscObject>(matrix)), &size);
        require(bs == 3 && copy_bs == 3 && n == 4131 && size == 1 && begin == 0 && end == n,
                "COMM_SELF owns the entire 4131-row system with block size three");
        same_matrix(a, matrix, "constrained operator");
        PetscBool same{};
        check(VecEqual(b, rhs, &same));
        require(same, "unchanged constrained RHS");
        const auto source = rigid_modes(matrix), duplicate = rigid_modes(a);
        for (std::size_t i = 0; i < source.size(); ++i) {
            check(VecEqual(source[i], duplicate[i], &same));
            require(same && source[i] != duplicate[i], "independent identical near-null mode");
            for (std::size_t j = 0; j <= i; ++j) {
                PetscScalar dot{};
                check(VecDot(duplicate[i], duplicate[j], &dot));
                near(dot, i == j ? 1. : 0., 1e-10, 5.5e-6, "orthonormal rigid modes");
            }
        }
    }
};

Blocks read_blocks(const pf::internal::ColumnPartition& partition, PetscInt begin, PetscInt end) {
    Blocks blocks;
    std::set<PetscInt> seen;
    for (IS is : partition.blocks) {
        PetscInt count{};
        check(ISGetLocalSize(is, &count));
        require(count > 0, "never register an empty fragment");
        const PetscInt* indices{};
        check(ISGetIndices(is, &indices));
        blocks.emplace_back(indices, indices + count);
        check(ISRestoreIndices(is, &indices));
        for (auto row : blocks.back()) {
            require(row >= begin && row < end, "column contains only owned rows");
            require(seen.insert(row).second, "disjoint column IS");
        }
    }
    require(seen.size() == static_cast<std::size_t>(end - begin), "exact coverage of owned rows");
    return blocks;
}

// PETSc exposes the active Chebyshev targets and transform through its ASCII
// viewer. Compare the two live views on this build, without resetting an estimator
// or calling GetSmootherUp (which can create a distinct post-smoother).
std::string spectrum_and_cycle(KSP ksp) {
    auto close = [](FILE* stream) { std::fclose(stream); };
    std::unique_ptr<FILE, decltype(close)> file(std::tmpfile());
    require(file != nullptr, "temporary KSP view");
    Handle<PetscViewer, PetscViewerDestroy> viewer;
    check(PetscViewerASCIIOpenWithFILE(PETSC_COMM_SELF, file.get(), &viewer.value));
    check(KSPView(ksp, viewer));
    check(PetscViewerFlush(viewer));
    std::rewind(file.get());
    std::string settings;
    char line[1024];
    while (std::fgets(line, sizeof(line), file.get())) {
        std::cout << line;
        const std::string_view text(line);
        for (auto key :
             {"eigenvalue", "Chebyshev polynomial", "Up solver", "cycles=", "Cycles per"})
            if (text.find(key) != text.npos)
                settings += line;
    }
    require(settings.find("eigenvalue targets") != settings.npos &&
                settings.find("transform") != settings.npos,
            "observed Chebyshev spectrum");
    return settings;
}

struct Hierarchy {
    std::deque<Matrix> operators, interpolation;
    std::vector<std::string> settings;
    std::string spectrum, finest_pc;

    void record(KSP ksp, bool finest) {
        KSPNormType norm_type{};
        PCSide side{};
        PetscBool nonzero{};
        PetscReal rtol{}, atol{}, dtol{};
        PetscInt steps{};
        check(KSPGetTolerances(ksp, &rtol, &atol, &dtol, &steps));
        check(KSPGetNormType(ksp, &norm_type));
        check(KSPGetPCSide(ksp, &side));
        check(KSPGetInitialGuessNonzero(ksp, &nonzero));
        auto pc = pc_of(ksp);
        std::ostringstream out;
        out << type_of(ksp) << ' ' << (finest ? "" : type_of(pc)) << ' ' << norm_type << ' ' << side
            << ' ' << nonzero << ' ' << steps << ' ' << std::setprecision(17) << rtol << ' ' << atol
            << ' ' << dtol;
        settings.push_back(out.str());
        if (type_of(pc) == PCBJACOBI) {
            KSP* sub{};
            PetscInt count{};
            check(PCBJacobiGetSubKSP(pc, &count, nullptr, &sub));
            for (PetscInt j = 0; j < count; ++j)
                record(sub[j], false);
        }
    }

    PC capture(KSP ksp, Mat a) {
        const auto mg = pc_of(ksp);
        require(type_of(ksp) == KSPCG && type_of(mg) == PCGAMG, "live CG/GAMG");
        PetscReal rtol{}, atol{};
        PetscInt steps{}, levels{};
        PetscBool nonzero{};
        KSPNormType norm_type{};
        PCSide side{};
        check(KSPGetTolerances(ksp, &rtol, &atol, nullptr, &steps));
        check(KSPGetInitialGuessNonzero(ksp, &nonzero));
        check(KSPGetNormType(ksp, &norm_type));
        check(KSPGetPCSide(ksp, &side));
        near(rtol, 1e-12, 0, 0, "unchanged rtol");
        near(atol, 0, 0, 0, "unchanged atol");
        require(!nonzero && steps == 1000 && side == PC_LEFT &&
                    norm_type == KSP_NORM_PRECONDITIONED,
                "zero guess, 1000 iterations and left preconditioned norm");
        check(PCMGGetLevels(mg, &levels));
        require(levels > 1, "plate must have a finest smoother");
        spectrum = spectrum_and_cycle(ksp);
        record(ksp, false);
        for (PetscInt i = 0; i < levels; ++i) {
            auto solver = level_solver(mg, i);
            const bool finest = i + 1 == levels;
            record(solver, finest);
            Mat op{};
            check(KSPGetOperators(solver, &op, nullptr));
            if (finest) {
                require(type_of(solver) == KSPCHEBYSHEV && op == a,
                        "finest Chebyshev on original A");
                finest_pc = type_of(pc_of(solver));
            } else
                check(MatDuplicate(op, MAT_COPY_VALUES, &operators.emplace_back().value));
            if (i > 0) {
                Mat p{};
                check(PCMGGetInterpolation(mg, i, &p));
                check(MatDuplicate(p, MAT_COPY_VALUES, &interpolation.emplace_back().value));
            }
        }
        return pc_of(level_solver(mg, levels - 1));
    }

    void compare(const Hierarchy& old) const {
        require(operators.size() == old.operators.size(), "unchanged GAMG level count");
        for (std::size_t i = 0; i < operators.size(); ++i) {
            same_matrix(operators[i], old.operators[i], "coarse operator " + std::to_string(i));
            same_matrix(
                interpolation[i], old.interpolation[i], "interpolation " + std::to_string(i));
        }
        require(settings == old.settings, "unchanged level KSPs, norms, degrees and coarse PCs");
        require(spectrum == old.spectrum, "unchanged cycle, pre/post smoothing and spectrum");
    }
};

void jacobi_control(const System& system, const Hierarchy& product) {
    const auto start = Clock::now();
    Handle<PetscOptions, PetscOptionsDestroy> options;
    Solver solver;
    Vector x;
    check(PetscOptionsCreate(&options.value));
    check(KSPCreate(PETSC_COMM_SELF, &solver.value));
    check(PetscObjectSetOptions(reinterpret_cast<PetscObject>(solver.value), options));
    check(KSPSetOptionsPrefix(solver, "vem_"));
    check(KSPSetType(solver, KSPCG));
    check(KSPSetOperators(solver, system.a, system.a));
    auto mg = pc_of(solver);
    check(PetscObjectSetOptions(reinterpret_cast<PetscObject>(mg), options));
    check(PCSetType(mg, PCGAMG));
    check(PCGAMGSetGraphSymmetrize(mg, PETSC_TRUE));
    check(KSPSetTolerances(solver, 1e-12, 0, PETSC_DEFAULT, 1000));
    check(KSPSetSkipPCSetFromOptions(solver, PETSC_TRUE));
    check(KSPSetFromOptions(solver));
    check(VecDuplicate(system.b, &x.value));
    check(VecSet(x, 0));
    const auto setup = Clock::now();
    check(KSPSetUp(solver));
    const auto setup_s = seconds(setup);
    const auto solve = Clock::now();
    check(KSPSolve(solver, system.b, x));
    const auto solve_s = seconds(solve);
    PetscInt steps{};
    KSPConvergedReason reason{};
    check(KSPGetConvergedReason(solver, &reason));
    check(KSPGetIterationNumber(solver, &steps));
    const auto r = residual(system.a, system.b, x);
    std::cout << "old Jacobi control (expected exhaustion) reason=" << reason
              << " iterations=" << steps << " true_rel_residual=" << r << " setup_s=" << setup_s
              << " solve_s=" << solve_s << " wall_s=" << seconds(start)
              << " peak_mib=" << peak_mib() << '\n';
    Hierarchy old;
    old.capture(solver, system.a);
    require(old.finest_pc == PCJACOBI, "control must have point Jacobi");
    product.compare(old);
    require(reason == KSP_DIVERGED_ITS && steps == 1000 && std::isfinite(r),
            "old point Jacobi must exhaust the unchanged iteration budget");
}

void lu_reference(const System& system, Vector& x) {
    Solver lu;
    check(KSPCreate(PETSC_COMM_SELF, &lu.value));
    check(KSPSetOperators(lu, system.a, system.a));
    check(KSPSetType(lu, KSPPREONLY));
    check(PCSetType(pc_of(lu), PCLU));
    check(VecDuplicate(system.b, &x.value));
    check(KSPSolve(lu, system.b, x));
    KSPConvergedReason reason{};
    check(KSPGetConvergedReason(lu, &reason));
    const auto r = residual(system.a, system.b, x);
    std::cout << "independent PREONLY/LU reason=" << reason << " true_rel_residual=" << r << '\n';
    require(reason > 0 && std::isfinite(r) && r <= 1e-10, "LU reference true residual <= 1e-10");
}

void verify_fixed_row(const System& system, Vec lu, PetscInt index, double prescribed) {
    PetscInt count{};
    const PetscInt* cols{};
    const PetscScalar* entries{};
    check(MatGetRow(system.a, index, &count, &cols, &entries));
    double diagonal = 0, off_diagonal = 0;
    for (PetscInt j = 0; j < count; ++j) {
        if (cols[j] == index)
            diagonal = entries[j];
        else
            off_diagonal += std::abs(entries[j]);
    }
    check(MatRestoreRow(system.a, index, &count, &cols, &entries));
    near(diagonal, 1, 1e-12, 0, "fixed unit diagonal");
    near(off_diagonal, 0, 1e-12, 0, "fixed row has no coupling");
    PetscScalar value{};
    check(VecGetValues(lu, 1, &index, &value));
    near(value, prescribed, 1e-12, 0, "fixed LU displacement");
    check(VecGetValues(system.b, 1, &index, &value));
    near(value, 0, 1e-12, 0, "fixed RHS");
    for (Vec mode : rigid_modes(system.a)) {
        check(VecGetValues(mode, 1, &index, &value));
        near(value, 0, 1e-12, 0, "fixed component excluded from rigid mode");
    }
}

void verify_plate(const pf::Result& result,
                  const pf::Problem& problem,
                  const Blocks& blocks,
                  const System& system,
                  Vec lu) {
    require(result.nodes.size() == 1377 && result.displacement.size() == 4131 &&
                result.free_dofs == 4131 - 6 && blocks.size() == 81,
            "9 by 9 by 17 Hex27 nodes and 81 columns");
    // Map the structured lattice independently. Each column must contain all
    // three components at every z in increasing (z, global dof) order.
    std::set<std::pair<long long, long long>> locations;
    std::size_t fixed = 0;
    for (const auto& block : blocks) {
        require(block.size() == 51, "17 complete three-component nodes per column");
        const auto& base = result.nodes[static_cast<std::size_t>(block.front()) / 3];
        const auto ix = std::llround(base[0] / 625e-6), iy = std::llround(base[1] / 625e-6);
        require(ix >= 0 && ix <= 8 && iy >= 0 && iy <= 8 && locations.emplace(ix, iy).second,
                "unique lattice column");
        double previous_z = -1;
        for (std::size_t k = 0; k < block.size(); k += 3) {
            const auto row = static_cast<std::size_t>(block[k]);
            const auto& node = result.nodes[row / 3];
            near(node[0], static_cast<double>(ix) * 625e-6, 1e-12, 0, "column x");
            near(node[1], static_cast<double>(iy) * 625e-6, 1e-12, 0, "column y");
            require(row % 3 == 0 && node[2] > previous_z, "ascending thickness nodes");
            previous_z = node[2];
            for (std::size_t d = 0; d < 3; ++d) {
                require(static_cast<std::size_t>(block[k + d]) == row + d, "xyz in order");
                if (auto prescribed = problem.essential(node, d)) {
                    ++fixed;
                    near(result.displacement[row + d], *prescribed, 1e-12, 0, "fixed displacement");
                    verify_fixed_row(system, lu, block[k + d], *prescribed);
                }
            }
        }
    }
    require(fixed == 6, "all six fixed components remain in the column IS");
    const PetscScalar* reference{};
    check(VecGetArrayRead(lu, &reference));
    double error = 0;
    for (std::size_t i = 0; i < result.displacement.size(); ++i)
        error = std::hypot(error, result.displacement[i] - PetscRealPart(reference[i]));
    check(VecRestoreArrayRead(lu, &reference));
    const auto ratio = relative(error, norm(lu));
    std::cout << "displacement_error=" << ratio << " block_length=51 local_splits=0"
              << " dense_factor_entries=" << blocks.size() * 51 * 51 << '\n';
    require(std::isfinite(ratio) && ratio <= 1e-6, "product displacement agrees with LU");
}

void acceptance() {
    int rank{};
    MPI_Comm_rank(PETSC_COMM_WORLD, &rank);
    const auto fixture = thin_plate();
    System system;
    Hierarchy product;
    Blocks blocks;
    PetscInt steps{};
    KSPConvergedReason reason{};
    double r{};
    const auto start = Clock::now();
    auto result = pf::internal::solve_observed(
        fixture.grid,
        fixture.heat,
        fixture.problem,
        [&](bool assembled, Mat a, Vec b, Vec x, KSP ksp) {
            if (assembled) {
                system.copy(a, b);
                return;
            }
            system.verify(a, b);
            check(KSPGetIterationNumber(ksp, &steps));
            check(KSPGetConvergedReason(ksp, &reason));
            r = residual(system.a, system.b, x);
            std::cout << "rank=" << rank << " product reason=" << reason << " iterations=" << steps
                      << " true_rel_residual=" << r << " peak_mib=" << peak_mib() << '\n';
            auto finest = product.capture(ksp, a);
            if (product.finest_pc == PCSHELL) {
                const auto* partition = pf::internal::column_partition(finest);
                require(partition && partition->split_columns == 0,
                        "applicable complete COMM_SELF columns");
                blocks = read_blocks(*partition, 0, 4131);
            }
            std::cout << "COMM_SELF ownership=[0,4131) finest_pc=" << product.finest_pc
                      << " columns=" << blocks.size() << " wall_s=" << seconds(start) << '\n';
        });
    // Run both controls even when the product rejected the exhausted iterate.
    // Never substitute either control's result for the required product Result.
    if (!result)
        std::cerr << "product rejected: " << result.error().reason << '\n';
    if (product.finest_pc.empty())
        throw std::runtime_error(result ? "missing GAMG observation" : result.error().reason);
    System direct;
    direct.copy(system.a, system.b);
    jacobi_control(system, product);
    direct.verify(system.a, system.b);
    Vector reference;
    lu_reference(direct, reference);
    const auto solution = take(std::move(result), "thin Hex27 CG/GAMG must converge");
    require(reason > 0 && steps <= 1000 && solution.reason == reason &&
                solution.iterations == steps && solution.pc_used == "gamg",
            "positive product CG/GAMG reason");
    require(std::isfinite(r) && r <= 1e-7, "independent true relative residual <= 1e-7");
    require(product.finest_pc == PCSHELL, "applicable plate must use the column shell");
    verify_plate(solution, fixture.problem, blocks, system, reference);
}

using Nodes = std::vector<pf::Point>;
using Indices = std::vector<std::size_t>;
using Components = std::map<std::size_t, Indices>;

void representatives() {
    constexpr double tol = 1e-12;
    const double outside = std::nextafter(tol, std::numeric_limits<double>::infinity());
    const Blocks first_pair{{0, 1, 2, 3, 4, 5}, {6, 7, 8}};
    const Blocks first_last{{0, 1, 2, 6, 7, 8}, {3, 4, 5}};
    auto group = [](const Nodes& nodes, const Indices& order, const Components& components) {
        const auto columns = pf::internal::group_columns(nodes, order, components, 0, 9);
        return read_blocks(columns, 0, 9);
    };
    const Indices order{0, 1, 2};
    const Components connected{{0, order}};
    for (std::size_t d : {0u, 1u}) {
        Nodes nodes{{0, 0, 0}, {0, 0, 1}, {0, 0, 2}};
        nodes[1][d] = tol;
        nodes[2][d] = outside;
        require(group(nodes, order, connected) == first_pair,
                "inclusive tolerance and nextafter outside");
        nodes[1][d] = 1.5e-12;
        nodes[2][d] = .75e-12;
        require(group(nodes, order, connected) == first_last,
                "ambiguous node joins earliest representative");
        require(group(nodes, {1, 0, 2}, connected) == first_last,
                "stable master order breaks ties");
    }
    require(group({{-8, 2, 0}, {-8 + 7e-12, 2 + 1.5e-12, 1}, {-8, 2 + 3e-12, 2}},
                  order,
                  connected) == first_pair,
            "independent relative coordinate tolerances");
    require(group({{0, 0, 0}, {0, 0, 1}, {0, 0, 2}}, order, {{0, {0, 2}}, {1, {1}}}) == first_last,
            "coincident footprint in disconnected components");
    require(group({{0, 0, 1}, {0, 0, 0}, {tol, 0, 1}}, order, connected) ==
                Blocks{{3, 4, 5, 0, 1, 2, 6, 7, 8}},
            "equal heights use global DOF order");
}

const Nodes points{{0, 0, 2}, {1, 0, 0}, {0, 0, 0}, {0, 0, 1}};
const Blocks complete{{6, 7, 8, 9, 10, 11, 0, 1, 2}, {3, 4, 5}};

pf::internal::ColumnPartition partition_for(PetscInt begin, PetscInt end) {
    const Indices masters{0, 1, 2, 3};
    return pf::internal::group_columns(points, masters, {{0, masters}}, begin, end);
}

void ownership() {
    const auto columns = partition_for(0, 12);
    require(read_blocks(columns, 0, 12) == complete && columns.split_columns == 0,
            "z order, noncontiguous variable lengths and singleton");
    const Indices duplicate{0, 1, 2, 3, 0};
    auto repeated = pf::internal::group_columns(points, duplicate, {{0, {0, 1, 2, 3, 4}}}, 0, 12);
    require(read_blocks(repeated, 0, 12) == complete, "duplicate master registered once");
    const Indices interleaved{0, 1, 0, 2, 3};
    auto interior = pf::internal::group_columns(points, interleaved, {{0, {0, 1, 2, 3, 4}}}, 0, 12);
    require(read_blocks(interior, 0, 12) == complete && interior.split_columns == 0,
            "a repeated master cannot displace later owned rows");
    const Indices order{1, 3, 0, 2};
    auto permuted = pf::internal::group_columns(points, order, {{0, {0, 1, 2, 3}}}, 0, 12);
    auto mapped = read_blocks(permuted, 0, 12);
    for (auto& block : mapped)
        for (auto& row : block)
            row = static_cast<PetscInt>(3 * order[static_cast<std::size_t>(row) / 3]) + row % 3;
    require(mapped == Blocks{complete[1], complete[0]}, "inverse permutation preserves membership");
    const auto left = partition_for(0, 7), right = partition_for(7, 12),
               empty = partition_for(12, 12);
    require(read_blocks(left, 0, 7) == Blocks{{6, 0, 1, 2}, {3, 4, 5}} && left.split_columns == 1,
            "first owner cuts a node after x");
    require(read_blocks(right, 7, 12) == Blocks{{7, 8, 9, 10, 11}} && right.split_columns == 1,
            "second owner starts with y, z");
    require(empty.blocks.empty() && empty.split_columns == 0, "empty owner has no IS");
}

// Strictly diagonally dominant, with cross-column coupling and two partially
// fixed nodes. The singular variant zeros one row and column of the singleton.
double entry(PetscInt i, PetscInt j, bool singular) {
    if (singular && (i == 5 || j == 5))
        return 0;
    if (i == 2 || j == 2 || i == 4 || j == 4)
        return i == j ? 1 : 0;
    return i == j ? 16. + i : -.1 * (1 + (i + j) % 7);
}

void check_action(PC pc, Mat a, PetscInt begin, PetscInt end) {
    std::array<Vector, 2> x, y;
    for (std::size_t k = 0; k < x.size(); ++k) {
        check(MatCreateVecs(a, &x[k].value, &y[k].value));
        PetscScalar* values{};
        check(VecGetArray(x[k], &values));
        for (auto row = begin; row < end; ++row)
            values[row - begin] = k ? std::cos(.4 * (row + 1)) : std::sin(.73 * (row + 1));
        check(VecRestoreArray(x[k], &values));
        check(VecSet(y[k], std::numeric_limits<double>::quiet_NaN()));
        check(PCApply(pc, x[k], y[k]));
    }
    PetscScalar xx{}, yy{}, xy{}, yx{};
    check(VecDot(x[0], y[0], &xx));
    check(VecDot(x[1], y[1], &yy));
    check(VecDot(x[0], y[1], &xy));
    check(VecDot(x[1], y[0], &yx));
    require(std::isfinite(xx) && xx > 0 && std::isfinite(yy) && yy > 0, "positive quadratic forms");
    near(xy, yx, 1e-10, 5.5e-6, "symmetric bilinear form");

    // Build the oracle by explicit set intersection, never from the PC's IS.
    Blocks expected;
    std::size_t splits = 0;
    for (auto block : complete) {
        const auto remote =
            std::erase_if(block, [=](auto row) { return row < begin || row >= end; });
        if (block.empty())
            continue;
        if (remote)
            ++splits;
        expected.push_back(block);
        const auto n = block.size();
        std::vector<std::vector<double>> principal(n, std::vector<double>(n));
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = 0; j < n; ++j)
                principal[i][j] = entry(block[i], block[j], false);
        for (std::size_t k = 0; k < x.size(); ++k) {
            std::vector<double> rhs(n), actual(n);
            check(VecGetValues(x[k], static_cast<PetscInt>(n), block.data(), rhs.data()));
            check(VecGetValues(y[k], static_cast<PetscInt>(n), block.data(), actual.data()));
            const auto reference = fvm_test::dense_solve(principal, rhs);
            for (std::size_t i = 0; i < n; ++i)
                near(actual[i], reference[i], 1e-10, 5.5e-6, "independent principal block solve");
        }
    }
    const auto* partition = pf::internal::column_partition(pc);
    require(partition && read_blocks(*partition, begin, end) == expected, "applied shell IS");
    require(partition->split_columns == splits,
            "only partially owned nonempty columns count as local splits");
    std::cout << "helper ownership=[" << begin << ',' << end << ") blocks=" << expected.size()
              << " local_splits=" << partition->split_columns << '\n';
}

enum class Case { Regular, EmptyOwner, Singular, OneLevel };

void helper(Case test) {
    auto comm =
        test == Case::Regular || test == Case::EmptyOwner ? PETSC_COMM_WORLD : PETSC_COMM_SELF;
    int rank{}, size{};
    MPI_Comm_rank(comm, &rank);
    MPI_Comm_size(comm, &size);
    // At np2, use both a non-node-aligned split and a genuinely empty rank.
    const PetscInt owned = test == Case::EmptyOwner ? (rank == 0 ? 12 : 0)
                           : size == 2              ? (rank == 0 ? 7 : 5)
                                                    : PETSC_DECIDE;
    Matrix a;
    check(MatCreateAIJ(comm, owned, owned, 12, 12, 12, nullptr, 12, nullptr, &a.value));
    PetscInt begin{}, end{};
    check(MatGetOwnershipRange(a, &begin, &end));
    for (auto i = begin; i < end; ++i)
        for (PetscInt j = 0; j < 12; ++j)
            check(MatSetValue(a, i, j, entry(i, j, test == Case::Singular), INSERT_VALUES));
    check(MatAssemblyBegin(a, MAT_FINAL_ASSEMBLY));
    check(MatAssemblyEnd(a, MAT_FINAL_ASSEMBLY));
    Handle<PC, PCDestroy> mg;
    check(PCCreate(comm, &mg.value));
    check(PCSetType(mg, PCMG));
    check(PCSetOperators(mg, a, a));
    const bool single = test == Case::OneLevel;
    check(PCMGSetLevels(mg, single ? 1 : 2, nullptr));
    auto solver = level_solver(mg, single ? 0 : 1);
    check(KSPSetType(solver, single ? KSPPREONLY : KSPCHEBYSHEV));
    check(KSPSetOperators(solver, a, a));
    check(PCSetType(pc_of(solver), single ? PCLU : PCJACOBI));
    std::cout << "helper rank=" << rank << " size=" << size << " ownership=[" << begin << ',' << end
              << ") levels=" << (single ? 1 : 2) << '\n';
    auto configured = pf::internal::configure_finest_column_pc(mg, partition_for(begin, end));
    if (test == Case::Singular) {
        fvm_test::rejected(configured, "singular column");
        const auto& why = configured.error().reason;
        require(configured.error().path == "vem/solver" && why.find("block 1") != why.npos &&
                    (why.find("LU") != why.npos || why.find("factor") != why.npos),
                "preserve LU failure and failing block 1, got " + why);
        return;
    }
    if (single) {
        require(!take(std::move(configured), "single-level status") &&
                    type_of(solver) == KSPPREONLY && type_of(pc_of(solver)) == PCLU,
                "one-level hierarchy retains its coarse solve");
        return;
    }
    const int local = configured && configured.value() && type_of(pc_of(solver)) == PCSHELL;
    int all{};
    MPI_Allreduce(&local, &all, 1, MPI_INT, MPI_MIN, comm);
    require(all,
            configured ? "finest PC must be the column shell on every owner"
                       : configured.error().reason);
    check_action(pc_of(solver), a, begin, end);
}

pf::Result solve_multilevel(const Fixture& f, const std::function<void(PC)>& inspect) {
    bool observed = false;
    auto solution =
        take(pf::internal::solve_observed(
                 f.grid,
                 f.heat,
                 f.problem,
                 [&](bool assembled, Mat, Vec, Vec, KSP ksp) {
                     if (assembled)
                         return;
                     auto mg = pc_of(ksp);
                     require(type_of(ksp) == KSPCG && type_of(mg) == PCGAMG, "live CG/GAMG");
                     PetscInt levels{};
                     check(PCMGGetLevels(mg, &levels));
                     require(levels > 1, "geometry exercises multilevel GAMG");
                     const auto finest = level_solver(mg, levels - 1);
                     require(type_of(finest) == KSPCHEBYSHEV, "finest Chebyshev retained");
                     inspect(pc_of(finest));
                     observed = true;
                 }),
             "multilevel product solve");
    require(observed && solution.reason > 0 && solution.pc_used == "gamg",
            "observed CG/GAMG solve succeeds");
    return solution;
}

void unchanged_path(const Fixture& f) {
    solve_multilevel(f, [](PC pc) {
        require(type_of(pc) == PCJACOBI, "ineligible geometry retains point Jacobi");
    });
}

// After removing a mechanical cell, give each remaining cell its own matching
// thermal CV so the quadrature still covers that CV's full measure.
void rebuild_thermal_grid(Fixture& f) {
    std::vector<fvm_test::Poly> cells;
    for (auto& cell : f.problem.cells) {
        cell.source_cv = cells.size();
        cells.push_back(fvm_test::prism(cell.footprint, cell.z0, cell.z1));
        cell.parent_elem_gid = 0;
    }
    f.grid = fvm_test::hand_grid(fvm_test::cube(1), cells);
    f.problem.heat_capacity.assign(cells.size(), 1);
    f.heat.T_cell.assign(cells.size(), 120);
    f.heat.T_face.assign(f.grid.faces.size(), 120);
}

void disconnected_stacks() {
    // The gap separates a one-layer stack from a two-layer stack. Every
    // planar Q2 site occurs in both bodies, with 3 and 5 distinct heights.
    Fixture f(fvm_test::boxes({{0, 1}, {0, 1}, {0, .25, .5, .75, 1}}, true));
    f.problem.cells.erase(f.problem.cells.begin() + 1);
    rebuild_thermal_grid(f);
    fvm_test::rejected(pf::solve(f.grid, f.heat, f.problem), "free upper stack", "rigid mode");
    f.problem.essential = [bottom = f.problem.essential](pf::Point x, std::size_t d) {
        if (x[2] >= .5)
            x[2] -= .5;
        return bottom(x, d);
    };
    Blocks blocks;
    const auto result = solve_multilevel(f, [&](PC pc) {
        require(type_of(pc) == PCSHELL, "regular disconnected stacks require column smoothing");
        const auto* partition = pf::internal::column_partition(pc);
        require(partition && partition->split_columns == 0, "complete component-local columns");
        blocks = read_blocks(*partition, 0, 216);
    });
    require(result.nodes.size() == 72 && result.free_dofs == 216 - 12 && blocks.size() == 18,
            "two independently constrained 3 by 3 footprints");
    std::size_t lower = 0;
    for (const auto& block : blocks) {
        const auto& base = result.nodes[static_cast<std::size_t>(block.front()) / 3];
        const bool upper = base[2] >= .5;
        if (!upper)
            ++lower;
        require(block.size() == (upper ? 15u : 9u), "column length follows its own stack");
        for (std::size_t i = 0; i < block.size(); ++i) {
            const auto row = static_cast<std::size_t>(block[i]);
            const auto& node = result.nodes[row / 3];
            require(row % 3 == i % 3, "ordered xyz components");
            near(node[0], base[0], 1e-12, 0, "stack x");
            near(node[1], base[1], 1e-12, 0, "stack y");
            near(node[2],
                 (upper ? .5 : 0.) + .125 * static_cast<double>(i / 3),
                 1e-12,
                 0,
                 "ordered heights do not cross the gap");
        }
    }
    require(lower == 9, "nine columns per connected body");
}

void mixed_and_irregular() {
    Fixture f(fvm_test::cube(2));
    // A stepped top surface breaks extrusion.
    f.problem.cells.pop_back();
    rebuild_thermal_grid(f);
    unchanged_path(f);
    Fixture mixed(fvm_test::cube(2));
    for (auto& cell : mixed.problem.cells)
        if (cell.footprint[0][0] > .25)
            cell.kind = pf::Kind::Prism1;
    unchanged_path(mixed);
    // Adjacent interface faces constrain the same edge midpoint consistently.
    // Prescribing a conflicting slave with free masters must still be rejected.
    auto conflict = mixed.problem;
    conflict.essential = [original = conflict.essential](const pf::Point& p, std::size_t d) {
        if (d == 0 && std::hypot(p[0] - .5, p[1] - .5, p[2] - .25) < 1e-14)
            return std::optional<double>{1};
        return original(p, d);
    };
    fvm_test::rejected(pf::solve(mixed.grid, mixed.heat, conflict),
                       "conflicting slave",
                       "conflicts with interface trace");
    for (auto& cell : mixed.problem.cells)
        cell.kind = pf::Kind::Prism1;
    unchanged_path(mixed);
}

void input_contracts() {
    const Fixture f(fvm_test::cube(1));
    auto reject = [&](const auto& change, const std::string& why) {
        auto p = f.problem;
        change(p);
        fvm_test::rejected(pf::solve(f.grid, f.heat, p), "product validation", why);
    };
    reject([](auto& p) { p.preconditioner = "GAMG"; }, "invalid product preconditioner");
    reject([](auto& p) { p.preconditioner.reset(); }, "missing preconditioner");
    reject([](auto& p) { p.cells.clear(); }, "missing cells");
    reject([](auto& p) { p.heat_capacity.clear(); }, "missing thermal");
    fvm_test::rejected(pf::solve({}, f.heat, f.problem), "empty grid", "missing thermal");
    auto missing = f.heat;
    missing.T_cell.clear();
    fvm_test::rejected(pf::solve(f.grid, missing, f.problem),
                       "missing cell temperatures",
                       "inconsistent field sizes");
    missing = f.heat;
    missing.T_face.clear();
    fvm_test::rejected(pf::solve(f.grid, missing, f.problem),
                       "missing face temperatures",
                       "inconsistent field sizes");
    reject([](auto& p) { p.cells[0].footprint[0][0] = std::numeric_limits<double>::infinity(); },
           "nonfinite prism geometry");
    reject([](auto& p) { p.cells[0].z1 = p.cells[0].z0; }, "invalid prism geometry");
    reject([](auto& p) { p.essential = [](const auto&, auto) { return std::nullopt; }; },
           "rigid mode");
    reject(
        [](auto& p) {
            p.essential = [](const auto&, auto) {
                return std::numeric_limits<double>::quiet_NaN();
            };
        },
        "nonfinite prescribed displacement");

    auto zero = f.problem;
    zero.reference_temperature = 120;
    auto solution = take(pf::solve(f.grid, f.heat, zero), "unloaded Hex27");
    require(solution.zero_rhs && solution.pc_used == "none" && solution.iterations == 0,
            "zero RHS bypasses KSP");
    for (double u : solution.displacement)
        near(u, 0, 0, 0, "zero-RHS displacement");
}
} // namespace

int main(int argc, char** argv) {
    fvm_test::PetscSession session(argc, argv);
    fvm_test::Suite suite;
    // Flush the KSP view and measurements before each product diagnostic.
    std::clog.tie(&std::cout);
    std::cout << std::setprecision(17);
    suite.run("thin plate product", acceptance);
    suite.run("stable representatives and components", representatives);
    suite.run("master order and ownership intersections", ownership);
    suite.run("block action and symmetry", [] { helper(Case::Regular); });
    suite.run("block action with empty owner at np2", [] { helper(Case::EmptyOwner); });
    suite.run("singular block diagnostic", [] { helper(Case::Singular); });
    suite.run("one-level coarse solve", [] { helper(Case::OneLevel); });
    suite.run("disconnected stacks with unequal column lengths", disconnected_stacks);
    suite.run("mixed, VEM and irregular fallback", mixed_and_irregular);
    suite.run("product validation and zero RHS", input_contracts);
    return suite.finish();
}
