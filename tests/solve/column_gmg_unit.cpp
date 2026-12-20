#include "../../apps/chipcae-solve/src/kokkos_session.hpp"
#include "chipcae/mesh/background/tensor_grid.hpp"
#include "chipcae/mesh/cut/plane_cut.hpp"
#include "chipcae/solvers/fem/column_gmg.hpp"
#include "column_gmg_assembly.hpp"
#include "column_gmg_checks.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <numeric>
#include <petscksp.h>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace chipcae;

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

int size_as_int(std::size_t size) {
    require(size <= static_cast<std::size_t>(std::numeric_limits<int>::max()),
            "fixture size overflow");
    return static_cast<int>(size);
}

mesh::HexMeshArrays regular_grid(int levels) {
    mesh::StackModel stack;
    stack.outline.box = {0, 0, 1, 1};
    mesh::Layer layer;
    layer.name = layer.material = "bottom";
    layer.kind = "Explicit";
    layer.thickness = .25;
    layer.n_elem_min = 2;
    stack.layers.push_back(layer);
    layer.name = layer.material = "top";
    stack.layers.push_back(layer);
    mesh::GridOptions options;
    options.nx = options.ny = 8;
    options.levels = levels;
    options.max_ratio = 100;
    auto result = mesh::build_tensor_grid(stack, options);
    require(static_cast<bool>(result), "two-layer unit-box grid construction");
    auto arrays = std::move(result.value());
    require(arrays.grid_report.levels == levels, "fixture levels must match the requested levels");
    require(arrays.grid_report.level_axes.size() == static_cast<std::size_t>(levels),
            "fixture must report all levels");
    require(arrays.grid_report.padding == std::array<std::size_t, 2>{0, 0},
            "unit-box fixture must have zero padding");
    require(arrays.axes[2].size() >= 5, "two layers must supply at least four z cells");
    for (int k = 0; k < levels; ++k) {
        // Literal finest size 8: levels=2 gives 4->8; levels=3 gives 2->4->8.
        const int cells = 8 / (1 << (levels - 1 - k));
        for (int axis = 0; axis < 2; ++axis)
            require(arrays.grid_report.level_axes[k][axis].size() ==
                        static_cast<std::size_t>(cells + 1),
                    "fixture must have the prescribed cell counts, without adapting expectations");
    }
    return arrays;
}

mfem::Mesh serial_mesh(mesh::HexMeshArrays& arrays) {
    mfem::Mesh grid(arrays.vertices.data(),
                    size_as_int(arrays.node_gid.size()),
                    arrays.hex.data(),
                    mfem::Geometry::CUBE,
                    arrays.attribute.data(),
                    size_as_int(arrays.attribute.size()),
                    arrays.bdr_quad.data(),
                    mfem::Geometry::SQUARE,
                    arrays.bdr_attribute.data(),
                    size_as_int(arrays.bdr_attribute.size()),
                    3,
                    3);
    grid.Finalize(false, false);
    return grid;
}

struct Fixture {
    mesh::HexMeshArrays arrays;
    mfem::Mesh grid;
    mfem::H1_FECollection collection{2, 3};
    mfem::FiniteElementSpace space;
    mfem::FiniteElementSpace coordinate_space;
    mfem::GridFunction coordinates;
    mfem::Array<int> essential;

    Fixture(int levels, int components, mfem::Ordering::Type ordering = mfem::Ordering::byVDIM)
        : arrays(regular_grid(levels)), grid(serial_mesh(arrays)),
          space(&grid, &collection, components, ordering),
          coordinate_space(&grid, &collection, 3, mfem::Ordering::byNODES),
          coordinates(&coordinate_space) {
        mfem::VectorFunctionCoefficient identity(
            3, [](const mfem::Vector& p, mfem::Vector& v) { v = p; });
        coordinates.ProjectCoefficient(identity);
        int corners = 0;
        for (int s = 0; s < space.GetNDofs(); ++s) {
            const auto p = point(s);
            if (std::abs(p[2]) < 1e-13)
                for (int c = 0; c < components; ++c)
                    essential.Append(space.DofToVDof(s, c));
            // zmax makes this extra x constraint independent of the constrained zmin face.
            if (components == 3 && std::abs(p[0]) < 1e-13 && std::abs(p[1]) < 1e-13 &&
                std::abs(p[2] - .5) < 1e-13) {
                essential.Append(space.DofToVDof(s, 0));
                ++corners;
            }
        }
        require(essential.Size() == 17 * 17 * components + (components == 3 ? 1 : 0),
                "fixture must constrain every zmin component and only the extra zmax x corner");
        require(corners == (components == 3 ? 1 : 0),
                "extra vector constraint must be nonredundant");
    }

    std::array<double, 3> point(int scalar_dof) const {
        return {coordinates[coordinate_space.DofToVDof(scalar_dof, 0)],
                coordinates[coordinate_space.DofToVDof(scalar_dof, 1)],
                coordinates[coordinate_space.DofToVDof(scalar_dof, 2)]};
    }
};

std::vector<double> q2_axis(const std::vector<double>& cells) {
    std::vector<double> nodes;
    for (std::size_t i = 1; i < cells.size(); ++i) {
        nodes.push_back(cells[i - 1]);
        nodes.push_back(.5 * (cells[i - 1] + cells[i]));
    }
    nodes.push_back(cells.back());
    return nodes;
}

// Independent bit interleaving checks the public Morton ordering, rather than using its builder.
std::uint64_t morton(int x, int y) {
    std::uint64_t key = 0;
    for (unsigned bit = 0; bit < 31; ++bit) {
        key |= static_cast<std::uint64_t>((x >> bit) & 1) << (2 * bit);
        key |= static_cast<std::uint64_t>((y >> bit) & 1) << (2 * bit + 1);
    }
    return key;
}

std::vector<std::pair<int, int>> columns(int nodes_x, int nodes_y) {
    std::vector<std::pair<int, int>> result;
    for (int y = 0; y < nodes_y; ++y)
        for (int x = 0; x < nodes_x; ++x)
            result.emplace_back(x, y);
    std::sort(result.begin(), result.end(), [](auto a, auto b) {
        return morton(a.first, a.second) < morton(b.first, b.second);
    });
    return result;
}

double polynomial(double x, double y, double z) {
    return 1 + x + y * y + x * y + z * z;
}

