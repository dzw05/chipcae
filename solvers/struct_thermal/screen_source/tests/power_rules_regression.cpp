// Include the implementation to exercise failure atomicity and malformed events directly.
#include "../../../fvm/screen/power_rules.cpp"

#include <iostream>

int main(int argc, char** argv) {
    using namespace chipcae::screen;
    if (argc != 2)
        return 2;
    try {
        if (std::string(argv[1]) == "move") {
            const J original = J::parse(
                R"({"schema": "chipcae.screen-case/1", "footprint_um": [320, 240], "materials": [{"material_id": "M", "k_W_mK": 12}], "layers": [{"layer_id": "L1", "thickness_um": 40, "material_id": "M"}, {"layer_id": "L2", "thickness_um": 40, "material_id": "M"}], "dies": [{"die_id": "D1", "display_name": "synthetic", "layer_id": "L2", "material_id": "M", "rect_um": [0, 0, 160, 160], "power_W": 0.08, "spots": [{"spot_id": "S1", "rect_um": [21, 33, 61, 73], "power_W": 0.03}]}, {"die_id": "D2", "display_name": "zero", "layer_id": "L2", "material_id": "M", "rect_um": [160, 0, 320, 160], "power_W": 0, "spots": []}], "boundary": {"ambient_C": 35, "bottom_C": 35, "top_W_m2K": 5000, "stress_free_C": 25, "sides": "adiabatic", "contact": "none"}, "metrics": ["die_peak", "hotspot"]})");
            for (const auto& delta : {J::array({1, 0.5}), J::array({200, 0})}) {
                J c = original;
                J edit = J::parse(R"({"die_id":"D1","spot_id":"S1"})");
                edit["delta_um"] = delta;
                bool rejected = false;
                try {
                    move_spot(c, edit);
                } catch (const Invalid&) {
                    rejected = true;
                }
                if (!rejected || c != original) {
                    std::cerr << "failed move changed original case or was accepted\n";
                    return 1;
                }
            }
        } else {
            std::vector<std::set<std::string>> objects;
            bool rejected = false;
            try {
                inspect_event(objects,
                              jsoncons::staj_event(jsoncons::string_view("orphan"),
                                                   jsoncons::staj_event_type::key));
            } catch (const Invalid& error) {
                rejected = error.id == "request" && error.field == "/orphan" &&
                           error.reason == "key outside object";
            }
            if (!rejected || !objects.empty())
                return 1;
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "PASS " << argv[1] << '\n';
}
