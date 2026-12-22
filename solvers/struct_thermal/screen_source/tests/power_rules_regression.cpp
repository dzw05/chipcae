// Include the implementation to exercise failure atomicity and malformed events directly.
#include "../../../fvm/screen/power_rules.cpp"

// Bypass the upstream validator only in this test translation unit to exercise
// adapter arithmetic guards with synthetic checked rows.
namespace chipcae::screen {
std::string adapter_checked_rows(std::string_view request) {
    return std::string(request);
}
} // namespace chipcae::screen
#define power_rules_v1 adapter_checked_rows
#include "../src/case_adapter.cpp"
#undef power_rules_v1

#include <iostream>

int main(int argc, char** argv) {
    using namespace chipcae::screen;
    if (argc != 2)
        return 2;
    try {
        if (std::string(argv[1]) == "adapter") {
            const J base = J::parse(
                R"({"ok":true,"case":{"layers":[{"layer_id":"L","thickness_um":40}],"dies":[{"die_id":"D","layer_id":"L","rect_um":[0,0,4,4],"power_W":1,"spots":[{"spot_id":"S","rect_um":[0,0,2,2],"power_W":0.5}]}]},"rows":[{"die_id":"D","background_W":0.5,"spots":[{"spot_id":"S","power_W":0.5}]}]})");
            bool pass = true;
            for (int test = 0; test < 5; ++test) {
                J checked = base;
                auto& die = checked["case"]["dies"][0];
                if (test == 1) // full = infinity * zero = NaN
                    die["rect_um"] = J::array({-1e308, 0., 1e308, 0.});
                if (test == 2) // full overflows to infinity
                    die["rect_um"] = J::array({0., 0., 1e308, 1e308});
                if (test == 3) // spot union area overflows to infinity
                    die["spots"][0]["rect_um"] = J::array({0., 0., 1e308, 1e308});
                if (test == 4) // full < area
                    die["rect_um"] = J::array({0., 0., 1., 1.});
                const auto result = chipcae::screen_source::v1::adapt_case(checked.to_string());
                bool ok = test == 0 ? result.error.empty() && result.outside_spots_m3.size() == 1 &&
                                          std::abs(result.outside_spots_m3[0] - 480e-18) <=
                                              1e-12 * 480e-18
                                    : !result.error.empty() && result.outside_spots_m3.empty();
                if (test != 0 && !result.error.empty()) {
                    const auto errors = J::parse(result.error);
                    ok = ok && errors.is_array() && errors.size() == 1 &&
                         errors[0]["code"] == "INPUT_INVALID" &&
                         errors[0]["affected_object"]["id"] == "D" &&
                         errors[0]["field"] == "/dies/D/rect_um" &&
                         errors[0]["next_action"] == "correct input";
                }
                std::cout << (ok ? "PASS" : "FAIL") << " adapter area case " << test << '\n';
                pass = pass && ok;
            }
            if (!pass)
                return 1;
        } else if (std::string(argv[1]) == "move") {
            const J original = J::parse(
                R"({"schema": "chipcae.screen-case/1", "footprint_um": [320, 240], "materials": [{"material_id": "M", "k_W_mK": 12}], "layers": [{"layer_id": "L1", "thickness_um": 40, "material_id": "M"}, {"layer_id": "L2", "thickness_um": 40, "material_id": "M"}], "dies": [{"die_id": "D1", "display_name": "synthetic", "layer_id": "L2", "material_id": "M", "rect_um": [0, 0, 160, 160], "power_W": 0.08, "spots": [{"spot_id": "S1", "rect_um": [21, 33, 61, 73], "power_W": 0.03}]}, {"die_id": "D2", "display_name": "zero", "layer_id": "L2", "material_id": "M", "rect_um": [160, 0, 320, 160], "power_W": 0, "spots": []}], "boundary": {"ambient_C": 35, "bottom_C": 35, "top_W_m2K": 5000, "stress_free_C": 25, "sides": "adiabatic", "contact": "none"}, "metrics": ["die_peak", "hotspot"]})");
            double total = 0;
            validate(original, total);
            bool rects_rejected = true;
            for (int test = 0; test < 3; ++test) {
                J c = original;
                auto& die = c["dies"][1];
                if (test == 0)
                    die.erase("rect_um");
                else if (test == 1)
                    die["rect_um"] = "invalid";
                else
                    die["rect_um"] = J::array({160, 0});
                bool rejected = false;
                try {
                    validate(c, total);
                } catch (const Invalid& error) {
                    rejected = error.field.find("/rect_um") != std::string::npos;
                } catch (const std::exception& error) {
                    std::cerr << "generic exception: " << error.what() << '\n';
                }
                std::cout << (rejected ? "PASS" : "FAIL") << " second die rect case " << test
                          << '\n';
                rects_rejected = rects_rejected && rejected;
            }
            if (!rects_rejected)
                return 1;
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