void check_prolongation(int levels, int components, mfem::Ordering::Type ordering) {
    Fixture f(levels, components, ordering);
    const auto h = fem::build_column_gmg_hierarchy(f.arrays, false, 1, f.space, f.essential);
    require(h.L == levels - 1 && h.ncomp == components, "supported hierarchy metadata");
    require(h.levels.size() == static_cast<std::size_t>(levels) &&
                h.P.size() == static_cast<std::size_t>(levels - 1),
            "hierarchy must contain L+1 levels and L interpolations");
    const auto z = q2_axis(f.arrays.axes[2]);
    require(h.nz_nodes == size_as_int(z.size()), "z lattice must remain unchanged on every level");
    const auto slots = static_cast<std::int64_t>(z.size()) * components;
    std::vector<int> component_of(f.space.GetTrueVSize());
    std::vector<std::array<double, 3>> point_of(f.space.GetTrueVSize());
    std::vector<std::uint8_t> essential_tdof(f.space.GetTrueVSize(), 0);
    for (int tdof : f.essential)
        essential_tdof[tdof] = 1;
    for (int s = 0; s < f.space.GetNDofs(); ++s)
        for (int c = 0; c < components; ++c) {
            const auto tdof = f.space.DofToVDof(s, c);
            point_of[tdof] = f.point(s);
            component_of[tdof] = c;
        }
    std::vector<mfem::Vector> values;
    std::vector<std::int64_t> expected_rows;
    for (int k = 0; k <= h.L; ++k) {
        const auto& level = h.levels[k];
        const auto x = q2_axis(f.arrays.grid_report.level_axes[k][0]);
        const auto y = q2_axis(f.arrays.grid_report.level_axes[k][1]);
        require(level.x.size() == x.size() && level.y.size() == y.size(), "Q2 axis dimensions");
        for (std::size_t i = 0; i < x.size(); ++i)
            require(std::abs(level.x[i] - x[i]) < 1e-14, "physical Q2 x coordinates");
        for (std::size_t i = 0; i < y.size(); ++i)
            require(std::abs(level.y[i] - y[i]) < 1e-14, "physical Q2 y coordinates");
        const auto xy = columns(size_as_int(x.size()), size_as_int(y.size()));
        const auto full_rows = static_cast<std::int64_t>(xy.size()) * slots;
        const auto rows =
            full_rows - (k == h.L ? 0 : static_cast<std::int64_t>(xy.size()) * components);
        expected_rows.push_back(rows);
        require(level.col_off.size() == xy.size() + 1, "every in-plane Q2 node must have a block");
        require(level.col_dof.size() == static_cast<std::size_t>(rows), "operator row count");
        require(level.essential.size() == static_cast<std::size_t>(full_rows),
                "full-layout essential mask");
        require(level.col_off.front() == 0 && level.col_off.back() == rows,
                "block offsets span the operator");
        mfem::Vector q(size_as_int(level.col_dof.size()));
        std::int64_t row = 0;
        for (std::size_t c = 0; c < xy.size(); ++c) {
            require(level.col_off[c] == row, "contiguous Morton column blocks");
            const auto [ix, iy] = xy[c];
            for (std::size_t iz = 0; iz < z.size(); ++iz)
                for (int comp = 0; comp < components; ++comp) {
                    const auto full = static_cast<std::int64_t>(c) * slots +
                                      static_cast<std::int64_t>(iz) * components + comp;
                    if (k < h.L) {
                        require(level.essential[full] == (iz == 0 ? 1 : 0),
                                "E_k must contain exactly zmin components, with no isolated-corner "
                                "DOF");
                        if (iz == 0)
                            continue;
                        require(level.col_dof[row] == full,
                                "coarse compaction must preserve full ordering");
                    } else {
                        const auto tdof = level.col_dof[row];
                        require(tdof >= 0 && tdof < f.space.GetTrueVSize(), "finest tdof range");
                        const auto p = point_of[tdof];
                        require(
                            component_of[tdof] == comp && std::abs(p[0] - x[ix]) < 1e-13 &&
                                std::abs(p[1] - y[iy]) < 1e-13 && std::abs(p[2] - z[iz]) < 1e-13,
                            "finest rows must follow Morton columns, ascending z, then component");
                        require(level.essential[full] == essential_tdof[tdof],
                                "finest essential tdof mask");
                    }
                    q[static_cast<int>(row++)] = polynomial(x[ix], y[iy], z[iz]);
                }
            require(level.col_off[c + 1] == row, "column ends after its last retained component");
        }
        require(row == rows, "compact row count");
        values.push_back(std::move(q));
    }
    auto permutation = h.levels.back().col_dof;
    std::sort(permutation.begin(), permutation.end());
    require(permutation.size() == static_cast<std::size_t>(f.space.GetTrueVSize()),
            "finest full layout size");
    for (std::size_t i = 0; i < permutation.size(); ++i)
        require(permutation[i] == static_cast<std::int64_t>(i),
                "finest col_dof must be a tdof permutation");
    for (int k = 0; k < h.L; ++k) {
        const auto& p = h.P[k];
        require(p.Height() == expected_rows[k + 1] && p.Width() == expected_rows[k],
                "rectangular interpolation dimensions");
        require(p.Finalized(), "interpolation must expose finalized CSR storage");
        std::vector<int> column_nnz(p.Width(), 0);
        mfem::Vector actual(p.Height());
        p.Mult(values[k], actual);
        const double tolerance = 1e-12 * values[k + 1].Normlinf();
        for (int r = 0; r < p.Height(); ++r) {
            const auto fine_full = k + 1 == h.L ? r : h.levels[k + 1].col_dof[r];
            const bool constrained = h.levels[k + 1].essential[fine_full] != 0;
            const int first = p.GetI()[r], last = p.GetI()[r + 1];
            require(last - first <= 9,
                    "one component row must have at most nine interpolation entries");
            require(!constrained || first == last,
                    "essential interpolation rows must be structurally zero");
            for (int j = first; j < last; ++j) {
                const int col = p.GetJ()[j];
                require(col >= 0 && col < p.Width(), "interpolation column range");
                require(std::isfinite(p.GetData()[j]) && std::abs(p.GetData()[j]) > 1e-14,
                        "interpolation must omit zero weights");
                ++column_nnz[col];
                require(h.levels[k].col_dof[col] % slots == fine_full % slots,
                        "interpolation must preserve z and component independently");
            }
            const double expected = constrained ? 0 : values[k + 1][r];
            require(std::abs(actual[r] - expected) <= tolerance,
                    "P must reproduce 1+x+y^2+xy+z^2 on free rows and zero constrained rows");
        }
        require(std::all_of(column_nnz.begin(), column_nnz.end(), [](int n) { return n > 0; }),
                "every compact coarse column must contain a nonzero");
    }
}

void expect_unsupported(const mesh::HexMeshArrays& arrays,
                        bool has_cut,
                        int np,
                        const Fixture& f,
                        const std::string& diagnostic) {
    try {
        (void)fem::build_column_gmg_hierarchy(arrays, has_cut, np, f.space, f.essential);
    } catch (const fem::ColumnGmgUnsupported& e) {
        require(std::string(e.what()).find("column_gmg unsupported: " + diagnostic) !=
                    std::string::npos,
                "unsupported diagnostic: expected '" + diagnostic + "', got '" + e.what() + "'");
        return;
    } catch (const std::exception& e) {
        throw std::runtime_error("expected ColumnGmgUnsupported for " + diagnostic +
                                 ", got: " + e.what());
    }
    throw std::runtime_error("expected ColumnGmgUnsupported for " + diagnostic);
}

struct SpdSystem {
    Fixture fixture{2, 1};
    mfem::FunctionCoefficient conductivity{
        [](const mfem::Vector& p) { return 1 + 20 * p[0] * p[0] + 7 * p[1] * p[2]; }};
    mfem::ConstantCoefficient mass{1};
    mfem::BilinearForm form{&fixture.space};
    mfem::SparseMatrix A;
    mfem::Vector b, x;

    SpdSystem() {
        form.SetDiagonalPolicy(mfem::Operator::DIAG_ONE);
        form.AddDomainIntegrator(new mfem::DiffusionIntegrator(conductivity));
        form.AddDomainIntegrator(new mfem::MassIntegrator(mass));
        form.Assemble();
        form.Finalize();
        mfem::GridFunction initial(&fixture.space);
        initial = 0.;
        mfem::Vector load(fixture.space.GetVSize());
        load = 0.;
        mfem::Vector formed_x, formed_b;
        form.FormLinearSystem(fixture.essential, initial, load, A, formed_x, formed_b);
        // FormLinearSystem may alias its input vectors. Keep the solve buffers owned after
        // the temporary GridFunction and load leave this constructor's scope.
        x.SetSize(formed_x.Size());
        x = 0.;
        b.SetSize(formed_b.Size());
        b = formed_b;
        mfem::Vector exact(A.Width());
        // Several frequencies prevent a one-step CG solve on this deterministic SPD operator.
        for (int i = 0; i < exact.Size(); ++i)
            exact[i] = std::sin(.37 * (i + 1)) + .4 * std::cos(.13 * (i + 1));
        for (int tdof : fixture.essential)
            exact[tdof] = 0.;
        A.Mult(exact, b);
        require(b.Norml2() > 0, "SPD fixture must have a nonzero load");
        // Exercise the distinction between KSP's ||b|| denominator and the reported max(||b||,1).
        b *= .125 / b.Norml2();
    }

    fem::ColumnGmgStats solve(const mfem::Array<int>& essential,
                              const fem::ColumnGmgOptions& options = {}) {
        return fem::solve_column_gmg(
            fixture.arrays, false, 1, fixture.space, A, essential, b, x, options);
    }

    double residual() const {
        mfem::Vector r(b.Size());
        A.Mult(x, r);
        r -= b;
        return r.Norml2();
    }
};

