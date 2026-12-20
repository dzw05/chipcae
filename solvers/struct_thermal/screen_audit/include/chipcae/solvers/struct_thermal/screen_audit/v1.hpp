#pragma once
#include <array>
#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <vector>
namespace chipcae::solvers::struct_thermal::screen_audit::v1 {
struct Error {
    std::string stage, reason;
    explicit operator bool() const { return !reason.empty(); }
};
struct Face {
    std::size_t axis, j, i, k, lo;
    std::ptrdiff_t hi;
    unsigned side;
};
struct Recovery {
    double xf, out_lo_W, out_hi_W;
};
struct Boundary {
    double diag, rhs, xf, out_W;
};
enum class Gate { residual, cell, global, side };
Error checked_shape(std::array<std::size_t, 3>, std::size_t&);
Error permute(std::array<std::size_t, 3>,
              std::span<const double>,
              bool prototype_to_contract,
              std::span<double>);
Error enumerate(std::array<std::size_t, 3>, const std::function<Error(const Face&)>&);
Recovery recover_internal(double g1, double g2, double x1, double x2);
Boundary recover_boundary(
    unsigned side, double g, double hA, double x, double reference, double bottom, double ambient);
bool compare(Gate, double);
struct Edge {
    std::size_t lo, hi;
    double G;
};
struct BoundaryTerm {
    std::size_t cv;
    double diag, rhs;
};
struct ProductionAuditViewV1 {
    std::span<const double> rhs, x;
    std::span<const Edge> edges;
    std::span<const BoundaryTerm> boundary;
    bool boundary_first = false;
    int native_exit = 0;
};
struct Replay {
    std::vector<double> residual;
    bool zero_rhs = false, pass = false;
    double relative = 0;
};
Error replay(const ProductionAuditViewV1&, Replay&);
Error write_f8(const std::string& path, std::span<const double>, std::size_t chunk);
} // namespace chipcae::solvers::struct_thermal::screen_audit::v1
