#pragma once
#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <stdexcept>

namespace chipcae::solvers::struct_thermal::detail {
inline Operator parse_operator(std::string_view name) {
    if (name == "sparse")
        return Operator::sparse;
    if (name == "matrix-free")
        return Operator::matrix_free;
    if (name == "stencil")
        return Operator::stencil;
    throw std::invalid_argument("expected sparse, matrix-free or stencil");
}
} // namespace chipcae::solvers::struct_thermal::detail