void check_zero_rhs() {
    SpdSystem s;
    s.b = 0.;
    s.x = 7.;
    const auto stats = s.solve(s.fixture.essential);
    require(stats.iterations == 0, "zero RHS must take exactly zero iterations");
    require(stats.relative_residual == 0. && s.x.Normlinf() == 0.,
            "zero RHS must return exact zero residual and solution");
}

void check_solve_and_duplicates() {
    SpdSystem s;
    fem::ColumnGmgOptions options;
    options.rtol = 1e-10;
    const auto stats = s.solve(s.fixture.essential, options);
    const double residual = s.residual();
    require(stats.iterations > 1 &&
                stats.iterations <= static_cast<std::uint32_t>(options.max_iter),
            "normal SPD solve must require multiple iterations and converge within max_iter");
    require(residual <= options.rtol * s.b.Norml2(),
            "actual unpreconditioned residual must satisfy rtol*||b||");
    require(std::abs(stats.relative_residual - residual / std::max(s.b.Norml2(), 1.)) <= 1e-14,
            "reported residual must use max(||b||,1), independently of KSP stopping");
    require(std::isfinite(stats.setup_seconds) && stats.setup_seconds >= 0 &&
                std::isfinite(stats.solve_seconds) && stats.solve_seconds >= 0,
            "finite nonnegative timings");
    const auto nz = static_cast<std::int64_t>(s.fixture.arrays.axes[2].size() - 1);
    require(stats.level_rows == std::vector<std::int64_t>{9 * 9 * (2 * nz), 17 * 17 * (2 * nz + 1)},
            "solver statistics must expose compact coarse rows and full finest rows");
    require(stats.level_blocks == std::vector<std::int64_t>{17 * 17},
            "one block for each smoothed Q2 column");
    const mfem::Vector reference(s.x);
    mfem::Array<int> duplicated(s.fixture.essential);
    for (int tdof : s.fixture.essential)
        duplicated.Append(tdof);
    s.x = 11.;
    const auto again = s.solve(duplicated, options);
    require(s.residual() <= options.rtol * s.b.Norml2(),
            "duplicate essential indices must preserve convergence");
    s.x -= reference;
    require(s.x.Normlinf() <= 1e-10 * reference.Normlinf(),
            "duplicate essential indices must preserve the solution");
    require(again.level_rows == stats.level_rows && again.level_blocks == stats.level_blocks,
            "duplicate essential indices must preserve hierarchy dimensions");
}

void check_divergence() {
    SpdSystem s;
    fem::ColumnGmgOptions options;
    options.max_iter = 1;
    try {
        (void)s.solve(s.fixture.essential, options);
    } catch (const fem::ColumnGmgUnsupported& e) {
        throw std::runtime_error(
            std::string("divergence must never become unsupported/fallback: ") + e.what());
    } catch (const std::runtime_error& e) {
        const std::string message = e.what();
        require(message.find("column_gmg diverged: reason=") != std::string::npos &&
                    message.find("iterations=1") != std::string::npos &&
                    message.find("relative_residual=") != std::string::npos,
                "max_iter=1 must report KSP divergence reason, iterations and residual; got: " +
                    message);
        return;
    }
    throw std::runtime_error("max_iter=1 must throw an ordinary solver runtime_error");
}

void check_vector_requested_tolerance() {
    Fixture f(2, 3);
    mfem::FunctionCoefficient conductivity(
        [](const mfem::Vector& p) { return 1 + 20 * p[0] * p[0] + 7 * p[1] * p[2]; });
    mfem::ConstantCoefficient mass(1.);
    mfem::BilinearForm form(&f.space);
    form.SetDiagonalPolicy(mfem::Operator::DIAG_ONE);
    form.AddDomainIntegrator(new mfem::VectorDiffusionIntegrator(conductivity));
    form.AddDomainIntegrator(new mfem::VectorMassIntegrator(mass));
    form.Assemble();
    form.Finalize();
    mfem::GridFunction initial(&f.space);
    initial = 0.;
    mfem::Vector load(f.space.GetVSize()), x, b;
    load = 0.;
    mfem::SparseMatrix a;
    form.FormLinearSystem(f.essential, initial, load, a, x, b);
    mfem::Vector exact(a.Width());
    for (int i = 0; i < exact.Size(); ++i)
        exact[i] = std::sin(.37 * (i + 1)) + .4 * std::cos(.13 * (i + 1));
    for (int tdof : f.essential)
        exact[tdof] = 0.;
    a.Mult(exact, b);

    fem::ColumnGmgOptions options;
    // One step meets this tolerance; a silently tightened tolerance exhausts the iteration budget.
    options.rtol = .5;
    options.max_iter = 1;
    options.chebyshev_degree = 1;
    const auto stats =
        fem::solve_column_gmg(f.arrays, false, 1, f.space, a, f.essential, b, x, options);
    mfem::Vector residual(b.Size());
    a.Mult(x, residual);
    residual -= b;
    const double relative_residual = residual.Norml2() / b.Norml2();
    std::cout << "vector requested tolerance=" << options.rtol
              << " actual relative residual=" << relative_residual << '\n';
    require(stats.iterations == 1 && std::isfinite(relative_residual) &&
                relative_residual <= options.rtol,
            "vector CG must accept the requested tolerance within max_iter");
}

void check_setup_error(bool singular_block) {
    Fixture f(2, 1);
    mfem::Vector diagonal(f.space.GetTrueVSize());
    diagonal = singular_block ? 1. : -1.;
    for (int tdof : f.essential)
        diagonal[tdof] = 1.;
    if (singular_block) {
        int zero_diagonals = 0;
        for (int s = 0; s < f.space.GetNDofs(); ++s) {
            const auto p = f.point(s);
            if (std::abs(p[0]) < 1e-13 && std::abs(p[1]) < 1e-13 && std::abs(p[2] - .5) < 1e-13) {
                diagonal[f.space.DofToVDof(s, 0)] = 0.;
                ++zero_diagonals;
            }
        }
        require(zero_diagonals == 1, "singular-block fixture must zero one free diagonal");
    }
    mfem::SparseMatrix a(diagonal);
    mfem::Vector b(diagonal.Size()), x;
    b = 1.;
    const std::string expected = singular_block
                                     ? "column_gmg: singular column block level 1 block 0"
                                     : "column_gmg: coarse operator level 0 not positive";
    try {
        (void)fem::solve_column_gmg(f.arrays, false, 1, f.space, a, f.essential, b, x);
    } catch (const fem::ColumnGmgUnsupported& e) {
        throw std::runtime_error(std::string("setup error must not trigger fallback: ") + e.what());
    } catch (const std::runtime_error& e) {
        require(std::string(e.what()) == expected,
                "callback diagnostic must reach C++ boundary: " + std::string(e.what()));
        return;
    }
    throw std::runtime_error("expected setup error: " + expected);
}

void check_diagonal_only_operator(double diagonal) {
    struct Matrix {
        Mat value = nullptr;
        ~Matrix() { MatDestroy(&value); }
    } a;
    require(MatCreateShell(PETSC_COMM_SELF, 2, 2, 2, 2, &diagonal, &a.value) == 0,
            "create diagonal-only shell operator");
    const auto get_diagonal = +[](Mat matrix, Vec values) -> PetscErrorCode {
        double* value = nullptr;
        PetscCall(MatShellGetContext(matrix, &value));
        PetscCall(VecSet(values, *value));
        return 0;
    };
    require(MatShellSetOperation(
                a.value, MATOP_GET_DIAGONAL, reinterpret_cast<void (*)()>(get_diagonal)) == 0,
            "install shell diagonal operation");
    fem::ColumnGmgLevel level;
    level.col_off = {0, 2};
    PetscBool get_values = PETSC_TRUE;
    require(MatHasOperation(a.value, MATOP_GET_VALUES, &get_values) == 0 && !get_values,
            "fixture must lack MatGetValues support");
    const bool positive = std::isfinite(diagonal) && diagonal > 0.;
    try {
        fem::detail::verify_operator(a.value, level, 2, true);
    } catch (const std::runtime_error& e) {
        require(!positive &&
                    std::string(e.what()) == "column_gmg: coarse operator level 2 not positive",
                "diagonal-only operator diagnostic: " + std::string(e.what()));
        return;
    }
    require(positive, "nonpositive or nonfinite diagonal must be rejected");
}

