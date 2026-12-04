#pragma once
#include "chipcae/adapt/cutcell/amg.hpp"
#include "chipcae/adapt/cutcell/vem1.hpp"

namespace chipcae::adapt::cutcell::k2 {
enum class DofKind { Vertex, EdgeMidpoint, FaceMean, CellMean };
// Unique keys are (kind, entity): active mesh vertices in index order, then
// lexicographically sorted endpoint-pair edges, mesh faces and mesh cells.
// Shared entities have one DOF; missing entities fail assembly, never merge.
struct Dof {
    DofKind kind{};
    std::size_t entity{};
    Vec3 point{};
};
struct Polynomial {
    Vec3 origin{}, inverse_size{1, 1, 1};
    std::vector<std::array<double, 10>> coefficients; // component, scaled P2 monomial
    double value(const Vec3&, std::size_t component = 0) const;
    Vec3 gradient(const Vec3&, std::size_t component = 0) const;
};
struct Problem {
    // Explicit opt-in for small analytic verification only; package state ignores it.
    bool verification_direct{};
    Materials materials;
    // Coordinate-based, also for moments: prescribed face/cell values are
    // integrated averages. Mixed prescribed/free samples of a moment fail.
    std::function<std::optional<double>(const Vec3&, std::size_t)> dirichlet;
    std::function<Vec3(const Vec3&, int)> source;
    std::function<Vec3(const Vec3&, const Vec3&, int)> neumann;
    std::vector<double> delta_temperature;
    std::vector<Vec3> temperature_gradient; // optional affine field about each cell centroid
};
struct CellOperator {
    std::vector<std::size_t> ids;
    Matrix projection, polynomial_dofs;
    double stabilization_scale{};
};
struct FaceOperator {
    std::vector<std::size_t> ids;
    Vec3 origin{};
    std::array<Vec3, 3> axes{};
    Matrix projection;
};
struct System {
    bool verification_direct{};
    std::vector<Vec3> points;
    std::size_t components{};
    CsrMatrix matrix;
    AmgSpace solver_space;
    std::vector<double> rhs;
    std::vector<Vec3> ordering_points;
    std::vector<std::size_t> free_indices;
    std::vector<CellOperator> cells;
    std::vector<FaceOperator> faces;
};
struct Solution {
    SolveStats solver_stats;
    std::shared_ptr<System> system;
    std::vector<Dof> dofs;
    // The authoritative refined direct iterate is retained in extended_values.
    // values is its double sampling for existing output/verification clients.
    std::vector<long double> extended_values;
    std::vector<double> values;    // DOF * component count + component
    std::vector<Polynomial> cells; // stable mesh cell index
    std::size_t free_dofs{}, iterations{};
    double relative_residual{};
};
// Enhanced conforming P2 VEM, including face and cell mean moments.
// The same operators are retained for homogeneous adjoints and package QoIs.
std::vector<Dof> layout(const Mesh&);
AmgSpace
vertex_auxiliary_space(const Mesh&, std::span<const Dof>, std::span<const std::size_t> free);
Result<Solution> solve_heat(const Mesh&, const Problem&);
Result<Solution> solve_mechanics(const Mesh&, const Problem&, std::span<const double> initial = {});
Result<Solution> solve_adjoint(const Solution&, std::span<const double> full_load);
double face_value(const FaceOperator&,
                  std::span<const double> values,
                  const Vec3&,
                  std::size_t components,
                  std::size_t component);
Polynomial basis_function(const Solution&, std::size_t cell, std::size_t local_column);
std::array<Vec3, 3> hessian(const Polynomial&, std::size_t component);
// Signed retained-piece fans; Duffy/Gauss integration exact through degree 6.
double integrate_cell(const Mesh&, std::size_t, const std::function<double(const Vec3&)>&);
double integrate_face(const Mesh&, const Face&, const std::function<double(const Vec3&)>&);
} // namespace chipcae::adapt::cutcell::k2
