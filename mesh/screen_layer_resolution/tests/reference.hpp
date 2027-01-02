#pragma once
#include "chipcae/mesh/screen_layer_resolution/v1.hpp"

#include <array>
namespace reference {
namespace api = chipcae::mesh::screen_layer_resolution::v1;
api::Input pair(double lower_dx = 1, double upper_dx = .5, double upper_dy = .5);
struct Fixture {
    api::Mesh mesh;
    api::Interfaces interfaces;
    api::ThermalInput thermal;
    api::Solution solution;
};
Fixture balanced();
double layered_rise(std::size_t layer, bool thin);
double local_temperature(double x, double y, double z);
std::array<double, 3> local_flux(double x, double y, double z);
double local_source(double x, double y, double z);
} // namespace reference
