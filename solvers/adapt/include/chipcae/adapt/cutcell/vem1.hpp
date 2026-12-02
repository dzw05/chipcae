#pragma once
#include "chipcae/adapt/cutcell/polymesh.hpp"

#include <functional>
#include <map>
#include <memory>

namespace chipcae::adapt::cutcell {
namespace k2 {
struct Solution;
}
struct Material {
    double conductivity{1}, young{1}, poisson{.3}, expansion{};
};
using Materials = std::map<int, Material>;
struct CsrMatrix {
    std::vector<std::size_t> offsets, columns;
    std::vector<double> values;
    std::vector<std::vector<double>> coarse_modes; // optional balanced coarse preconditioner
    std::size_t size() const { return offsets.empty() ? 0 : offsets.size() - 1; }
    std::vector<double> multiply(std::span<const double>) const;
};
struct SolveStats {
    std::string solver;
    double setup_seconds{}, solve_seconds{}, operator_complexity{};
    std::size_t levels{};
    std::uint64_t peak_rss_mib{};
};
struct LinearSolve {
    std::vector<double> x;
    std::size_t iterations{};
    double relative_residual{};
};
Result<LinearSolve> pcg(const CsrMatrix&,
                        std::span<const double> rhs,
                        std::span<const double> initial = {},
                        double tolerance = 2e-13);
struct Triplet {
    std::size_t row{}, column{};
    double value{};
};
CsrMatrix compress(std::size_t n, std::vector<Triplet>);
struct Projection {
    Vec3 origin{};
    std::vector<Vec3> gradients;  // one coefficient per cell vertex
    std::vector<double> integral; // exact integral of the linear projection of each basis function
    Matrix remainder;             // I - Pi_1 at vertices
};
Result<std::vector<Projection>> projections(const Mesh&);
std::vector<double> face_weights(const Mesh&, const Face&);
using Constraint = std::function<std::optional<double>(std::size_t, const Vec3&, std::size_t)>;
struct HeatProblem {
    Materials materials;
    Constraint dirichlet;
    std::function<double(const Vec3&, int)> source;
    std::function<double(const Vec3&, const Vec3&, int)> neumann;
};
struct MechanicsProblem {
    Materials materials;
    Constraint dirichlet;
    std::vector<double> delta_temperature; // cellwise thermal strain input
    // Optional affine heat projection: delta_temperature is its value at the
    // volume centroid. Empty means a prescribed cellwise constant temperature.
    std::vector<Vec3> temperature_gradient;
    std::function<Vec3(const Vec3&, int)> body_force;
    std::function<Vec3(const Vec3&, const Vec3&, int)> neumann;
};
struct Field {
    std::shared_ptr<k2::Solution> quadratic; // full k=2 state, when present
    std::size_t components{1};
    std::vector<double> nodal;           // mesh vertex id * components + component
    std::vector<Vec3> mean, gradient[3]; // cellwise component means and gradients
    double value(std::size_t cell, const Projection&, const Vec3&, std::size_t component = 0) const;
};
struct Solution {
    SolveStats solver_stats;
    Field field;
    std::vector<Projection> projection;
    CsrMatrix matrix;                   // reduced, homogeneous adjoints use the identical matrix
    std::vector<std::size_t> free_dofs; // reduced index -> full index
    std::vector<double> rhs;            // reduced assembled load, including essential elimination
    std::vector<double> stabilization;
    std::size_t iterations{};
    double relative_residual{};
};
double temperature_value(const Mesh&, const MechanicsProblem&, std::size_t, const Vec3&);
Result<bool>
set_temperature(const Mesh&, const Solution& heat, double reference, MechanicsProblem&);
Result<Solution> solve_heat(const Mesh&, const HeatProblem&, std::span<const double> initial = {});
Result<Solution>
solve_mechanics(const Mesh&, const MechanicsProblem&, std::span<const double> initial = {});
Result<Field> solve_adjoint(const Mesh&, const Solution&, std::span<const double> full_load);
Field project_field(const Mesh&,
                    const std::vector<Projection>&,
                    std::span<const double>,
                    std::size_t components);
// Steady nodal warm starts evaluate old Pi u. No conservation claim for transient quantities.
Result<std::vector<double>> transfer(const Mesh& old_mesh, const Solution&, const Mesh& new_mesh);
std::array<double, 6>
stress(const Material&, const std::array<Vec3, 3>& gradient, double delta_temperature);
Vec3 traction(const std::array<double, 6>& stress, const Vec3& normal);
std::vector<bool> boundary_vertices(const Mesh&);
Constraint rigid_constraints(const Mesh&);
} // namespace chipcae::adapt::cutcell