void check_invalid_column_permutation(std::vector<std::int64_t> order) {
    fem::ColumnGmgLevel level;
    level.x = level.y = {0.};
    level.col_off = {0, 3};
    level.col_dof = std::move(order);
    level.essential = {0, 0, 0};
    try {
        fem::detail::verify_layout(level, 3, 3);
    } catch (const std::runtime_error& e) {
        require(std::string(e.what()).find("column DOF permutation") != std::string::npos,
                "invalid column permutation diagnostic: " + std::string(e.what()));
        return;
    }
    throw std::runtime_error("invalid column DOF permutation was accepted");
}

void check_true_vector_size() {
    Fixture f(2, 3);
    struct DifferentTrueSize : mfem::FiniteElementSpace {
        using mfem::FiniteElementSpace::FiniteElementSpace;
        int GetTrueVSize() const override { return GetVSize() - 1; }
    } space(&f.grid, &f.collection, 3);
    try {
        (void)fem::build_column_gmg_hierarchy(f.arrays, false, 1, space, f.essential);
    } catch (const std::runtime_error& e) {
        require(std::string(e.what()).find("true/vector DOF count mismatch") != std::string::npos,
                "independent true-vector size diagnostic: " + std::string(e.what()));
        return;
    }
    throw std::runtime_error("nonidentity true-vector size was accepted");
}

void check_gmg_assembly(int levels, bool has_cut, int np, bool nonregular = false) {
    Fixture f(levels, 1);
    if (nonregular)
        f.arrays.elem_gid[1] = f.arrays.elem_gid[0];
    mfem::ConstantCoefficient mass(7.);
    mfem::BilinearForm direct(&f.space), fallback(&f.space);
    direct.AddDomainIntegrator(new mfem::MassIntegrator(mass));
    fallback.AddDomainIntegrator(new mfem::MassIntegrator(mass));
    bool unsupported = false;
    try {
        solve::prepare_column_gmg(f.arrays, has_cut, np, fallback, f.essential);
    } catch (const fem::ColumnGmgUnsupported&) {
        unsupported = true;
    }
    require(unsupported == (levels == 1 || has_cut || np != 1 || nonregular),
            "assembly fixture support decision");
    mfem::GridFunction field(&f.space);
    field = 3.;
    mfem::Vector rhs(f.space.GetVSize());
    rhs = 1.;
    mfem::Vector direct_rhs(rhs), fallback_rhs(rhs);
    mfem::SparseMatrix a, b;
    mfem::Vector xa, ba, xb, bb;
    const auto assemble = [&](mfem::BilinearForm& form,
                              mfem::Vector& load,
                              mfem::SparseMatrix& matrix,
                              mfem::Vector& x,
                              mfem::Vector& formed_load) {
        form.Assemble();
        form.Finalize(0);
        form.FormLinearSystem(f.essential, field, load, matrix, x, formed_load);
    };
    assemble(direct, direct_rhs, a, xa, ba);
    assemble(fallback, fallback_rhs, b, xb, bb);
    for (int r = 0; r < a.Height(); ++r) {
        const bool unit_diagonal = !unsupported && f.essential.Find(r) >= 0;
        require(a.GetI()[r + 1] == b.GetI()[r + 1], "fallback CSR row structure changed");
        for (int j = a.GetI()[r]; j < a.GetI()[r + 1]; ++j) {
            const double expected = unit_diagonal && a.GetJ()[j] == r ? 1. : a.GetData()[j];
            require(a.GetJ()[j] == b.GetJ()[j] && std::abs(expected - b.GetData()[j]) <= 1e-14,
                    "only supported GMG may change Direct essential diagonals");
        }
        require(std::abs((unit_diagonal ? 3. : ba[r]) - bb[r]) <= 1e-14,
                "only supported GMG may change Direct essential RHS scaling");
    }
}

// These checks use physical rigid fields and closed-form free expansion, independently of
// the solver. A missing constraint guard must fail even for a compatible or zero load.
std::array<double, 3> rigid_field(int mode, const std::array<double, 3>& p) {
    switch (mode) {
    case 0:
        return {1., 0., 0.};
    case 1:
        return {0., 1., 0.};
    case 2:
        return {0., 0., 1.};
    case 3:
        return {0., -p[2], p[1]};
    case 4:
        return {p[2], 0., -p[0]};
    default:
        return {-p[1], p[0], 0.};
    }
}

int vertex_dof(Fixture& f, const std::array<double, 3>& point) {
    int found = -1;
    for (int v = 0; v < f.grid.GetNV(); ++v) {
        const auto* p = f.grid.GetVertex(v);
        if (std::abs(p[0] - point[0]) < 1e-13 && std::abs(p[1] - point[1]) < 1e-13 &&
            std::abs(p[2] - point[2]) < 1e-13) {
            require(found < 0, "pin vertex must be unique");
            mfem::Array<int> dofs;
            f.space.GetVertexDofs(v, dofs);
            require(dofs.Size() == 1, "Q2 vertex must have exactly one scalar DOF");
            found = dofs[0];
        }
    }
    require(found >= 0, "pin vertex must exist");
    return found;
}

void set_321(Fixture& f) {
    f.essential.SetSize(0);
    const int anchor = vertex_dof(f, {0., 0., 0.});
    const int xpoint = vertex_dof(f, {1., 0., 0.});
    const int ypoint = vertex_dof(f, {0., 1., 0.});
    for (int c = 0; c < 3; ++c)
        f.essential.Append(f.space.DofToVDof(anchor, c));
    for (int c : {1, 2})
        f.essential.Append(f.space.DofToVDof(xpoint, c));
    f.essential.Append(f.space.DofToVDof(ypoint, 2));
    std::vector<int> unique(f.essential.begin(), f.essential.end());
    std::sort(unique.begin(), unique.end());
    require(unique.size() == 6 && std::adjacent_find(unique.begin(), unique.end()) == unique.end(),
            "3-2-1 must constrain exactly six distinct DOFs");
}

mfem::Vector level_rigid_field(Fixture& f, const fem::ColumnGmgHierarchy& h, int k, int mode) {
    const auto& level = h.levels[k];
    mfem::Vector r(size_as_int(level.col_dof.size()));
    if (k == h.L) {
        mfem::GridFunction nodal(&f.space);
        for (int s = 0; s < f.space.GetNDofs(); ++s) {
            const auto value = rigid_field(mode, f.point(s));
            for (int c = 0; c < 3; ++c)
                nodal[f.space.DofToVDof(s, c)] = value[c];
        }
        // DofToVDof indexes the local field, while col_dof indexes true DOFs.
        mfem::Vector true_dofs;
        nodal.GetTrueDofs(true_dofs);
        for (int row = 0; row < r.Size(); ++row)
            r[row] = true_dofs[static_cast<int>(level.col_dof[row])];
    } else {
        const auto xy = columns(size_as_int(level.x.size()), size_as_int(level.y.size()));
        const auto z = q2_axis(f.arrays.axes[2]);
        const int slots = h.nz_nodes * h.ncomp;
        for (int row = 0; row < r.Size(); ++row) {
            const auto full = level.col_dof[row];
            const auto [ix, iy] = xy[static_cast<std::size_t>(full / slots)];
            const auto iz = static_cast<std::size_t>((full % slots) / h.ncomp);
            r[row] = rigid_field(mode, {level.x[ix], level.y[iy], z[iz]})[full % h.ncomp];
        }
    }
    return r;
}

std::unique_ptr<mfem::SparseMatrix> permuted_matrix(const mfem::SparseMatrix& a,
                                                    const std::vector<std::int64_t>& order) {
    const int n = a.Height();
    require(a.Width() == n && size_as_int(order.size()) == n, "permutation dimensions");
    std::vector<int> inverse(n, -1);
    for (int row = 0; row < n; ++row) {
        require(order[row] >= 0 && order[row] < n && inverse[order[row]] < 0,
                "finest col_dof must be a bijection");
        inverse[order[row]] = row;
    }
    auto result = std::make_unique<mfem::SparseMatrix>(n);
    for (int row = 0; row < n; ++row) {
        const auto source = order[row];
        for (int j = a.GetI()[source]; j < a.GetI()[source + 1]; ++j)
            result->Add(row, inverse[a.GetJ()[j]], a.GetData()[j]);
    }
    result->Finalize(0);
    return result;
}

