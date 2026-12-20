#pragma once
#include "chipcae/solvers/fvm/temperature_map.hpp"
#include "chipcae/solvers/fvm/thermal.hpp"

#include <functional>
#include <optional>
#include <span>

namespace chipcae::solvers::fem::product {
using Point = std::array<double, 3>;
enum class Kind { Hex27, Prism1, Prism2 };
struct Material {
    double young{}, poisson{}, alpha{};
    // Optional row-major engineering C in
    // (xx,yy,zz,yz,xz,xy) order; alpha3 is active only when C is supplied.
    std::optional<std::array<double, 36>> C{};
    std::array<double, 3> alpha3{};
};
struct Cell {
    Kind kind{};
    std::vector<std::array<double, 2>> footprint; // simple CCW, no holes
    double z0{}, z1{}, eta{};
    Material material;
    Index parent_elem_gid{};
    std::size_t source_cv{}; // required original FV identity, including merges
};
struct Problem {
    std::vector<Cell> cells;
    std::vector<double> heat_capacity;
    double reference_temperature{};
    std::optional<std::string> preconditioner; // I22: no default
    // Essential values are functionals, not samples: face/cell means are
    // integrated by the assembler. Partial essential faces fail closed.
    std::function<std::optional<double>(const Point&, std::size_t)> essential;
    std::function<Point(const Point&)> body;
    std::optional<double> rtol = std::nullopt;
    std::optional<int> max_iter = std::nullopt;
};
struct Result {
    std::vector<Point> nodes; // point DOFs or representative locations of means
    std::vector<double> displacement, temperature;
    std::vector<fvm::TemperaturePoint> temperature_points;
    std::vector<std::vector<std::size_t>> cell_nodes;
    std::size_t free_dofs{};
    int reason{}, iterations{};
    bool zero_rhs{};
    double residual_norm{}, rhs_norm{};
    std::string pc_requested, pc_used;
    double max_slave_essential_deviation{};
    std::size_t slave_essential_checked{};
    // Process-local temperature rise, in the same quadrature order as temperature.
    std::vector<double> temperature_delta;
};
// Sparse production assembly; same entry point is consumed by the application
// and the manufactured tests. No direct solve or fallback exists here.
mesh::Expected<Result> solve(const fvm::FvGrid&, const fvm::ThermalResult&, const Problem&);
} // namespace chipcae::solvers::fem::product
