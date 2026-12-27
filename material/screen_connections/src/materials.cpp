#include <chipcae/material/screen_connections/materials.hpp>
#include <cmath>

namespace chipcae::material::screen_connections {
std::string validate_material_inventory(const geometry::ecad::EcadModel& model,
                                        const std::map<std::string, double>& conductivity,
                                        const std::vector<std::string>& opening_fills) {
    auto known = [&](const std::string& id) {
        const auto it = conductivity.find(id);
        return it != conductivity.end() && std::isfinite(it->second) && it->second > 0;
    };
    for (const auto& layer : model.layers) {
        if (!known(layer.material))
            return "unknown thermal base material " + layer.material + " at " + layer.name;
        if (layer.copper && !known(layer.metal))
            return "unknown thermal metal " + layer.metal + " at " + layer.name;
    }
    for (const auto& id : opening_fills)
        if (!known(id))
            return "unknown opening fill material " + id;
    // This named library card is the RB1 first-run air assumption, including
    // the assembly gap. Its conductivity is fixed by the 2026-12-23 ruling.
    const auto air = conductivity.find("air_opening_reg");
    if (air != conductivity.end() &&
        (!known(air->first) || std::abs(air->second - 0.02551) > 1e-12))
        return "air_opening_reg conductivity differs from 0.02551 W/(m K)";
    return {};
}
} // namespace chipcae::material::screen_connections
