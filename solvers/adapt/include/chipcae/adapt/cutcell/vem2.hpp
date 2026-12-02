#pragma once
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
    Materials materials;
    // Coordinate-based, also for moments: prescribed face/cell values are
    // integrated averages. Mixed prescribed/free samples of a moment fail.
    std::function<std::optional<double>(const Vec3&, std::size_t)> dirichlet;
    std::function<Vec3(const Vec3&, int)> source;
    std::function<Vec3(const Vec3&, const Vec3&, int)> neumann;
    std::vector<double> delta_temperature;
};
struct Solution {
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
// This independent verification path does not change k=1 or its stop gate.
Result<Solution> solve_heat(const Mesh&, const Problem&);
Result<Solution> solve_mechanics(const Mesh&, const Problem&);
// Signed retained-piece fans; Duffy/Gauss integration exact through degree 6.
double integrate_cell(const Mesh&, std::size_t, const std::function<double(const Vec3&)>&);
double integrate_face(const Mesh&, const Face&, const std::function<double(const Vec3&)>&);
} // namespace chipcae::adapt::cutcell::k2
