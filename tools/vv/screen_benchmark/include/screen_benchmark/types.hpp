// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace screen_benchmark::v1 {
struct Case {
    std::array<std::size_t, 3> shape;
    std::array<double, 3> conductivity{2., 3., 4.};
    double top_h = 1.;
    double top_power_W = 1.;
};
enum class Operator { csr, shared_face, matrix_free };
struct Selection {
    Operator op;
    std::string pc = "jacobi";
};
struct Evidence {
    std::string method = "synthetic-cpu-tpfa/1";
    std::size_t native_calls = 0;
    std::size_t iterations = 0;
    double relative_residual = 0.;
    double max_cell_W = 0.;
    double global_W = 0.;
    std::array<double, 4> lateral_W{};
    double max_reference_error_K = 0.;
    double setup_s = 0.;
    double solve_s = 0.;
    double recovery_s = 0.;
    double wall_s = 0.;
    std::size_t lifetime_rss_bytes = 0;
    std::size_t exchange_bytes = 0;
};
struct Context {
    Case input;
    Selection selection;
    std::vector<double> rhs, diagonal, field;
};
// Independent layered resistance solution for this top-loaded homogeneous column.
std::vector<long double> column_reference(const Case& input);
} // namespace screen_benchmark::v1
