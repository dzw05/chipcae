#include <Kokkos_Core.hpp>
#include <chipcae/material/screen_diag3/v1.hpp>
#include <iostream>
#ifdef CHIPCAE_DIAG3_RECHECK
#include "recheck.hpp"
#endif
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
        namespace leaf = chipcae::material::screen_diag3::v1;
        if (!request.contains("model")) {
            std::cout << leaf::evaluate(request, materials) << '\n';
        } else {
            leaf::RecheckServices services;
#ifdef CHIPCAE_DIAG3_RECHECK
            auto q = material_recheck::fixture_request(FIXTURES);
            q.after_source = request.at("after_source").as<std::string>();
            services = material_recheck::services_for(q);
#endif
            std::cout << leaf::evaluate(request, materials, services) << '\n';
        }
    }
}