std::vector<std::unique_ptr<mfem::SparseMatrix>>
galerkin_matrices(const mfem::SparseMatrix& a, const fem::ColumnGmgHierarchy& h) {
    std::vector<std::unique_ptr<mfem::SparseMatrix>> matrices(h.levels.size());
    matrices.back() = permuted_matrix(a, h.levels.back().col_dof);
    for (int k = h.L - 1; k >= 0; --k) {
        const std::unique_ptr<mfem::SparseMatrix> ap(mfem::Mult(*matrices[k + 1], h.P[k]));
        const std::unique_ptr<mfem::SparseMatrix> pt(mfem::Transpose(h.P[k]));
        matrices[k].reset(mfem::Mult(*pt, *ap));
    }
    return matrices;
}

double normalized_mode_residual(const mfem::SparseMatrix& a, mfem::Vector r) {
    double frobenius = 0.;
    for (int j = 0; j < a.NumNonZeroElems(); ++j) {
        require(std::isfinite(a.GetData()[j]), "finite matrix entries");
        frobenius = std::hypot(frobenius, a.GetData()[j]);
    }
    require(frobenius > 0. && r.Norml2() > 0., "nonzero matrix and physical mode");
    r /= r.Norml2();
    mfem::Vector ar(a.Height());
    a.Mult(r, ar);
    const double result = ar.Norml2() / (frobenius * r.Norml2());
    require(std::isfinite(result), "finite normalized mode residual");
    return result;
}

constexpr double young = 1., poisson = .3, alpha = 1e-5;
constexpr double lambda = young * poisson / ((1. + poisson) * (1. - 2. * poisson));
constexpr double mu = young / (2. * (1. + poisson));

void check_rbm_kernel(mfem::Ordering::Type ordering) {
    Fixture f(2, 3, ordering);
    f.essential.SetSize(0);
    mfem::ConstantCoefficient l(lambda), m(mu);
    mfem::BilinearForm form(&f.space);
    form.AddDomainIntegrator(new mfem::ElasticityIntegrator(l, m));
    form.Assemble();
    form.Finalize();
    const auto h = fem::build_column_gmg_hierarchy(f.arrays, false, 1, f.space, f.essential);
    const auto matrices = galerkin_matrices(form.SpMat(), h);
    for (int mode = 0; mode < 6; ++mode) {
        for (int k = 0; k <= h.L; ++k) {
            const auto r = level_rigid_field(f, h, k, mode);
            const double residual = normalized_mode_residual(*matrices[k], r);
            std::cout << "rbm mode=" << mode << " level=" << k << " residual=" << residual << '\n';
            require(residual <= 1e-12, "unconstrained stiffness/RAP must annihilate rigid fields");
            if (k < h.L) {
                auto expected = level_rigid_field(f, h, k + 1, mode);
                mfem::Vector interpolated(expected.Size());
                h.P[k].Mult(r, interpolated);
                interpolated -= expected;
                require(interpolated.Normlinf() <= 1e-12 * expected.Normlinf(),
                        "P must reproduce each independently evaluated physical rigid field");
            }
        }
    }
}

struct Expansion {
    std::array<double, 3> g;

    double temperature(const mfem::Vector& p) const {
        return 100. + g[0] * p[0] + g[1] * p[1] + g[2] * p[2];
    }

    void displacement(const mfem::Vector& p, mfem::Vector& u) const {
        const double norm2 = p[0] * p[0] + p[1] * p[1] + p[2] * p[2];
        u.SetSize(3);
        for (int c = 0; c < 3; ++c)
            u[c] = alpha * (temperature(p) * p[c] - .5 * norm2 * g[c]);
    }
};

// Assemble int (3 lambda + 2 mu) alpha DeltaT div(v) directly; no product thermal helper.
class ExpansionLoad : public mfem::LinearFormIntegrator {
    Expansion expansion;

public:
    explicit ExpansionLoad(Expansion field) : expansion(field) {}

    void AssembleRHSElementVect(const mfem::FiniteElement& element,
                                mfem::ElementTransformation& transformation,
                                mfem::Vector& load) override {
        const int n = element.GetDof();
        mfem::DenseMatrix gradient(n, 3);
        mfem::Vector point(3);
        load.SetSize(3 * n);
        load = 0.;
        const auto& rule = mfem::IntRules.Get(element.GetGeomType(), 2 * element.GetOrder() + 2);
        for (int q = 0; q < rule.GetNPoints(); ++q) {
            const auto& ip = rule.IntPoint(q);
            transformation.SetIntPoint(&ip);
            transformation.Transform(ip, point);
            element.CalcPhysDShape(transformation, gradient);
            const double weight = ip.weight * transformation.Weight() * (3. * lambda + 2. * mu) *
                                  alpha * expansion.temperature(point);
            for (int c = 0; c < 3; ++c)
                for (int i = 0; i < n; ++i)
                    load[c * n + i] += weight * gradient(i, c);
        }
    }
};

double maximum_stress(Fixture& f, const mfem::GridFunction& u, const Expansion& expansion) {
    double maximum = 0.;
    mfem::DenseMatrix gradient(3), strain(3);
    mfem::Vector point(3);
    for (int e = 0; e < f.grid.GetNE(); ++e) {
        auto& transformation = *f.space.GetElementTransformation(e);
        const auto& element = *f.space.GetFE(e);
        const auto& rule = mfem::IntRules.Get(element.GetGeomType(), 2 * element.GetOrder() + 2);
        for (int q = 0; q < rule.GetNPoints(); ++q) {
            const auto& ip = rule.IntPoint(q);
            transformation.SetIntPoint(&ip);
            transformation.Transform(ip, point);
            u.GetVectorGradient(transformation, gradient);
            double trace = 0.;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j) {
                    strain(i, j) = .5 * (gradient(i, j) + gradient(j, i));
                    if (i == j) {
                        strain(i, j) -= alpha * expansion.temperature(point);
                        trace += strain(i, j);
                    }
                }
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j) {
                    const double stress = 2. * mu * strain(i, j) + (i == j ? lambda * trace : 0.);
                    require(std::isfinite(stress), "finite stress at every quadrature point");
                    maximum = std::max(maximum, std::abs(stress));
                }
        }
    }
    return maximum;
}

mfem::Vector rigid_projection(const Fixture& f, const mfem::Vector& difference) {
    mfem::DenseMatrix gram(6);
    mfem::Vector rhs(6), coefficients(6);
    gram = 0.;
    rhs = 0.;
    for (int s = 0; s < f.space.GetNDofs(); ++s) {
        std::array<std::array<double, 3>, 6> modes;
        for (int k = 0; k < 6; ++k)
            modes[k] = rigid_field(k, f.point(s));
        for (int i = 0; i < 6; ++i)
            for (int c = 0; c < 3; ++c) {
                rhs[i] += modes[i][c] * difference[f.space.DofToVDof(s, c)];
                for (int j = 0; j < 6; ++j)
                    gram(i, j) += modes[i][c] * modes[j][c];
            }
    }
    mfem::DenseMatrixInverse inverse(gram);
    inverse.Mult(rhs, coefficients);
    return coefficients;
}

void check_finite_solution_and_residual(const mfem::SparseMatrix& a,
                                        const mfem::Vector& b,
                                        const mfem::Vector& x,
                                        double rtol) {
    for (int i = 0; i < x.Size(); ++i)
        require(std::isfinite(x[i]), "finite solution entries");
    mfem::Vector residual(b.Size());
    a.Mult(x, residual);
    residual -= b;
    const double norm = residual.Norml2();
    std::cout << "actual relative residual=" << norm / b.Norml2() << '\n';
    require(std::isfinite(norm) && norm <= rtol * b.Norml2(),
            "actual unpreconditioned residual must satisfy rtol*||b||");
}

