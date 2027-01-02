#include <Kokkos_Core.hpp>
#include <chipcae/material/screen_diag3/v1.hpp>
#include <iostream>
#include <string>
#include <vector>
int main() {
    Kokkos::ScopeGuard kokkos;
    std::string line;
    while (std::getline(std::cin, line)) {
        const auto request = jsoncons::json::parse(line);
        std::vector<chipcae::material::MaterialParams> materials;
        if (request.contains("materials")) {
            for (const auto& entry : request.at("materials").array_range()) {
                chipcae::material::MaterialParams material;
                material.id = entry.at("id").as<std::string>();
                if (entry.contains("conductivity"))
                    material.conductivity = entry.at("conductivity").as<double>();
                materials.push_back(material);
            }
        }
        std::cout << chipcae::material::screen_diag3::v1::evaluate(request, materials) << '\n';
    }
}
