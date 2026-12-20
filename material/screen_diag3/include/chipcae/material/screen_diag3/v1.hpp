#pragma once
#include <chipcae/material/material_params.hpp>
#include <jsoncons/json.hpp>
#include <span>
namespace chipcae::material::screen_diag3::v1 {
// Internal acceptance seam; not an extension of a frozen input schema.
jsoncons::json evaluate(const jsoncons::json& request, std::span<const MaterialParams> materials);
} // namespace chipcae::material::screen_diag3::v1
