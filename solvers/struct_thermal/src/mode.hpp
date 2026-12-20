#pragma once
#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <charconv>
#include <cmath>
#include <stdexcept>

namespace chipcae::solvers::struct_thermal::detail {
template <class T>
T argument(int& i, int argc, char** argv) {
    if (++i >= argc)
        throw std::invalid_argument("missing option value");
    std::string_view token(argv[i]);
    T value{};
    auto end = token.data() + token.size();
    auto r = std::from_chars(token.data(), end, value);
    if (r.ec != std::errc{} || r.ptr != end || !std::isfinite(value))
        throw std::invalid_argument("invalid option value");
    return value;
}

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