void check_expansion(bool linear, bool duplicates = false) {
    Fixture f(2, 3, linear ? mfem::Ordering::byNODES : mfem::Ordering::byVDIM);
    set_321(f);
    const Expansion expansion{linear ? std::array<double, 3>{20., 30., 40.}
                                     : std::array<double, 3>{0., 0., 0.}};
    mfem::VectorFunctionCoefficient exact_coefficient(
        3, [&](const mfem::Vector& p, mfem::Vector& value) { expansion.displacement(p, value); });
    mfem::GridFunction u(&f.space), exact(&f.space);
    exact.ProjectCoefficient(exact_coefficient);
    u = exact;
    mfem::ConstantCoefficient l(lambda), m(mu);
    mfem::BilinearForm form(&f.space);
    form.SetDiagonalPolicy(mfem::Operator::DIAG_ONE);
    form.AddDomainIntegrator(new mfem::ElasticityIntegrator(l, m));
    form.Assemble();
    form.Finalize();
    mfem::LinearForm load(&f.space);
    load.AddDomainIntegrator(new ExpansionLoad(expansion));
    load.Assemble();
    mfem::SparseMatrix a;
    mfem::Vector x, b;
    form.FormLinearSystem(f.essential, u, load, a, x, b);
    mfem::Vector analytic_residual(b.Size());
    a.Mult(exact, analytic_residual);
    analytic_residual -= b;
    const double analytic_relative_residual = analytic_residual.Norml2() / b.Norml2();
    std::cout << "analytic load relative residual=" << analytic_relative_residual << '\n';
    require(std::isfinite(analytic_relative_residual) && analytic_relative_residual <= 1e-12,
            "independent thermal load must agree with the closed-form Q2 displacement");
    fem::ColumnGmgOptions options;
    // Resolve residual amplification before checking the tighter rigid-projection error bound.
    options.rtol = 1e-12;
    const auto stats =
        fem::solve_column_gmg(f.arrays, false, 1, f.space, a, f.essential, b, x, options);
    check_finite_solution_and_residual(a, b, x, options.rtol);
    if (duplicates) {
        const mfem::Vector reference(x);
        const auto original = f.essential;
        for (int tdof : original)
            f.essential.Append(tdof);
        x = 7.;
        const auto again =
            fem::solve_column_gmg(f.arrays, false, 1, f.space, a, f.essential, b, x, options);
        check_finite_solution_and_residual(a, b, x, options.rtol);
        x -= reference;
        std::cout << "duplicate six-DOF relative solution difference="
                  << x.Normlinf() / reference.Normlinf() << '\n';
        require(x.Normlinf() <= 1e-10 * reference.Normlinf(),
                "duplicate six-DOF constraints must preserve the expansion solution");
        require(again.level_rows == stats.level_rows && again.level_blocks == stats.level_blocks,
                "duplicate six-DOF constraints must preserve hierarchy dimensions");
        return;
    }
    form.RecoverFEMSolution(x, load, u);

    // A linear temperature reaches its extrema at the eight box corners.
    double length = 0., temperature_scale = 0.;
    for (const auto& axis : f.arrays.axes)
        length = std::max(length, axis.back() - axis.front());
    mfem::Vector corner(3);
    for (int mask = 0; mask < 8; ++mask) {
        for (int c = 0; c < 3; ++c)
            corner[c] = (mask & (1 << c)) ? f.arrays.axes[c].back() : f.arrays.axes[c].front();
        temperature_scale = std::max(temperature_scale, std::abs(expansion.temperature(corner)));
    }
    const double u_scale = alpha * temperature_scale * length;
    mfem::Vector difference(u);
    difference -= exact;
    const double displacement_error = difference.Normlinf() / u_scale;
    const double stress_error =
        maximum_stress(f, u, expansion) / (young * alpha * temperature_scale);
    const auto projection = rigid_projection(f, difference);
    double essential_error = 0.;
    for (int tdof : f.essential)
        essential_error = std::max(essential_error, std::abs(u[tdof] - exact[tdof]) / u_scale);
    std::cout << "expansion linear=" << linear << " displacement=" << displacement_error
              << " stress=" << stress_error << " essential=" << essential_error
              << " rigid coefficients/u_scale=";
    for (int k = 0; k < 6; ++k)
        std::cout << ' ' << projection[k] / u_scale;
    std::cout << '\n';
    require(std::isfinite(displacement_error) && displacement_error <= 1e-8,
            "free-expansion displacement relative error must be <=1e-8");
    require(std::isfinite(stress_error) && stress_error <= 1e-8,
            "free-expansion stress relative error must be <=1e-8");
    for (int k = 0; k < 6; ++k)
        require(std::isfinite(projection[k]) && std::abs(projection[k]) <= 1e-10 * u_scale,
                "free-expansion rigid projection coefficient " + std::to_string(k) +
                    " must be <=1e-10*u_scale");
    require(std::isfinite(essential_error) && essential_error <= 1e-12,
            "all six prescribed essential values must be satisfied to 1e-12*u_scale");
}

bool mentions_constraint_count(std::string message, int count) {
    // The "1" in the name "3-2-1" is not a reported singleton count.
    for (auto pos = message.find("3-2-1"); pos != std::string::npos; pos = message.find("3-2-1"))
        message.erase(pos, 5);
    const auto number = std::to_string(count);
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    for (auto pos = message.find(number); pos != std::string::npos;
         pos = message.find(number, pos + 1)) {
        const auto end = pos + number.size();
        if ((pos == 0 || !digit(message[pos - 1])) &&
            (end == message.size() || !digit(message[end])))
            return true;
    }
    return false;
}

void check_underconstrained(int unique_count, bool duplicates, bool zero_rhs) {
    Fixture f(2, 3);
    set_321(f);
    f.essential.SetSize(unique_count);
    if (duplicates) {
        const auto original = f.essential;
        for (int repeat = 0; repeat < 7; ++repeat)
            for (int tdof : original)
                f.essential.Append(tdof);
        require(f.essential.Size() > 6, "duplicate input must have raw length greater than six");
    }
    mfem::ConstantCoefficient l(lambda), m(mu);
    mfem::BilinearForm form(&f.space);
    form.SetDiagonalPolicy(mfem::Operator::DIAG_ONE);
    form.AddDomainIntegrator(new mfem::ElasticityIntegrator(l, m));
    form.Assemble();
    form.Finalize();
    mfem::GridFunction u(&f.space);
    u = 0.;
    mfem::Vector load(f.space.GetVSize());
    load = 0.;
    mfem::SparseMatrix a;
    mfem::Vector x, b;
    form.FormLinearSystem(f.essential, u, load, a, x, b);
    if (!zero_rhs) {
        // A compatible nonzero load avoids requiring convergence of a free-body solve.
        mfem::Vector probe(a.Width());
        for (int i = 0; i < probe.Size(); ++i)
            probe[i] = std::sin(.17 * (i + 1));
        for (int tdof : f.essential)
            probe[tdof] = 0.;
        a.Mult(probe, b);
        require(b.Norml2() > 0., "underconstrained nonzero-load fixture");
    }
    try {
        (void)fem::solve_column_gmg(f.arrays, false, 1, f.space, a, f.essential, b, x);
    } catch (const fem::ColumnGmgUnsupported& e) {
        throw std::runtime_error(std::string("underconstraint must not trigger fallback: ") +
                                 e.what());
    } catch (const std::runtime_error& e) {
        const std::string message = e.what();
        std::cout << "underconstrained unique=" << unique_count << " diagnostic=" << message
                  << '\n';
        require((message.find("essential") != std::string::npos ||
                 message.find("3-2-1") != std::string::npos) &&
                    mentions_constraint_count(message, unique_count),
                "underconstraint diagnostic must identify essential/3-2-1 and unique count " +
                    std::to_string(unique_count) + "; got: " + message);
        return;
    }
    throw std::runtime_error("missing essential/3-2-1 rejection for " +
                             std::to_string(unique_count) +
                             " unique constraints (raw=" + std::to_string(f.essential.Size()) +
                             ", zero_rhs=" + std::to_string(zero_rhs) + ")");
}

