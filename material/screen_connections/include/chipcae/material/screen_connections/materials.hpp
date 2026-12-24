#pragma once
#include <chipcae/geometry/ecad/ipc2581.hpp>
#include <map>
#include <string>
#include <vector>

namespace chipcae::material::screen_connections {
// Validate effective mapped IDs against the explicit thermal inventory. Return
// the unresolved material/layer in the error; do not rename source layer names.
std::string validate_material_inventory(const geometry::ecad::EcadModel& model,
                                        const std::map<std::string, double>& conductivity,
                                        const std::vector<std::string>& opening_fills);
} // namespace chipcae::material::screen_connections
