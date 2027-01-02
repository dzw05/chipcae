#pragma once
#include "chipcae/solvers/struct_thermal/thermal.hpp"
namespace chipcae::solvers::struct_thermal::detail {
// Private isolated prototype; public Problem and Options remain frozen.
struct NativeBoundary {
    int kind = 0; // 0 adiabatic, 1 fixed, 2 convection
    double temperature = 0, h = 0;
};
struct BoundarySet {
    NativeBoundary face[6];
    double reference = 0;
    const Field* surface_load = nullptr; // Host input, uploaded before device assembly.
    double surface_watts = 0;
};
mesh::Expected<Result> solve_native(const Problem&, const Options&, const BoundarySet&);
} // namespace chipcae::solvers::struct_thermal::detail