void check_321_zero_rhs() {
    Fixture f(2, 3);
    set_321(f);
    mfem::ConstantCoefficient l(lambda), m(mu);
    mfem::BilinearForm form(&f.space);
    form.SetDiagonalPolicy(mfem::Operator::DIAG_ONE);
    form.AddDomainIntegrator(new mfem::ElasticityIntegrator(l, m));
    form.Assemble();
    form.Finalize();
    mfem::GridFunction u(&f.space);
    u = 0.;
    mfem::Vector load(f.space.GetVSize());
    load = 0.;
    mfem::SparseMatrix a;
    mfem::Vector x, b;
    form.FormLinearSystem(f.essential, u, load, a, x, b);
    x = 7.;
    const auto stats = fem::solve_column_gmg(f.arrays, false, 1, f.space, a, f.essential, b, x);
    require(stats.iterations == 0, "valid 3-2-1 zero RHS must take zero iterations");
    require(stats.relative_residual == 0. && x.Normlinf() == 0.,
            "valid 3-2-1 zero RHS must return exact zero solution and residual");
}

void check_scalar_dirichlet() {
    Fixture f(2, 1);
    f.essential.SetSize(0);
    f.essential.Append(f.space.DofToVDof(vertex_dof(f, {0., 0., 0.}), 0));
    mfem::ConstantCoefficient conductivity(1.);
    mfem::BilinearForm form(&f.space);
    form.SetDiagonalPolicy(mfem::Operator::DIAG_ONE);
    form.AddDomainIntegrator(new mfem::DiffusionIntegrator(conductivity));
    form.Assemble();
    form.Finalize();
    mfem::GridFunction u(&f.space);
    u = 0.;
    u[f.essential[0]] = 1.;
    mfem::Vector load(f.space.GetVSize());
    load = 0.;
    mfem::SparseMatrix a;
    mfem::Vector x, b;
    form.FormLinearSystem(f.essential, u, load, a, x, b);
    {
        const auto h = fem::build_column_gmg_hierarchy(f.arrays, false, 1, f.space, f.essential);
        const auto matrices = galerkin_matrices(a, h);
        for (int k = 0; k <= h.L; ++k) {
            mfem::Vector constant(matrices[k]->Width());
            constant = 1.;
            const double residual = normalized_mode_residual(*matrices[k], constant);
            std::cout << "scalar constant level=" << k << " residual=" << residual << '\n';
            require(residual > 1e-12,
                    "Dirichlet fine operator and RAP must remove constant kernel");
        }
    }
    fem::ColumnGmgOptions options;
    options.rtol = 1e-10;
    (void)fem::solve_column_gmg(f.arrays, false, 1, f.space, a, f.essential, b, x, options);
    check_finite_solution_and_residual(a, b, x, options.rtol);
    form.RecoverFEMSolution(x, load, u);
    u -= 1.;
    std::cout << "scalar constant solution error=" << u.Normlinf() << '\n';
    require(u.Normlinf() <= 1e-8,
            "one Dirichlet value and homogeneous Neumann data give constant 1");
}

PetscErrorCode create_factor_with_immediate_errors(Mat a, MatFactorType type, Mat* factor) {
    PetscFunctionBeginUser;
    PetscCall(MatSetErrorIfFailure(a, PETSC_TRUE));
    PetscCall(MatGetFactor(a, "chipcae_test_petsc", type, factor));
    PetscFunctionReturn(PETSC_SUCCESS);
}

struct ImmediateFactorErrors {
    PetscErrorCode (*original)(Mat, MatFactorType, Mat*) = nullptr;

    ImmediateFactorErrors() {
        require(MatSolverTypeGet(
                    MATSOLVERPETSC, MATSEQAIJ, MAT_FACTOR_LU, nullptr, nullptr, &original) ==
                        PETSC_SUCCESS &&
                    original,
                "PETSc LU factory must be registered");
        require(MatSolverTypeRegister("chipcae_test_petsc", MATSEQAIJ, MAT_FACTOR_LU, original) ==
                    PETSC_SUCCESS,
                "save the real PETSc LU factory");
        require(PetscPushErrorHandler(PetscReturnErrorHandler, nullptr) == PETSC_SUCCESS,
                "install returning PETSc error handler");
        require(MatSolverTypeRegister(MATSOLVERPETSC,
                                      MATSEQAIJ,
                                      MAT_FACTOR_LU,
                                      create_factor_with_immediate_errors) == PETSC_SUCCESS,
                "enable immediate errors from the real PETSc LU factorization");
    }

    ~ImmediateFactorErrors() {
        MatSolverTypeRegister(MATSOLVERPETSC, MATSEQAIJ, MAT_FACTOR_LU, original);
        PetscPopErrorHandler();
    }
};

void check_coarse_zero_pivot() {
    Fixture f(2, 1);
    f.essential.SetSize(0);
    const auto h = fem::build_column_gmg_hierarchy(f.arrays, false, 1, f.space, f.essential);
    const auto& p = h.P[0];
    const auto& order = h.levels.back().col_dof;
    std::vector<int> injection(static_cast<std::size_t>(p.Width()), -1);
    for (int row = 0; row < p.Height(); ++row)
        if (p.GetI()[row + 1] - p.GetI()[row] == 1 &&
            std::abs(p.GetData()[p.GetI()[row]] - 1.) < 1e-13)
            injection[p.GetJ()[p.GetI()[row]]] = static_cast<int>(order[row]);
    require(std::find(injection.begin(), injection.end(), -1) == injection.end(),
            "each coarse node must have a finest injection row");
    // C measures interpolation surplus, so C*P=0. With R extracting coarse nodes,
    // R*P=I and A=C^T*C+R^T*B*R has RAP=B. Dyadic weights make this identity exact.
    // B is identity except for one singular [[1,-1],[-1,1]] block spanning columns;
    // the fine column blocks remain positive and the coarse diagonal check passes.
    mfem::SparseMatrix a(f.space.GetVSize());
    for (int row = 0; row < p.Height(); ++row) {
        std::vector<std::pair<int, double>> surplus{{static_cast<int>(order[row]), 1.}};
        for (int j = p.GetI()[row]; j < p.GetI()[row + 1]; ++j)
            surplus.emplace_back(injection[p.GetJ()[j]], -p.GetData()[j]);
        for (const auto& [i, wi] : surplus)
            for (const auto& [j, wj] : surplus)
                a.Add(i, j, wi * wj);
    }
    for (int node : injection)
        a.Add(node, node, 1.);
    a.Add(injection.front(), injection.back(), -1.);
    a.Add(injection.back(), injection.front(), -1.);
    a.Finalize();
    const auto matrices = galerkin_matrices(a, h);
    const auto& coarse = *matrices[0];
    double rap_error = 0.;
    for (int row = 0; row < coarse.Height(); ++row)
        for (int j = coarse.GetI()[row]; j < coarse.GetI()[row + 1]; ++j) {
            const int col = coarse.GetJ()[j];
            const bool pair =
                (row == 0 && col == coarse.Width() - 1) || (col == 0 && row == coarse.Height() - 1);
            const double expected = row == col ? 1. : (pair ? -1. : 0.);
            rap_error = std::max(rap_error, std::abs(coarse.GetData()[j] - expected));
        }
    std::cout << "controlled singular RAP error=" << rap_error << '\n';
    require(rap_error <= 1e-13, "controlled singular RAP must match B");
    mfem::Vector b(a.Height()), x;
    b = 1.;
    try {
        (void)fem::solve_column_gmg(f.arrays, false, 1, f.space, a, f.essential, b, x);
    } catch (const fem::ColumnGmgUnsupported& e) {
        throw std::runtime_error("coarse zero pivot must not be unsupported: " +
                                 std::string(e.what()));
    } catch (const std::runtime_error& e) {
        const std::string message = e.what();
        std::cout << "coarse zero-pivot diagnostic=" << message << '\n';
        require(message.find("coarse") != std::string::npos &&
                    message.find("level 0") != std::string::npos &&
                    message.find("failed") != std::string::npos,
                "singular coarse factorization must be explicitly rejected; got: " + message);
        return;
    }
    throw std::runtime_error("singular coarse factorization must be rejected");
}

} // namespace

