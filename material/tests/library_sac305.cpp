#include "chipcae/material/schema.hpp"

#include <Kokkos_Core.hpp>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <jsoncons/json.hpp>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace chipcae::material;

namespace {
void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

std::string read(const std::filesystem::path& path) {
    std::ifstream file(path);
    require(bool(file), "material library fixture must be readable");
    std::ostringstream text;
    text << file.rdbuf();
    require(!file.bad() && bool(text), "material library fixture read must succeed");
    return text.str();
}
} // namespace

int main(int argc, char** argv) {
    try {
        Kokkos::ScopeGuard guard(argc, argv);
        require(argc == 2, "expected one material library path");
        const std::filesystem::path path = argv[1];
        for (const bool delivery : {false, true}) {
            const auto result = validate_material_library_file(path.string(), delivery);
            for (const auto& issue : result.issues) {
                std::fprintf(stderr,
                             "validation (%s): %s: %s\n",
                             delivery ? "delivery" : "normal",
                             issue.field_path.c_str(),
                             issue.message.c_str());
            }
            require(result.ok && result.issues.empty(),
                    "sac305 library must validate without issues in both delivery modes");
        }

        const auto json = read(path);
        const auto cards = parse_material_library_json(json, true);
        require(cards.size() == 1, "library must contain exactly one card");
        const auto& card = cards[0];
        require(card.id == "sac305", "material id must be sac305");
        require(card.kind == ModelKind::ThermoElastic, "model must be thermo_elastic");
        require(card.elastic_symmetry == ElasticSymmetry::Isotropic,
                "elastic symmetry must be isotropic");
        require(card.thermal.symmetry == ThermalSymmetry::Isotropic,
                "thermal expansion symmetry must be isotropic");
        require(card.thermal.cte_type == CteType::Tangent, "CTE type must be tangent");

        // Exact equality locks decoded data-card literals as required by the brief.
        // Unit conversions and independent literature checks below use separate tolerances.
        require(card.conductivity.has_value(), "conductivity must be present");
        require(*card.conductivity == 58, "conductivity must be 58 W/(m K)");
        require(card.density == 7380, "density must be 7380 kg/m3");
        require(card.thermal.T_sf == 298.15, "stress-free temperature must be 298.15 K");

        const auto& elastic = card.elastic_table;
        require(elastic.num_temperatures() == 2 && elastic.num_columns() == 2,
                "elastic table must have two temperatures and two columns");
        require(elastic.temperatures() == std::vector<Real>{250, 400},
                "elastic temperatures must be 250 K and 400 K");
        require(elastic.columns()[0] == std::vector<Real>{50e9, 50e9},
                "E must be 50e9 Pa at both temperatures");
        require(elastic.columns()[1] == std::vector<Real>{0.36, 0.36},
                "Poisson ratio must be 0.36 at both temperatures");
        require(elastic.interpolation() == Interpolation::Linear,
                "elastic interpolation must be linear");
        require(elastic.extrapolation() == Extrapolation::Clamp,
                "elastic extrapolation must clamp");

        const auto& cte = card.cte_table;
        require(cte.num_temperatures() == 2 && cte.num_columns() == 1,
                "CTE table must have two temperatures and one column");
        require(cte.temperatures() == std::vector<Real>{250, 400},
                "CTE temperatures must be 250 K and 400 K");
        require(cte.columns()[0] == std::vector<Real>{21.6e-6, 21.6e-6},
                "alpha must be 21.6e-6 1/K at both temperatures");
        require(cte.interpolation() == Interpolation::Linear, "CTE interpolation must be linear");
        require(cte.extrapolation() == Extrapolation::Clamp, "CTE extrapolation must clamp");

        // A: Solder Connection, Solder Alloy Technical Specification, p. 1, SAC305 row.
        // B: Sawamura/Igarashi, Difference Between Various Sn/Ag/Cu Solder Compositions,
        // 2005-06-29, p. 13, Chart 2. Original units are independent of the parsed card.
        // These tolerances cover floating-point representation in unit conversions only.
        constexpr Real rho_ref = 7.38 * 1000;
        require(std::abs(card.density - rho_ref) <= 1e-9,
                "density must match 7.38 g/cm3 within 1e-9 kg/m3 absolute");
        constexpr Real E_ref = 50 * 1e9;
        constexpr Real alpha_ref = 21.6 * 1e-6;
        for (std::size_t i = 0; i < elastic.num_temperatures(); ++i) {
            require(std::abs(elastic.columns()[0][i] - E_ref) / E_ref <= 1e-12,
                    "each E must match 50 GPa within 1e-12 relative");
        }
        for (std::size_t i = 0; i < cte.num_temperatures(); ++i) {
            require(std::abs(cte.columns()[0][i] - alpha_ref) / alpha_ref <= 1e-12,
                    "each alpha must match 21.6 ppm/K within 1e-12 relative");
        }

        // F: CRC Handbook of Chemistry and Physics, 81st ed., p. 4-93 elemental tables,
        // plus the alternate 20 C Sn density cited in the brief. The 1% budget covers
        // Sn source variation and neglected excess volume; it is a magnitude/unit check.
        for (const Real rho_Sn : {7.265, 7.289}) {
            const Real rho_mix = 1000 / (0.965 / rho_Sn + 0.030 / 10.49 + 0.005 / 8.96);
            require(std::abs(card.density - rho_mix) / rho_mix <= 1e-2,
                    "density must match both elemental mixture estimates within 1% relative");
        }

        // C: Tanaka et al., Elastic Properties of Sn-Based Pb-Free Solder Alloys Determined
        // by Ultrasonic Pulse Echo Method, Materials Transactions 46(6), pp. 1271-1273
        // (2005), Table 1: Sn-3.5Ag at 25 C, E=51.0 +/-0.1 GPa, nu=0.36 +/-0.01.
        // The brief budgets 5% in E and 0.02 in nu for measurement/alloy differences.
        // No literature tolerance covers algorithm error or replaces the literal locks.
        for (std::size_t i = 0; i < elastic.num_temperatures(); ++i) {
            const Real E = elastic.columns()[0][i];
            const Real nu = elastic.columns()[1][i];
            require(std::abs(E - 51.0e9) / 51.0e9 <= 0.05,
                    "each E must match Tanaka's 51.0 GPa within 5% relative");
            require(std::abs(nu - 0.36) <= 0.02,
                    "each Poisson ratio must match Tanaka's 0.36 within 0.02 absolute");
            require(-1 < nu && nu < 0.5, "each Poisson ratio must lie strictly between -1 and 0.5");
            const Real G = E / (2 * (1 + nu));
            const Real K = E / (3 * (1 - 2 * nu));
            require(G > 0, "each shear modulus E/(2(1+nu)) must be positive");
            require(K > 0, "each bulk modulus E/(3(1-2nu)) must be positive");
        }

        // D: Kester SAC305 Technical Data Sheet, 2022-03-16, p. 2: 21.9 ppm/C.
        // E: Indium Indalloy 256 for Preforms, PDS 100346 R0, Selected Properties:
        // 21 ppm/C and 61 W/mK. Closed intervals span A/B/D/E source differences.
        for (const Real alpha : cte.columns()[0]) {
            require(21.0e-6 <= alpha && alpha <= 21.9e-6,
                    "each alpha must lie in the literature interval [21.0, 21.9] ppm/K");
        }
        require(58 <= *card.conductivity && *card.conductivity <= 61,
                "conductivity must lie in the literature interval [58, 61] W/(m K)");

        // MaterialParams does not retain provenance; inspect it after public API validation.
        const auto document = jsoncons::json::parse(json);
        const auto& provenance = document.at("materials").at(0).at("provenance");
        require(provenance.at("source_type").as<std::string>() == "literature",
                "provenance source_type must be literature");
        require(provenance.at("confidence").as<std::string>() == "low",
                "provenance confidence must be low");
        const auto reference = provenance.at("reference").as<std::string>();
        for (const auto* token : {"solderconnection.com/wp-content/uploads/2023/03/"
                                  "Solder-Alloy-Technical-Specifications.pdf",
                                  "almit.com/dloads/Agents/SAC%20Alloy%20Comparison.pdf",
                                  "Sawamura",
                                  "Chart 2",
                                  "7.38",
                                  "58",
                                  "50 GPa",
                                  "0.36",
                                  "21.6",
                                  "Tanaka",
                                  "Kester",
                                  "Indium"}) {
            require(reference.find(token) != std::string::npos,
                    ("reference must contain " + std::string(token)).c_str());
        }
        const auto notes = provenance.at("notes").as<std::string>();
        require(notes.starts_with("近似"), "provenance notes must start with 近似");
        for (const auto* token : {"6.9", "20-100", "298.15", "250", "400"}) {
            require(notes.find(token) != std::string::npos,
                    ("notes must contain " + std::string(token)).c_str());
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "material_library_sac305: %s\n", error.what());
        return 1;
    }
    return 0;
}
