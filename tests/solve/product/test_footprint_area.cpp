#include "footprint_area.hpp"

#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
constexpr double kAreaGate = 1e-14;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

void close(double got, double expected, const char* message) {
    require(std::isfinite(got) && std::abs(got - expected) <= kAreaGate, message);
}
} // namespace

int main() {
    try {
        using Point = std::array<double, 2>;
        const std::vector<Point> unit_square{{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        const std::vector<Point> unit_square_cw{{0, 0}, {0, 1}, {1, 1}, {1, 0}};
        const std::vector<Point> right_triangle{{0, 0}, {1, 0}, {0, 1}};
        close(chipcae::solve::product::footprint_area(std::span<const Point>{unit_square}),
              1.0,
              "unit square area is 1");
        close(chipcae::solve::product::footprint_area(std::span<const Point>{unit_square_cw}),
              1.0,
              "clockwise unit square area is 1");
        close(chipcae::solve::product::footprint_area(std::span<const Point>{right_triangle}),
              0.5,
              "right triangle area is 1/2");
        // A square of side h has regularity eta = 1, matching Hex27.
        close(chipcae::solve::product::regularity_eta(1.0, 1.0),
              1.0,
              "unit square regularity eta is 1");
        close(chipcae::solve::product::regularity_eta(0.5, 1.0),
              0.5,
              "right triangle inscribed in the unit box has eta = 1/2");
        std::cout << "solve_product_footprint_area: ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL footprint_area: " << error.what() << '\n';
        return 1;
    }
}
