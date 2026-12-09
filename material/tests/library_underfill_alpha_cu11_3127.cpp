#include "chipcae/material/schema.hpp"

#include <Kokkos_Core.hpp>
#include <algorithm>
#include <array>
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
    require(bool(file), "underfill material library fixture must be readable");
    std::ostringstream text;
    text << file.rdbuf();
    require(!file.bad() && bool(text), "underfill material library fixture read must succeed");
    return text.str();
}
} // namespace

int main(int argc, char** argv) {
    try {
        Kokkos::ScopeGuard guard(argc, argv);
        require(argc == 2, "expected one underfill material library path");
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
                    "underfill library must validate without issues in both delivery modes");
        }

        const auto json = read(path);
        const auto cards = parse_material_library_json(json, true);
        require(cards.size() == 1, "underfill library must contain exactly one card");
        const auto& card = cards[0];
        require(card.id == "underfill_alpha_cu11_3127",
                "material id must be underfill_alpha_cu11_3127");
        require(card.kind == ModelKind::ThermoElastic, "model must be thermo_elastic");
        require(card.elastic_symmetry == ElasticSymmetry::Isotropic,
                "elastic symmetry must be isotropic");
        require(card.thermal.symmetry == ThermalSymmetry::Isotropic,
                "thermal expansion symmetry must be isotropic");
        require(card.thermal.cte_type == CteType::Tangent, "CTE type must be tangent");

        // Exact equality locks decoded data-card literals as required by the brief.
        // Unit conversions and independent source checks below use separate tolerances.
        require(card.conductivity.has_value(), "conductivity must be present");
        require(*card.conductivity == 0.857, "conductivity must be 0.857 W/(m K)");
        require(card.density == 1600, "density must be 1600 kg/m3");
        require(card.thermal.T_sf == 298.15, "stress-free temperature must be 298.15 K");

        const auto& elastic = card.elastic_table;
        require(elastic.num_temperatures() == 2 && elastic.num_columns() == 2,
                "elastic table must have two temperatures and two columns");
        require(elastic.temperatures() == std::vector<Real>{250, 400},
                "elastic temperatures must be 250 K and 400 K");
        require(elastic.columns()[0] == std::vector<Real>{9.12e9, 9.12e9},
                "E must be 9.12e9 Pa at both temperatures");
        require(elastic.columns()[1] == std::vector<Real>{0.34, 0.34},
                "Poisson ratio must be 0.34 at both temperatures");
        require(elastic.interpolation() == Interpolation::Linear,
                "elastic interpolation must be linear");
        require(elastic.extrapolation() == Extrapolation::Clamp,
                "elastic extrapolation must clamp");

        const auto& cte = card.cte_table;
        require(cte.num_temperatures() == 2 && cte.num_columns() == 1,
                "CTE table must have two temperatures and one column");
        require(cte.temperatures() == std::vector<Real>{250, 400},
                "CTE temperatures must be 250 K and 400 K");
        require(cte.columns()[0] == std::vector<Real>{29e-6, 29e-6},
                "alpha must be 29e-6 1/K at both temperatures");
        require(cte.interpolation() == Interpolation::Linear, "CTE interpolation must be linear");
        require(cte.extrapolation() == Extrapolation::Clamp, "CTE extrapolation must clamp");

        // A: Krayden CU11-3127, final-state properties: 9,120 MPa DMA storage modulus,
        // alpha1 = 29 ppm/C. A/B: as-supplied SG 1.55-1.65, midpoint 1.6.
        // These tolerances cover floating-point representation in unit conversions only.
        constexpr Real E_ref = 9120 * 1e6;
        constexpr Real alpha_ref = 29 * 1e-6;
        constexpr Real rho_ref = 1.6 * 1000;
        require(std::abs(card.density - rho_ref) <= 1e-9,
                "density must match SG 1.6 times 1000 within 1e-9 kg/m3 absolute");
        require(1550 <= card.density && card.density <= 1650,
                "density must lie in A/B's SG interval [1550, 1650] kg/m3");

        // A/B: silica mass fraction 0.56. F: sio2_eq density 2201 kg/m3.
        // G: B's unfilled/low-filled CU32-380 and CU13-3150 SG 1.1-1.2.
        // The 3% mixture budget checks magnitude/units, not material calibration.
        const auto mixture_density = [](Real resin_density) {
            return 1 / (0.56 / 2201 + 0.44 / resin_density);
        };
        const Real rho_1100 = mixture_density(1100);
        const Real rho_1200 = mixture_density(1200);
        require(0.97 * std::min(rho_1100, rho_1200) <= card.density &&
                    card.density <= 1.03 * std::max(rho_1100, rho_1200),
                "density must lie within 3% of the 56 wt% silica mixture range");

        // D: NAMICS Capillary Underfills for Flip Chip Packages, eight products.
        // Source intervals cover material differences, never algorithm error.
        constexpr std::array<Real, 8> moduli_gpa{6.5, 8.8, 11.5, 11.0, 12.0, 8.3, 8.0, 8.5};
        const auto [min_modulus, max_modulus] =
            std::minmax_element(moduli_gpa.begin(), moduli_gpa.end());
        for (std::size_t i = 0; i < elastic.num_temperatures(); ++i) {
            const Real E = elastic.columns()[0][i];
            const Real nu = elastic.columns()[1][i];
            require(std::abs(E - E_ref) / E_ref <= 1e-12,
                    "each E must match 9,120 MPa within 1e-12 relative");
            require(*min_modulus * 1e9 <= E && E <= *max_modulus * 1e9,
                    "each E must lie in NAMICS' modulus interval [6.5e9, 12e9] Pa");

            // C: Cheng et al. (2013), Table II at filler volume fractions 0.3/0.5;
            // Table I: silica nu 0.2 and pure epoxy nu 0.35.
            require(0.338 <= nu && nu <= 0.344,
                    "each Poisson ratio must lie in Cheng Table II's [0.338, 0.344]");
            require(0.2 <= nu && nu <= 0.35,
                    "each Poisson ratio must lie between the constituent values [0.2, 0.35]");
            require(-1 < nu && nu < 0.5, "each Poisson ratio must lie strictly between -1 and 0.5");
            require(E / (2 * (1 + nu)) > 0, "each shear modulus E/(2(1+nu)) must be positive");
            require(E / (3 * (1 - 2 * nu)) > 0, "each bulk modulus E/(3(1-2nu)) must be positive");
        }

        // A: alpha1 = 29 +/- 10 ppm/C, alpha2 = 107 ppm/C (excluded).
        // D: CTE 22-42 ppm/C. Require the intersection of A/D intervals.
        constexpr Real alpha_min = std::max(19, 22) * 1e-6;
        constexpr Real alpha_max = std::min(39, 42) * 1e-6;
        for (const Real alpha : cte.columns()[0]) {
            require(std::abs(alpha - alpha_ref) / alpha_ref <= 1e-12,
                    "each alpha must match 29 ppm/K within 1e-12 relative");
            require(alpha_min <= alpha && alpha <= alpha_max,
                    "each alpha must lie in the A/D intersection [22, 39] ppm/K");
            require(alpha < 107e-6, "each alpha must be below alpha2 = 107 ppm/K");
        }

        // E: Parker LORD LL3236, CoolTherm ME-541/542/543: k = 0.3/0.8/1.2 W/mK.
        require(0.3 <= *card.conductivity && *card.conductivity <= 1.2,
                "conductivity must lie in Parker's interval [0.3, 1.2] W/(m K)");
        // Convert 56 wt% using both constituent densities across the resin-density range.
        for (const Real resin_density : {1100, 1200}) {
            const Real filler_volume_fraction =
                (0.56 / 2201) / (0.56 / 2201 + 0.44 / resin_density);
            require(0.3 <= filler_volume_fraction && filler_volume_fraction <= 0.5,
                    "filler volume fraction from 56 wt% must lie in Cheng's [0.3, 0.5]");
        }

        // A: TMA Tg = 177 +/- 5 C; table endpoints must stay below the lower bound.
        constexpr Real Tg_lower = (177 - 5) + 273.15;
        require(elastic.temperatures().back() < Tg_lower,
                "elastic table maximum temperature must be below Tg lower bound 445.15 K");
        require(cte.temperatures().back() < Tg_lower,
                "CTE table maximum temperature must be below Tg lower bound 445.15 K");

        // MaterialParams does not retain provenance; inspect it after public API validation.
        const auto document = jsoncons::json::parse(json);
        const auto& provenance = document.at("materials").at(0).at("provenance");
        require(provenance.at("source_type").as<std::string>() == "datasheet",
                "provenance source_type must be datasheet");
        require(provenance.at("confidence").as<std::string>() == "low",
                "provenance confidence must be low");
        const auto reference = provenance.at("reference").as<std::string>();
        for (const auto* token :
             {"https://www.krayden.com/products/hitech-cu11-3127",
              "https://www.macdermidalpha.com/sites/default/files/2025-01/"
              "ALPHA%20HiTech%20Underfills%20Adhesives%20EN%2001Dec20%20FL.pdf",
              "https://www.iaeng.org/publication/WCE2013/WCE2013_pp2109-2114.pdf",
              "CU11-3127",
              "Cheng",
              "Table II",
              "9,120",
              "0.857",
              "29",
              "1.55",
              "0.338",
              "0.344",
              "NAMICS",
              "Parker"}) {
            require(reference.find(token) != std::string::npos,
                    ("reference must contain " + std::string(token)).c_str());
        }
        const auto notes = provenance.at("notes").as<std::string>();
        require(notes.starts_with("近似"), "provenance notes must start with 近似");
        for (const auto* token : {"Tg", "177", "107", "298.15", "250", "400", "260"}) {
            require(notes.find(token) != std::string::npos,
                    ("notes must contain " + std::string(token)).c_str());
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "material_library_underfill_alpha_cu11_3127: %s\n", error.what());
        return 1;
    }
    return 0;
}
