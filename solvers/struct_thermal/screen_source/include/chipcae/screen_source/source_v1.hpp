#pragma once
#include <array>
#include <string>
#include <vector>
namespace chipcae::screen_source::v1 {
struct Source {
    std::string id;
    std::array<double, 6> bounds_m;
    double power_W;
};
struct Result {
    std::vector<double> source_W, q_vol;
    std::vector<std::array<double, 3>> load_moments;
    std::vector<double> integrated_W, support_m3;
    std::array<double, 3> geometric_moment{}, load_moment{};
    std::string error;
};
Result integrate(const std::vector<double>& x,
                 const std::vector<double>& y,
                 const std::vector<double>& z,
                 const std::vector<Source>& sources);
} // namespace chipcae::screen_source::v1
