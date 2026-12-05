#include "fvm_test_util.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <petscksp.h>
#include <random>
#include <regex>

namespace {
namespace fs = std::filesystem;
namespace fv = fvm_test::fv;
namespace mesh = fvm_test::mesh;
using fvm_test::near;
using fvm_test::require;
using fvm_test::take;
constexpr double rtol = 1e-12;
constexpr int max_iter = 3000;

int rank() {
    int value = 0;
    MPI_Comm_rank(PETSC_COMM_WORLD, &value);
    return value;
}
void together(bool ok, const std::string& message) {
    int local = ok ? 1 : 0, all = 0;
    MPI_Allreduce(&local, &all, 1, MPI_INT, MPI_MIN, PETSC_COMM_WORLD);
    require(all != 0, message);
}
void check(PetscErrorCode code, const std::string& operation) {
    together(code == PETSC_SUCCESS, operation + " failed, PETSc code=" + std::to_string(code));
}
void broadcast(std::string& value) {
    int length = static_cast<int>(value.size());
    MPI_Bcast(&length, 1, MPI_INT, 0, PETSC_COMM_WORLD);
    value.resize(static_cast<std::size_t>(length));
    MPI_Bcast(value.data(), length, MPI_CHAR, 0, PETSC_COMM_WORLD);
}
// Propagate root-only parsing errors before any later collective operation.
template <class F>
void root_io(F&& action) {
    std::string error;
    if (rank() == 0) {
        try {
            action();
        } catch (const std::exception& e) {
            error = e.what();
        }
    }
    broadcast(error);
    require(error.empty(), error);
}

template <class T, PetscErrorCode (*Destroy)(T*)>
struct Handle {
    T value = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() {
        if (value)
            Destroy(&value);
    }
};
using Matrix = Handle<Mat, MatDestroy>;
using Vector = Handle<::Vec, VecDestroy>;
using Viewer = Handle<PetscViewer, PetscViewerDestroy>;

struct CaseFiles {
    fs::path directory;
    PetscOptions options = nullptr;
    CaseFiles() {
        std::string path;
        root_io([&] {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            std::random_device random;
            for (int attempt = 0; attempt < 100; ++attempt) {
                auto candidate =
                    fs::temp_directory_path() / ("chipcae-thermal-floor-" + std::to_string(stamp) +
                                                 "-" + std::to_string(random()));
                if (fs::create_directory(candidate)) {
                    path = candidate.string();
                    return;
                }
            }
            throw std::runtime_error("cannot create unique test directory");
        });
        broadcast(path);
        directory = path;
        check(PetscOptionsCreate(&options), "PetscOptionsCreate");
        check(PetscOptionsPush(options), "PetscOptionsPush");
        for (const auto& [option, file] : std::vector<std::pair<std::string, std::string>>{
                 {"ksp_view_mat", "A"},
                 {"ksp_view_rhs", "b"},
                 {"ksp_view_solution", "x"},
                 {"ksp_converged_reason", "reason.txt"},
                 {"ksp_view", "view.txt"}}) {
            const auto type = file.ends_with(".txt") ? "ascii:" : "binary:";
            set(option, type + (directory / file).string());
        }
    }
    void set(const std::string& key, const std::string& value) {
        check(PetscOptionsSetValue(options, ("-fvm_thermal_" + key).c_str(), value.c_str()), key);
    }
    ~CaseFiles() {
        // solve_thermal's KSP and viewers, and our reload objects, have already died.
        PetscOptionsPop();
        PetscOptionsDestroy(&options);
        MPI_Barrier(PETSC_COMM_WORLD);
        if (rank() == 0) {
            std::error_code error;
            fs::remove_all(directory, error);
            if (error)
                std::cerr << "temporary directory cleanup failed: " << error.message() << '\n';
        }
        MPI_Barrier(PETSC_COMM_WORLD);
    }
};

// PETSc's binary headers and column indices use the configured PetscInt width.
// Scalars are real doubles in this solver; never silently skip a different format.
std::uint64_t read_int(std::ifstream& stream) {
    std::array<unsigned char, sizeof(PetscInt)> bytes{};
    stream.read(reinterpret_cast<char*>(bytes.data()), sizeof(PetscInt));
    require(bool(stream), "truncated PETSc binary header");
    std::uint64_t value = 0;
    for (auto byte : bytes)
        value = (value << 8) | byte;
    return value;
}
int records(const fs::path& file, bool matrix) {
    static_assert(sizeof(PetscScalar) == sizeof(double) && !PetscDefined(USE_COMPLEX));
    std::ifstream stream(file, std::ios::binary);
    require(bool(stream), "missing PETSc export: " + file.filename().string());
    const auto size = fs::file_size(file);
    std::uintmax_t offset = 0;
    int count = 0;
    while (offset < size) {
        stream.seekg(static_cast<std::streamoff>(offset));
        require(read_int(stream) == (matrix ? MAT_FILE_CLASSID : VEC_FILE_CLASSID),
                "unexpected PETSc binary class ID");
        const auto rows = read_int(stream);
        std::uintmax_t length = 2 * sizeof(PetscInt) + rows * sizeof(PetscScalar);
        if (matrix) {
            const auto columns = read_int(stream), nonzeros = read_int(stream);
            require(rows > 0 && columns > 0 && nonzeros <= rows * columns,
                    "invalid exported matrix dimensions");
            length = (4 + rows + nonzeros) * sizeof(PetscInt) + nonzeros * sizeof(PetscScalar);
        }
        require(length <= size - offset, "truncated PETSc binary record");
        offset += length;
        ++count;
    }
    require(count > 0, "empty PETSc export");
    return count;
}
std::string read_text(const fs::path& file) {
    std::ifstream stream(file);
    require(bool(stream), "missing PETSc export: " + file.filename().string());
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}
void load_matrix(
    const fs::path& path, int count, PetscInt local_n, PetscInt global_n, Matrix& matrix) {
    Viewer viewer;
    check(PetscViewerBinaryOpen(
              PETSC_COMM_WORLD, path.string().c_str(), FILE_MODE_READ, &viewer.value),
          "open matrix export");
    check(MatCreate(PETSC_COMM_WORLD, &matrix.value), "MatCreate");
    // Preserve production's row AND column ownership. A balanced reload changes
    // the diagonal/off-diagonal MatMult summation order near the double floor.
    check(MatSetSizes(matrix.value, local_n, local_n, global_n, global_n), "reload matrix sizes");
    check(MatSetType(matrix.value, MATMPIAIJ), "MatSetType");
    for (int i = 0; i < count; ++i)
        check(MatLoad(matrix.value, viewer.value), "MatLoad");
}
struct History {
    std::vector<int> iterations;
    std::vector<std::string> reasons;
    int total = 0;
};
History solve_history(const CaseFiles& files) {
    std::string text;
    root_io([&] { text = read_text(files.directory / "reason.txt"); });
    broadcast(text);
    History history;
    const std::regex record("Linear fvm_thermal_ solve (converged|did not converge) due to "
                            "([A-Z0-9_]+) iterations ([0-9]+)");
    for (auto it = std::sregex_iterator(text.begin(), text.end(), record);
         it != std::sregex_iterator();
         ++it) {
        const int count = std::stoi((*it)[3].str());
        require(count <= max_iter - history.total, "KSP history exceeds cumulative budget");
        if (!history.reasons.empty())
            require(
                history.reasons.back().starts_with("CONVERGED_") && history.iterations.back() > 0 &&
                    history.total < max_iter,
                "additional solve must follow a positive reason, progress and remaining budget");
        history.total += count;
        history.iterations.push_back(count);
        history.reasons.push_back((*it)[2].str());
    }
    require(!history.iterations.empty(), "missing outer KSP history");
    return history;
}
double residual(Mat A, Vec b, Vec x) {
    Vector r;
    check(VecDuplicate(b, &r.value), "duplicate residual");
    check(MatMult(A, x, r.value), "independent MatMult");
    check(VecAYPX(r.value, -1, b), "independent b-Ax");
    PetscReal rnorm = 0, bnorm = 0;
    check(VecNorm(r.value, NORM_2, &rnorm), "independent residual norm");
    check(VecNorm(b, NORM_2, &bnorm), "independent RHS norm");
    together(bnorm > 0, "package fixture must have nonzero RHS");
    return rnorm / bnorm;
}
// Independent Ogita--Rump--Oishi Dot2 oracle. Keep every TwoSum operation explicit.
double dot2_residual(Mat A, Vec b, Vec x) {
    Handle<VecScatter, VecScatterDestroy> scatter;
    Vector all, r;
    check(VecScatterCreateToAll(x, &scatter.value, &all.value), "Dot2 gather create");
    check(VecScatterBegin(scatter.value, x, all.value, INSERT_VALUES, SCATTER_FORWARD),
          "Dot2 gather begin");
    check(VecScatterEnd(scatter.value, x, all.value, INSERT_VALUES, SCATTER_FORWARD),
          "Dot2 gather end");
    check(VecDuplicate(b, &r.value), "Dot2 work");
    const PetscScalar *values = nullptr, *loads = nullptr;
    PetscScalar* residuals = nullptr;
    check(VecGetArrayRead(all.value, &values), "Dot2 x");
    check(VecGetArrayRead(b, &loads), "Dot2 b");
    check(VecGetArray(r.value, &residuals), "Dot2 r");
    PetscInt lo = 0, hi = 0;
    check(MatGetOwnershipRange(A, &lo, &hi), "Dot2 owned rows");
    PetscErrorCode error = PETSC_SUCCESS;
    for (PetscInt i = lo; i < hi; ++i) {
        PetscInt n = 0;
        const PetscInt* columns = nullptr;
        const PetscScalar* entries = nullptr;
        error = MatGetRow(A, i, &n, &columns, &entries);
        if (error)
            break;
        double high = loads[i - lo], low = 0;
        for (PetscInt j = 0; j < n; ++j) {
            const double product = -entries[j] * values[columns[j]];
            const double product_error = std::fma(-entries[j], values[columns[j]], -product);
            const double sum = high + product;
            const double part = sum - high;
            const double addition_error = (high - (sum - part)) + (product - part);
            low += addition_error + product_error;
            high = sum;
        }
        residuals[i - lo] = high + low;
        error = MatRestoreRow(A, i, &n, &columns, &entries);
        if (error)
            break;
    }
    check(VecRestoreArray(r.value, &residuals), "Dot2 restore r");
    check(VecRestoreArrayRead(b, &loads), "Dot2 restore b");
    check(VecRestoreArrayRead(all.value, &values), "Dot2 restore x");
    check(error, "Dot2 rows");
    PetscReal nr = 0, nb = 0;
    check(VecNorm(r.value, NORM_2, &nr), "Dot2 norm");
    check(VecNorm(b, NORM_2, &nb), "Dot2 RHS norm");
    return nr / nb;
}
bool same_bits(Vec a, Vec b) {
    PetscInt n = 0;
    check(VecGetLocalSize(a, &n), "local vector size");
    const PetscScalar *av = nullptr, *bv = nullptr;
    check(VecGetArrayRead(a, &av), "read original RHS");
    check(VecGetArrayRead(b, &bv), "read recorded RHS");
    bool same = true;
    for (PetscInt i = 0; i < n; ++i)
        same = same && std::bit_cast<std::uint64_t>(av[i]) == std::bit_cast<std::uint64_t>(bv[i]);
    check(VecRestoreArrayRead(b, &bv), "restore recorded RHS");
    check(VecRestoreArrayRead(a, &av), "restore original RHS");
    int local = same ? 1 : 0, all = 0;
    MPI_Allreduce(&local, &all, 1, MPI_INT, MPI_MIN, PETSC_COMM_WORLD);
    return all != 0;
}
// Independent floor oracle: scan locally owned rows, including remote columns.
// The test never includes the internal residual helper or uses floor for acceptance.
double independent_floor(Mat A, Vec b, Vec x, bool distributed) {
    Handle<VecScatter, VecScatterDestroy> scatter;
    Vector all, sums;
    check(VecScatterCreateToAll(x, &scatter.value, &all.value), "create oracle gather");
    check(VecScatterBegin(scatter.value, x, all.value, INSERT_VALUES, SCATTER_FORWARD),
          "gather begin");
    check(VecScatterEnd(scatter.value, x, all.value, INSERT_VALUES, SCATTER_FORWARD), "gather end");
    check(VecDuplicate(b, &sums.value), "duplicate row sums");
    const PetscScalar* values = nullptr;
    PetscScalar* rows = nullptr;
    PetscInt lo = 0, hi = 0;
    check(MatGetOwnershipRange(A, &lo, &hi), "owned rows");
    check(VecGetArrayRead(all.value, &values), "gathered x");
    check(VecGetArray(sums.value, &rows), "row sums array");
    int remote = 0;
    PetscErrorCode row_error = PETSC_SUCCESS;
    for (PetscInt i = lo; i < hi; ++i) {
        PetscInt n = 0;
        const PetscInt* columns = nullptr;
        const PetscScalar* entries = nullptr;
        row_error = MatGetRow(A, i, &n, &columns, &entries);
        if (row_error)
            break;
        double sum = 0;
        for (PetscInt j = 0; j < n; ++j) {
            sum += std::abs(entries[j]) * std::abs(values[columns[j]]);
            remote |= columns[j] < lo || columns[j] >= hi;
        }
        rows[i - lo] = sum;
        row_error = MatRestoreRow(A, i, &n, &columns, &entries);
        if (row_error)
            break;
    }
    check(VecRestoreArray(sums.value, &rows), "restore row sums");
    check(VecRestoreArrayRead(all.value, &values), "restore gathered x");
    check(row_error, "oracle local row scan");
    if (distributed)
        together(remote != 0 && hi > lo,
                 "np2 must cover owned rows and off-rank columns on each rank");
    PetscReal norm = 0, bnorm = 0;
    check(VecNorm(sums.value, NORM_2, &norm), "row sums norm");
    check(VecNorm(b, NORM_2, &bnorm), "floor RHS norm");
    return std::numeric_limits<double>::epsilon() * norm / bnorm;
}

void result_residual_fields() {
    int ranks = 1;
    MPI_Comm_size(PETSC_COMM_WORLD, &ranks);
    auto m = fvm_test::boxes(
        {fvm_test::uniform(4), fvm_test::uniform(3), fvm_test::uniform(2)}, false, ranks);
    auto g = take(fv::build_grid(m), "residual fields grid");
    auto p = fvm_test::problem(g, {1, 1, 1}, "gamg");
    p.rtol = rtol;
    p.max_iter = 500;
    p.T_ref = 300;
    for (const std::string face : {"face:zmin", "face:zmax"}) {
        auto bc = fvm_test::dirichlet(face, 0);
        bc.kind = fv::ThermalBc::Kind::Robin;
        bc.h = 10;
        bc.T_inf = face == "face:zmin" ? 300 : 400;
        p.bcs.push_back(bc);
    }
    CaseFiles files;
    const auto result =
        take(fv::solve_thermal(g, m, p, chipcae::Communicator::world()), "residual fields solve");
    const auto history = solve_history(files);
    std::array<int, 3> counts{};
    root_io([&] {
        counts = {records(files.directory / "A", true),
                  records(files.directory / "b", false),
                  records(files.directory / "x", false)};
    });
    MPI_Bcast(counts.data(), 3, MPI_INT, 0, PETSC_COMM_WORLD);
    require(counts[1] == 1 && counts[2] == 1 && history.iterations.size() == 1,
            "small success fixture must converge on its first ordinary solve");
    require(history.reasons.back().starts_with("CONVERGED_"),
            "successful fields fixture must have a positive final reason");
    require(result.iterations == history.total, "fields iterations must match history");
    const auto global_n = static_cast<PetscInt>(g.faces.size());
    PetscInt local_n = 0;
    for (const auto& face : g.faces)
        local_n += g.cv_rank[face.lo] == rank() ? 1 : 0;
    Matrix A;
    load_matrix(files.directory / "A", counts[0], local_n, global_n, A);
    Vector b, x;
    for (const auto& [name, vector] :
         std::array<std::pair<const char*, Vector*>, 2>{{{"b", &b}, {"x", &x}}}) {
        Viewer viewer;
        check(PetscViewerBinaryOpen(PETSC_COMM_WORLD,
                                    (files.directory / name).string().c_str(),
                                    FILE_MODE_READ,
                                    &viewer.value),
              "open fields vector");
        check(VecCreate(PETSC_COMM_WORLD, &vector->value), "create fields vector");
        check(VecSetSizes(vector->value, local_n, global_n), "fields vector ownership");
        check(VecSetType(vector->value, VECMPI), "fields vector type");
        check(VecLoad(vector->value, viewer.value), "load fields vector");
    }
    const auto rho_double = residual(A.value, b.value, x.value);
    const auto rho_dot2 = dot2_residual(A.value, b.value, x.value);
    for (const double value : {result.residual, result.residual_dot2}) {
        auto bits = std::bit_cast<std::uint64_t>(value), canonical = bits;
        MPI_Bcast(&canonical, 1, MPI_UINT64_T, 0, PETSC_COMM_WORLD);
        together(bits == canonical, "both result residual fields must match bitwise across ranks");
    }
    near(result.residual, rho_double, 0, 1e-6, "result double residual");
    near(result.residual_dot2, rho_dot2, 0, 1e-6, "result Dot2 residual");
    together(result.residual_dot2 <= rtol && rho_dot2 <= rtol,
             "returned and independent fields Dot2 residuals must meet configured rtol");
    if (rank() == 0)
        std::cout << std::setprecision(17)
                  << "measured result-residual-fields residual=" << result.residual
                  << " residual_dot2=" << result.residual_dot2 << " rho_double=" << rho_double
                  << " rho_dot2=" << rho_dot2 << '\n';
}

void package_floor_plateau(bool distributed) {
    int ranks = 1;
    MPI_Comm_size(PETSC_COMM_WORLD, &ranks);
    auto axis = fvm_test::uniform(24);
    for (auto& value : axis)
        value *= .2;
    // Two cells in each copper / dielectric / copper / mould layer.
    auto m = fvm_test::boxes(
        {axis, axis, {0, .0000175, .000035, .000085, .000135, .0001525, .000170, .000470, .000770}},
        false,
        ranks);
    auto g = take(fv::build_grid(m), "package grid");
    auto p = fvm_test::problem(g, {1, 1, 1}, "gamg");
    p.rtol = rtol;
    p.max_iter = max_iter;
    double dielectric_volume = 0;
    for (std::size_t c = 0; c < g.cv_volume.size(); ++c) {
        const auto z = g.cv_centroid[c][2];
        const bool dielectric = z > .000035 && z < .000135;
        const auto k = z < .000035 || (z > .000135 && z < .000170) ? 394. : dielectric ? .6 : .9;
        p.k[c] = {k, k, k};
        if (dielectric)
            dielectric_volume += g.cv_volume[c];
    }
    require(dielectric_volume > 0, "dielectric source volume");
    for (std::size_t c = 0; c < g.cv_volume.size(); ++c)
        if (g.cv_centroid[c][2] > .000035 && g.cv_centroid[c][2] < .000135)
            p.q_vol[c] = 5 / dielectric_volume;
    for (const std::string face : {"face:zmin", "face:zmax"}) {
        auto bc = fvm_test::dirichlet(face, 0);
        bc.kind = fv::ThermalBc::Kind::Robin;
        bc.h = 10;
        bc.T_inf = 298.15;
        p.bcs.push_back(bc);
    }
    require(!p.T_ref.has_value(), "package fixture must leave T_ref unset");
    CaseFiles files;
    const auto result = fv::solve_thermal(g, m, p, chipcae::Communicator::world());
    const auto history = solve_history(files);
    std::array<int, 3> counts{};
    root_io([&] {
        counts = {records(files.directory / "A", true),
                  records(files.directory / "b", false),
                  records(files.directory / "x", false)};
    });
    MPI_Bcast(counts.data(), 3, MPI_INT, 0, PETSC_COMM_WORLD);
    require(counts[1] == static_cast<int>(history.iterations.size()) && counts[2] == counts[1],
            "each outer solve must export one RHS and solution record");
    // Every face is an unknown in this all-Robin/Neumann fixture. Public grid
    // ownership determines the original contiguous PETSc partition independently.
    require(g.faces.size() <= static_cast<std::size_t>(std::numeric_limits<PetscInt>::max()),
            "package face count exceeds PetscInt");
    const auto global_n = static_cast<PetscInt>(g.faces.size());
    PetscInt local_n = 0;
    for (const auto& face : g.faces)
        local_n += g.cv_rank[face.lo] == rank() ? 1 : 0;
    Matrix A;
    load_matrix(files.directory / "A", counts[0], local_n, global_n, A);
    Viewer rhs_view, solution_view;
    check(PetscViewerBinaryOpen(PETSC_COMM_WORLD,
                                (files.directory / "b").string().c_str(),
                                FILE_MODE_READ,
                                &rhs_view.value),
          "open RHS records");
    check(PetscViewerBinaryOpen(PETSC_COMM_WORLD,
                                (files.directory / "x").string().c_str(),
                                FILE_MODE_READ,
                                &solution_view.value),
          "open solution records");
    Vector b, rhs, solution, x;
    for (auto* vector : {&rhs, &solution}) {
        check(VecCreate(PETSC_COMM_WORLD, &vector->value), "create reload vector");
        check(VecSetType(vector->value, VECMPI), "reload vector type");
        check(VecSetSizes(vector->value, local_n, global_n), "reload vector sizes");
    }
    int K = -1, restarts = 0, corrections = 0;
    bool ordinary_after_stagnation = false;
    double previous = 0, rho_K = 0;
    for (int i = 0; i < counts[1]; ++i) {
        check(VecLoad(rhs.value, rhs_view.value), "load next RHS");
        check(VecLoad(solution.value, solution_view.value), "load next solution");
        if (i == 0) {
            check(VecDuplicate(rhs.value, &b.value), "duplicate original RHS");
            check(VecCopy(rhs.value, b.value), "save original RHS");
            check(VecDuplicate(solution.value, &x.value), "duplicate accumulated solution");
        }
        const bool ordinary = same_bits(b.value, rhs.value);
        if (ordinary) {
            ordinary_after_stagnation |= K >= 0;
            require(corrections == 0, "ordinary RHS must never reappear after refinement starts");
            check(VecCopy(solution.value, x.value), "ordinary solution");
            restarts += i > 0 ? 1 : 0;
        } else {
            require(K >= 0, "correction must follow measured ordinary stagnation");
            ++corrections;
            check(VecAXPY(x.value, 1, solution.value), "accumulate correction in solve order");
        }
        const auto rho = dot2_residual(A.value, b.value, x.value);
        together(std::isfinite(rho), "recorded Dot2 residual must be finite");
        if (ordinary && i > 0 && K < 0 && history.reasons[i].starts_with("CONVERGED_") &&
            rho > rtol && rho >= previous) {
            K = i;
            rho_K = rho;
        }
        previous = rho;
        if (rank() == 0)
            std::cout << std::setprecision(17) << "measured solve=" << i
                      << " rhs=" << (ordinary ? "ordinary" : "correction") << " rho=" << rho
                      << " its=" << history.iterations[i] << " reason=" << history.reasons[i]
                      << '\n';
    }
    const auto rho = dot2_residual(A.value, b.value, x.value);
    const auto floor = independent_floor(A.value, b.value, x.value, distributed);
    const std::string text = result ? "pass" : result.error().path + ": " + result.error().reason;
    std::string canonical = text;
    broadcast(canonical);
    together(text == canonical, "all ranks must agree on verdict and full error text");
    auto bits = std::bit_cast<std::uint64_t>(rho), canonical_bits = bits;
    MPI_Bcast(&canonical_bits, 1, MPI_UINT64_T, 0, PETSC_COMM_WORLD);
    together(bits == canonical_bits, "all ranks must agree on independent residual bits");
    const auto rho_double = residual(A.value, b.value, x.value);
    if (rank() == 0)
        std::cout << std::setprecision(17) << "measured package-floor-plateau K=" << K
                  << " restarts=" << restarts << " corrections=" << corrections
                  << " iterations=" << history.total << " rho_test=" << rho
                  << " rho_double=" << rho_double << " floor_rel=" << floor
                  << " verdict=" << (result ? "pass" : "red") << '\n'
                  << text << '\n';
    require(K >= 0, "ESCALATE: prescribed package fixture did not reach ordinary stagnation");
    require(!ordinary_after_stagnation,
            "ordinary RHS solve continued after first measured stagnation K=" + std::to_string(K));
    if (result) {
        together(rho <= rtol && history.reasons.back().starts_with("CONVERGED_"),
                 "success requires independent Dot2 rho <= rtol and a positive final reason");
        together(result.value().residual_dot2 <= rtol, "returned package Dot2 residual must pass");
        near(result.value().residual_dot2, rho, 0, 1e-6, "package result Dot2 residual");
        require(result.value().iterations == history.total,
                "success iterations must match history");
    } else {
        require(result.error().path == "fvm/thermal", "convergence error path");
        std::smatch fields;
        require(std::regex_match(
                    result.error().reason,
                    fields,
                    std::regex("INTERNAL: SOLVER_NOT_CONVERGED \\(KSP nonconvergence\\) field=T "
                               "reason=(-?[0-9]+) iterations=([0-9]+) true_residual=([^ ]+) "
                               "rtol=([^ ]+) norm_type=([a-z]+)")),
                "failure must match the unchanged complete diagnostic format");
        const int reason = std::stoi(fields[1].str());
#if PETSC_VERSION_GE(3, 26, 0)
        constexpr auto minimum_reason = KSP_DIVERGED_INNER_SOLVE_FAILED;
#else
        constexpr auto minimum_reason = KSP_DIVERGED_USER;
#endif
        require(reason >= minimum_reason && reason <= KSP_CONVERGED_ATOL_NORMAL_EQUATIONS &&
                    reason != 0,
                "failure must report a valid completed KSP reason");
        require(history.reasons.back() == KSPConvergedReasons[reason], "failure final reason");
        require(std::stoi(fields[2].str()) == history.total,
                "failure iterations must match history");
        near(std::stod(fields[3].str()), rho_double, 0, 1e-6, "failure double residual");
        near(std::stod(fields[4].str()), rtol, 0, 0, "failure configured rtol");
        require(fields[5].str() == "unpreconditioned", "failure effective norm");
        together(reason < 0 || rho > rtol, "positive-reason failure must remain above target");
    }
    together(floor >= 100 * rtol, "ESCALATE: prescribed fixture floor must be at least 100*rtol");
    require(!result, "pathological package fixture must report red");
    require(history.reasons.back() != "DIVERGED_ITS" && history.total < max_iter,
            "refinement must stop before budget exhaustion");
    require(corrections <= 10, "refinement must use at most ten correction solves");
    together(rho <= rho_K, "final independent Dot2 residual must not exceed stagnation residual");
}
} // namespace

int main(int argc, char** argv) {
    fvm_test::PetscSession petsc(argc, argv);
    fvm_test::Suite suite;
    const bool distributed = std::any_of(
        argv + 1, argv + argc, [](const char* arg) { return std::string(arg) == "--mpi-only"; });
    if (distributed)
        check(PetscOptionsClearValue(nullptr, "--mpi-only"), "consume MPI switch");
    int ranks = 1;
    MPI_Comm_size(PETSC_COMM_WORLD, &ranks);
    suite.run("result-residual-fields", result_residual_fields);
    suite.run("package-floor-plateau", [&] {
        together(!distributed || ranks == 2, "np2 acceptance requires exactly two ranks");
        package_floor_plateau(distributed);
    });
    return suite.finish();
}
