#include "chipcae/solvers/fvm/thermal.hpp"
#include "result_solve_residual.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
namespace solve = chipcae::solve;
namespace fv = chipcae::solvers::fvm;
void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}
void check(PetscErrorCode code) {
    require(code == PETSC_SUCCESS, "PETSc setup/reference failed: " + std::to_string(code));
}
void near(double actual, double reference, double scale, const std::string& message) {
    constexpr double u = 0x1p-53;
    require(std::isfinite(actual) && std::abs(actual - reference) <= 100 * u * std::max(1.0, scale),
            message + ": actual=" + std::to_string(actual) +
                ", reference=" + std::to_string(reference));
}
template <class T, PetscErrorCode (*Destroy)(T*)>
struct Handle {
    T value = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() {
        if (value && Destroy(&value) != PETSC_SUCCESS)
            std::terminate();
    }
};
using Matrix = Handle<Mat, MatDestroy>;
using Vector = Handle<Vec, VecDestroy>;
struct PetscSession {
    PetscSession(int& argc, char**& argv) {
        check(PetscInitialize(&argc, &argv, nullptr, nullptr));
    }
    ~PetscSession() {
        if (PetscFinalize() != PETSC_SUCCESS)
            std::terminate();
    }
};
chipcae::mesh::HexMeshArrays unit_cube() {
    chipcae::mesh::HexMeshArrays m;
    m.axes = {{{0, 1}, {0, 1}, {0, 1}}};
    m.vertices = {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 0, 1, 1, 0, 1, 1, 1, 1, 0, 1, 1};
    m.hex = {0, 1, 2, 3, 4, 5, 6, 7};
    m.attribute = {1};
    m.elem_gid = {0};
    m.partitioning = {0};
    m.node_gid = {0, 1, 2, 3, 4, 5, 6, 7};
    m.node_column = {0, 1, 3, 2, 0, 1, 3, 2};
    m.node_layer.assign(8, 0);
    m.copper_layer_of_layer = {-1};
    m.attr_table.entries.push_back({"solid", "", 1, 1});
    m.attr_table.layers["solid"] = 1;
    m.attr_table.materials["synthetic"] = 1;
    m.attr_table.bodies["solid"] = 1;
    m.attr_table.references["layer:solid"] = {1};
    m.bdr_quad = {0, 4, 7, 3, 1, 2, 6, 5, 0, 1, 5, 4, 3, 7, 6, 2, 0, 3, 2, 1, 4, 5, 6, 7};
    m.bdr_attribute = {1, 2, 3, 4, 5, 6};
    for (int face = 1; face <= 6; ++face)
        m.face_sets["faceset:" + std::to_string(face)] = {face};
    return m;
}
void closed_analytic_heat_balance_to_roundoff() {
    const auto mesh = unit_cube();
    auto grid_result = fv::build_grid(mesh);
    require(bool(grid_result), "public build_grid must accept the synthetic unit cube");
    const auto& grid = grid_result.value();
    require(grid.cv_volume.size() == 1, "fixture must contain one CV");
    fv::ThermalProblem problem;
    problem.k = {{1, 1, 1}};
    problem.q_vol = {6};
    problem.rtol = 1e-12;
    for (const std::string face : {"xmin", "xmax", "ymin", "ymax", "zmin", "zmax"}) {
        fv::ThermalBc bc{};
        bc.kind = fv::ThermalBc::Kind::Dirichlet;
        bc.target = "face:" + face;
        bc.T = 0;
        problem.bcs.push_back(bc);
    }
    require(problem.fixed_cv.empty(), "heat balance must use a free cell temperature");
    auto result = fv::solve_thermal(grid, mesh, problem, chipcae::Communicator::world());
    require(bool(result), "public solve_thermal must solve the closed synthetic fixture");
    const auto& thermal = result.value();
    require(thermal.face_flux.size() == grid.faces.size(), "one integrated flux per public face");
    require(thermal.T_cell.size() == 1, "one analytic cell temperature");
    near(thermal.T_cell[0], .5, 1, "analytic cell temperature");
    solve::GlobalBalanceResidual balance;
    for (std::size_t f = 0; f < grid.faces.size(); ++f)
        if (grid.faces[f].hi < 0)
            balance.net_heat_flux += thermal.face_flux[f];
    for (std::size_t c = 0; c < grid.cv_volume.size(); ++c)
        balance.source_power += problem.q_vol[c] * grid.cv_volume[c];
    balance.heat_imbalance = balance.net_heat_flux - balance.source_power;
    near(balance.source_power, 6, 6, "integrated source power");
    near(balance.net_heat_flux, 6, 6, "outward boundary heat flux");
    near(balance.heat_imbalance, 0, 6, "signed dimensional heat imbalance");
}
struct Mechanics {
    Matrix A;
    Vector x, b;
    Mechanics() {
        // Full, original operator, including the conceptually constrained first node.
        check(MatCreateAIJ(
            PETSC_COMM_WORLD, PETSC_DECIDE, PETSC_DECIDE, 6, 6, 2, nullptr, 2, nullptr, &A.value));
        check(MatSetBlockSize(A.value, 3));
        PetscInt begin = 0, end = 0;
        check(MatGetOwnershipRange(A.value, &begin, &end));
        for (PetscInt row = begin; row < end; ++row) {
            check(MatSetValue(A.value, row, row, 1, INSERT_VALUES));
            check(MatSetValue(A.value, row, (row + 3) % 6, -1, INSERT_VALUES));
        }
        check(MatAssemblyBegin(A.value, MAT_FINAL_ASSEMBLY));
        check(MatAssemblyEnd(A.value, MAT_FINAL_ASSEMBLY));
        check(MatCreateVecs(A.value, &x.value, &b.value));
        check(VecSet(x.value, 0));
        check(VecSet(b.value, 0));
        check(VecGetOwnershipRange(x.value, &begin, &end));
        for (PetscInt row = begin; row < end; ++row) {
            if (row == 0)
                check(VecSetValue(b.value, row, 1, INSERT_VALUES));
            if (row == 3) {
                check(VecSetValue(b.value, row, -1, INSERT_VALUES));
                check(VecSetValue(x.value, row, -1, INSERT_VALUES));
            }
        }
        assemble();
    }
    void assemble() {
        check(VecAssemblyBegin(x.value));
        check(VecAssemblyEnd(x.value));
        check(VecAssemblyBegin(b.value));
        check(VecAssemblyEnd(b.value));
    }
    std::array<double, 3> independent_sum() const {
        Vector r;
        check(VecDuplicate(b.value, &r.value));
        check(MatMult(A.value, x.value, r.value));
        check(VecAXPY(r.value, -1, b.value));
        PetscInt begin = 0, end = 0;
        check(VecGetOwnershipRange(r.value, &begin, &end));
        const PetscScalar* values = nullptr;
        check(VecGetArrayRead(r.value, &values));
        std::array<double, 3> local{}, global{};
        for (PetscInt row = begin; row < end; ++row)
            local[static_cast<std::size_t>(row % 3)] += PetscRealPart(values[row - begin]);
        check(VecRestoreArrayRead(r.value, &values));
        require(MPI_Allreduce(local.data(),
                              global.data(),
                              3,
                              MPI_DOUBLE,
                              MPI_SUM,
                              PetscObjectComm(reinterpret_cast<PetscObject>(r.value))) ==
                    MPI_SUCCESS,
                "independent component reduction");
        return global;
    }
};
void closed_analytic_net_force_to_roundoff() {
    Mechanics s;
    double force[3] = {9, 8, 7};
    const auto status = solve::fill_net_force_from_residual(s.A.value, s.x.value, s.b.value, force);
    require(status.error.empty(), "balanced net-force calculation: " + status.error);
    const auto reference = s.independent_sum();
    for (std::size_t d = 0; d < 3; ++d) {
        near(reference[d], 0, 2, "analytic self-balanced load");
        near(force[d], 0, 2, "net force must include constrained rows");
        near(force[d], reference[d], 2, "independent mechanics residual sum");
    }
}
void unbalanced_load_retains_sign_and_constrained_rows() {
    Mechanics s;
    // The only residual is now on the constrained node: excluding it would incorrectly give zero.
    PetscInt begin = 0, end = 0;
    check(VecGetOwnershipRange(s.b.value, &begin, &end));
    for (PetscInt row = begin; row < end; ++row)
        if (row < 3)
            check(VecSetValue(s.b.value, row, row == 0 ? 2 : row == 1 ? -2 : 3, INSERT_VALUES));
    s.assemble();
    double force[3] = {9, 8, 7};
    const auto status = solve::fill_net_force_from_residual(s.A.value, s.x.value, s.b.value, force);
    require(status.error.empty(), "unbalanced net-force calculation: " + status.error);
    const auto reference = s.independent_sum();
    const std::array<double, 3> expected{-1, 2, -3};
    for (std::size_t d = 0; d < 3; ++d) {
        near(reference[d], expected[d], 3, "analytic signed residual component");
        near(force[d], expected[d], 3, "must sum Ax-b in xyz order including reaction rows");
        near(force[d], reference[d], 3, "independent unbalanced component sum");
    }
}
} // namespace
int main(int argc, char** argv) {
    PetscSession session(argc, argv);
    int failed = 0;
    auto run = [&](const std::string& name, const std::function<void()>& body) {
        try {
            body();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& e) {
            ++failed;
            std::cerr << "FAIL " << name << ": " << e.what() << '\n';
        }
    };
    run("closed_analytic_heat_balance_to_roundoff", closed_analytic_heat_balance_to_roundoff);
    run("closed_analytic_net_force_to_roundoff", closed_analytic_net_force_to_roundoff);
    run("unbalanced_load_retains_sign_and_constrained_rows",
        unbalanced_load_retains_sign_and_constrained_rows);
    for (int missing = 0; missing < 3; ++missing)
        run("null_mechanics_object_" + std::to_string(missing), [=] {
            Mechanics s;
            double force[3] = {9, 8, 7};
            const auto status =
                solve::fill_net_force_from_residual(missing == 0 ? nullptr : s.A.value,
                                                    missing == 1 ? nullptr : s.x.value,
                                                    missing == 2 ? nullptr : s.b.value,
                                                    force);
            require(status.error == "null_petsc_object", "each null mechanics handle rejected");
            for (std::size_t d = 0; d < 3; ++d)
                near(force[d], 9 - static_cast<double>(d), 9, "failed call preserves output");
        });
    return failed ? 1 : 0;
}
