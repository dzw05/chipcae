#pragma once
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>
namespace chipcae::struct_thermal::screen_residual {
enum class Status { unimplemented, pass, fail, rejected, unverified };
enum class Gate { relative, cell, global, adiabatic };
struct Boundary {
    std::size_t cell;
    unsigned side;
    double conductance;
    double temperature;
};
struct InputV1 {
    std::array<std::vector<double>, 3> axes{{{0, 1}, {0, 1}, {0, 1}}};
    std::array<std::vector<double>, 3> g{{{0}, {0}, {0}}};
    std::array<std::vector<double>, 3> conductivity{{{1}, {1}, {1}}};
    std::vector<Boundary> boundaries{{0, 4, 2, 0}, {0, 5, 2, 0}};
    std::vector<double> source{4}, rhs{4}, x{1};
    // Independent synthetic boundary primitives; film resistance is area-normalized (m2 K/W).
    double bottom_temperature = 0, ambient_temperature = 0, top_film_resistance = 0;
    bool native_success = true, native_zero = false;
    std::size_t iterations = 1, limit = 10;
    double rtol = 3e-10, pc_residual = 0;
};
struct ResultV1 {
    Status status = Status::unimplemented;
    std::vector<double> residual, cell_balance, face_outward;
    std::array<double, 6> side_power{};
    double global_balance = 0;
    std::size_t worst_cell = 0;
    std::optional<double> relative;
    bool zero_branch = false, eligible = false;
    std::string reason = "not implemented";
};
struct BindingV1 {
    std::string method = "cc_struct_tpfa/1", capability = "screen/1";
    std::string axes = "axes-A", pc = "pc-A", tolerance = "tol-A", threads = "threads-A";
    std::string transfer = "transfer-A", order = "order-A", mg = "mg-A", g = "g-A";
    std::string source = "source-A", rhs = "rhs-A", solution = "solution-A";
    bool lock_present = false, double_signed = false, independent = false;
    bool duplicate = false, missing = false, conflict = false;
};
Status compare(Gate, double);
ResultV1 evaluate_residual(const InputV1&);
ResultV1 evaluate_balance(const InputV1&);
ResultV1 validate_binding(const BindingV1&, const BindingV1&);
std::size_t cell_id(std::size_t i, std::size_t j, std::size_t k, std::size_t nx, std::size_t nz);
} // namespace chipcae::struct_thermal::screen_residual
