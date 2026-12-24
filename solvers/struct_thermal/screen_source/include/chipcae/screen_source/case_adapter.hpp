#pragma once
#include "source_v1.hpp"

#include <string_view>
namespace chipcae::screen_source::v1 {
struct AdaptedCase {
    std::vector<Source> sources;
    std::vector<double> layer_z_m;
    std::vector<double> outside_spots_m3;
    std::vector<double> signed_background_W;
    std::string error;
};
// Consumes the complete power_rules request, validating before adapting.
AdaptedCase adapt_case(std::string_view request);
} // namespace chipcae::screen_source::v1
