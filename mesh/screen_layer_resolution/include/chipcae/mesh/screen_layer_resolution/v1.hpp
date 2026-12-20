#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

namespace chipcae::mesh::screen_layer_resolution::v1 {
struct Error {
    std::string path, reason;
};
template <class T>
using Expected = std::variant<T, Error>;
struct Material {
    std::string id;
    std::array<double, 3> k;
};
struct LayerInput {
    std::string id, material;
    double thickness, dx, dy;
};
struct Input {
    double width{1}, height{1};
    std::vector<Material> materials{{"m", {1, 1, 1}}};
    std::vector<LayerInput> layers;
    std::string contact{"none"};
};
struct LayerGrid {
    std::string id, material;
    std::size_t nx{}, ny{}, offset{};
    std::vector<double> x_edges, y_edges;
    double z_lo{}, z_hi{};
};
struct Mesh {
    Input input;
    std::vector<LayerGrid> layers;
    std::size_t cells{};
};
struct Subface {
    std::size_t layer{}, lower{}, upper{}, lower_parent{}, upper_parent{};
    std::array<double, 4> rect{}; // xmin, ymin, xmax, ymax, metres
    double area{};
    std::array<double, 3> center{};
    std::array<double, 3> normal{}; // lower to upper
};
struct Interfaces {
    std::vector<Subface> faces;
    std::vector<std::vector<std::size_t>> by_parent;
};
struct ThermalInput {
    double bottom_K{300}, ambient_K{306}, top_h{3};
    std::vector<double> source_W;
    std::vector<double> dirichlet_K; // optional manufactured boundary values, six per cell
};
// Absolute temperature plus a separately retained small increment. Differences
// are evaluated before rounding to an absolute kelvin value (thin-layer fluxes).
struct Temperature {
    double base{}, increment{};
    Temperature() = default;
    Temperature(double value) : base(value) {}
    Temperature(double reference, double rise) : base(reference), increment(rise) {}
    operator double() const { return base + increment; }
    Temperature& operator+=(double value) {
        increment += value;
        return *this;
    }
    friend double operator-(Temperature a, Temperature b) {
        return (a.base - b.base) + (a.increment - b.increment);
    }
    template <class T>
        requires std::is_arithmetic_v<T>
    friend double operator-(Temperature a, T b) {
        return (a.base - static_cast<double>(b)) + a.increment;
    }
};
struct FacePower {
    std::size_t subface{};
    Temperature face_K{};
    double g_lower{}, g_upper{}, lower_W{}, upper_W{};
};
struct Solution {
    std::vector<Temperature> temperature_K;
    std::vector<FacePower> powers;
    // Recovered lateral boundary face temperatures, xmin/xmax/ymin/ymax per cell.
    // Required for independent adiabatic power integration (unused on interior faces).
    std::vector<std::array<Temperature, 4>> lateral_face_K;
};
enum class Gate { jump_W, cell_W, global_W, adiabatic_W, layered_K };
struct Evidence {
    std::string check, object, status, source, reason;
    double value{}, reference{}, absolute_difference{}, relative_difference{};
};
struct Audit {
    bool synthetic_ok{}, eligible{}, dispatch_allowed{};
    std::vector<double> cell_W, coarse_W;
    std::array<double, 6> side_W{};
    double global_W{}, max_jump_W{};
    std::vector<Evidence> items;
};
Expected<Mesh> build_layers(const Input&);
Expected<std::size_t> local_index(const LayerGrid&, std::size_t i, std::size_t j);
Expected<std::size_t> adapt_index(
    std::size_t i, std::size_t j, std::size_t k, std::size_t nx, std::size_t ny, std::size_t nz);
Expected<Interfaces> build_interfaces(const Mesh&);
Expected<Solution> solve_candidate(const Mesh&, const Interfaces&, const ThermalInput&);
Expected<Audit> audit(const Mesh&, const Interfaces&, const ThermalInput&, const Solution&);
bool accepts(Gate, double);
Expected<std::vector<double>> f8_roundtrip(std::span<const double>);
Expected<Audit> authorize(std::span<const Evidence> method_lock);
} // namespace chipcae::mesh::screen_layer_resolution::v1
