#include <Kokkos_Core.hpp>
#include <chipcae/material/screen_diag3/v1.hpp>
#include <iostream>
#ifdef CHIPCAE_DIAG3_RECHECK
#include "recheck.hpp"
#include <chrono>
#include <filesystem>
#include <stdexcept>
#endif
#include <string>
#include <vector>
#ifdef CHIPCAE_DIAG3_RECHECK
// Own the copied sealed inputs; never write aliases into the source fixture directory.
struct RecheckFixture {
    std::filesystem::path dir;
    RecheckFixture() {
        const auto root = std::filesystem::temp_directory_path();
        do {
            dir = root / ("diag3-recheck-" + std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()));
        } while (!std::filesystem::create_directory(dir));
        for (const auto& entry : std::filesystem::directory_iterator(FIXTURES))
            if (entry.is_regular_file())
                std::filesystem::copy_file(entry.path(), dir / entry.path().filename());
    }
    ~RecheckFixture() { std::error_code ec; std::filesystem::remove_all(dir, ec); }
};
#endif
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
            RecheckFixture fixture;
            const auto source = request.at("after_source").as<std::string>();
            const std::filesystem::path logical(source);
            if (source.empty() || logical.is_absolute() || logical.has_parent_path())
                throw std::invalid_argument("expected sibling evidence source");
            if (!std::filesystem::exists(fixture.dir / logical))
                std::filesystem::copy_file(fixture.dir / "equivalent-evidence.txt",
                                           fixture.dir / logical);
            auto q = material_recheck::fixture_request(fixture.dir);
            q.after_source = source;
            services = material_recheck::services_for(q);
#endif
            std::cout << leaf::evaluate(request, materials, services) << '\n';
        }
    }
}