static int run_tests(int argc, char** argv) {
    chipcae::solve::detail::KokkosSession kokkos;
    int failures = 0;
    const auto run = [&](const std::string& name, const std::function<void()>& test) {
        try {
            test();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& e) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << e.what() << '\n';
        }
    };
    const std::string mode = argc == 2 ? argv[1] : "";
    if (mode == "prolongation") {
        for (int levels : {2, 3}) {
            run("scalar levels=" + std::to_string(levels),
                [=] { check_prolongation(levels, 1, mfem::Ordering::byVDIM); });
            for (auto ordering : {mfem::Ordering::byVDIM, mfem::Ordering::byNODES})
                run("vector ordering=" + std::to_string(ordering) +
                        " levels=" + std::to_string(levels),
                    [=] { check_prolongation(levels, 3, ordering); });
        }
    } else if (mode == "coarse_321") {
        // Red baseline record, measured on Linux Release with PETSc 3.26.1, 2026-12-02.
        // Tests: cc831b33629dccb61d617766f6e65c4f0562a1ad, unchanged during the replay.
        // In an isolated checkout of that commit, replace only the production source:
        // baseline=fda5947de1359b0d5f4d30bf921691af5c86eaca
        // baseline_source=solvers/fem/src/column_gmg.cpp
        // git show "$baseline:$baseline_source" > "$baseline_source"
        // cmake --build "$build" --target chipcae_test_column_gmg -j2
        // ctest --test-dir "$build" -R '^solve_column_gmg_coarse_321$' --output-on-failure -V -j1
        // Result: CTest exit 8; 7 passing / 12 failing subtests (12.85 s total).
        // The unchanged baseline still has MAT_SHIFT_NONZERO and no essential-count guard.
        // Failed checks, each for zero_rhs=0 and zero_rhs=1:
        //   reject-underconstrained unique=0
        //   reject-underconstrained unique=1
        //   reject-underconstrained-duplicates unique=1
        //   reject-underconstrained unique=5
        //   reject-underconstrained-duplicates unique=5
        // All ten reported "missing essential/3-2-1 rejection" with their unique count
        // and raw count (0, 1, 8, 5, 40 respectively). For example:
        // FAIL reject-underconstrained unique=0 zero_rhs=0:
        // missing essential/3-2-1 rejection for 0 unique constraints (raw=0, zero_rhs=0)
        // The other two failures were coarse-numeric-zero-pivot and
        // coarse-immediate-numeric-zero-pivot: both expected a coarse level-0 zero-pivot
        // diagnostic but got "column_gmg diverged: reason=DIVERGED_INDEFINITE_MAT
        // iterations=6 relative_residual=0.018999887919299137" after shifted setup.
        // Already passing: rbm-kernel-before-pin (both orderings), uniform-T-free-expansion,
        // linear-T-free-expansion, six-essential-duplicates, valid-3-2-1-zero-RHS,
        // scalar-dirichlet-spd. No expectation or tolerance was changed for this replay.
        for (auto ordering : {mfem::Ordering::byVDIM, mfem::Ordering::byNODES})
            run("rbm-kernel-before-pin ordering=" + std::to_string(ordering),
                [=] { check_rbm_kernel(ordering); });
        run("uniform-T-free-expansion", [] { check_expansion(false); });
        run("linear-T-free-expansion", [] { check_expansion(true); });
        run("six-essential-duplicates", [] { check_expansion(false, true); });
        for (int count : {0, 1, 5})
            for (bool zero_rhs : {false, true}) {
                const std::string suffix =
                    " unique=" + std::to_string(count) + " zero_rhs=" + std::to_string(zero_rhs);
                run("reject-underconstrained" + suffix,
                    [=] { check_underconstrained(count, false, zero_rhs); });
                if (count > 0)
                    run("reject-underconstrained-duplicates" + suffix,
                        [=] { check_underconstrained(count, true, zero_rhs); });
            }
        run("valid-3-2-1-zero-RHS", check_321_zero_rhs);
        run("scalar-dirichlet-spd", check_scalar_dirichlet);
        run("coarse-numeric-zero-pivot", check_coarse_zero_pivot);
        run("coarse-immediate-numeric-zero-pivot", [] {
            ImmediateFactorErrors errors;
            check_coarse_zero_pivot();
        });
    } else if (mode == "unsupported") {
        run("diagonal-only positive operator", [] { check_diagonal_only_operator(2.); });
        for (double diagonal : {0.,
                                -1.,
                                std::numeric_limits<double>::infinity(),
                                std::numeric_limits<double>::quiet_NaN()})
            run("diagonal-only invalid operator", [=] { check_diagonal_only_operator(diagonal); });
        run("duplicate column DOF", [] { check_invalid_column_permutation({0, 0, 2}); });
        run("out-of-range column DOF", [] { check_invalid_column_permutation({0, 1, 3}); });
        run("negative column DOF", [] { check_invalid_column_permutation({0, 1, -1}); });
        run("independent true-vector size", check_true_vector_size);
        run("supported GMG unit diagonal assembly", [] { check_gmg_assembly(2, false, 1); });
        run("single-level fallback assembly", [] { check_gmg_assembly(1, false, 1); });
        run("cut fallback assembly", [] { check_gmg_assembly(2, true, 1); });
        run("MPI fallback assembly", [] { check_gmg_assembly(2, false, 2); });
        run("nonregular fallback assembly", [] { check_gmg_assembly(2, false, 1, true); });
        run("real const-overload cut", [] {
            Fixture f(2, 1);
            mesh::cut::CutGeometry geometry;
            for (const auto& [name, body] : f.arrays.attr_table.bodies)
                geometry.planes.push_back({body, {1, 0, 0}, .3});
            const auto cut = mesh::cut::build_cut_layer(
                std::as_const(f.arrays), geometry, mesh::cut::CutOptions{});
            require(static_cast<bool>(cut) && !cut.value().cut_elem.empty(),
                    "cut fixture must contain actual cut elements");
            expect_unsupported(f.arrays, static_cast<bool>(cut), 1, f, "cut mesh");
        });
        run("pending cut", [] {
            Fixture f(2, 1);
            f.arrays.pending_cut.push_back(0);
            expect_unsupported(f.arrays, false, 1, f, "cut mesh");
        });
        run("np=2", [] {
            Fixture f(2, 1);
            expect_unsupported(f.arrays, false, 2, f, "np=2");
        });
        run("single level", [] {
            Fixture f(1, 1);
            expect_unsupported(f.arrays, false, 1, f, "single level");
        });
        run("synchronized deleted cell", [] {
            Fixture f(2, 1);
            f.arrays.hex.erase(f.arrays.hex.begin(), f.arrays.hex.begin() + 8);
            f.arrays.attribute.erase(f.arrays.attribute.begin());
            f.arrays.elem_gid.erase(f.arrays.elem_gid.begin());
            f.arrays.partitioning.erase(f.arrays.partitioning.begin());
            expect_unsupported(f.arrays, false, 1, f, "non-regular column -1");
        });
        run("R3 duplicate GID", [] {
            Fixture f(2, 1);
            f.arrays.elem_gid[1] = f.arrays.elem_gid[0];
            expect_unsupported(f.arrays, false, 1, f, "non-regular column 0");
        });
        run("R4 GID/geometry mismatch", [] {
            Fixture f(2, 1);
            // Preserve unique/in-range GIDs and cell counts; only their z geometry is wrong.
            // Both offending cells are in dense column 0, independent of traversal order.
            std::swap(f.arrays.elem_gid[0], f.arrays.elem_gid[1]);
            expect_unsupported(f.arrays, false, 1, f, "non-regular column 0");
        });
        run("zero RHS", check_zero_rhs);
        run("SPD solve and duplicate essential indices", check_solve_and_duplicates);
        run("max_iter divergence is not unsupported", check_divergence);
        run("vector requested tolerance", check_vector_requested_tolerance);
        run("coarse nonpositive diagonal", [] { check_setup_error(false); });
        run("singular column callback diagnostic", [] { check_setup_error(true); });
    } else {
        std::cerr << "expected prolongation, unsupported or coarse_321\n";
        ++failures;
    }
    return failures == 0 ? 0 : 1;
}

int main(int argc, char** argv) {
    if (PetscInitialize(&argc, &argv, nullptr, nullptr))
        return 2;
    const int result = run_tests(argc, argv);
    if (PetscFinalize())
        return 2;
    return result;
}
