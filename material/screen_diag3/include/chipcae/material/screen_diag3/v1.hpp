#pragma once
#include <array>
#include <chipcae/material/material_params.hpp>
#include <jsoncons/json.hpp>
#include <span>
#include <vector>
namespace chipcae::material::screen_diag3::v1 {
// Caller owns Kokkos initialization. Input arrays stay contiguous in process.
std::vector<unsigned char>
check_tensors(std::span<const std::array<double, 3>> tensors, double lower, double upper);
// Internal acceptance seam; not an extension of a frozen input schema.
jsoncons::json evaluate(const jsoncons::json& request, std::span<const MaterialParams> materials);
} // namespace chipcae::material::screen_diag3::v1
