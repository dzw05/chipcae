#pragma once

#include "chipcae/schema/stack.hpp"

#include <array>
#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <vector>

// Module-private, uninstalled k=2 interfaces. References:
// Beirao da Veiga, Brezzi, Marini, SIAM J. Numer. Anal. 51 (2013) 794-812,
// doi:10.1137/120874746 (elasticity consistency and stabilization).
// Ahmad, Alsaedi, Brezzi, Marini, Russo, Comput. Math. Appl. 66 (2013) 376-391,
// doi:10.1016/j.camwa.2013.05.015 (enhanced/equivalent projectors).
// Beirao da Veiga, Dassi, Russo, Comput. Math. Appl. 74 (2017) 1110-1122,
// doi:10.1016/j.camwa.2017.03.021 (three-dimensional high-order spaces).
// Gain, Talischi, Paulino, CMAME 282 (2014) 132-160,
// doi:10.1016/j.cma.2014.05.005 is k=1 background, not a k=2 accuracy gate.
namespace chipcae::fem::detail {
using chipcae::mesh::Expected;
using K2Point = std::array<double, 3>;
using K2Field = std::function<K2Point(const K2Point&)>;

struct K2Matrix {
    std::size_t rows = 0, cols = 0;
    std::vector<double> values;
    K2Matrix() = default;
    K2Matrix(std::size_t r, std::size_t c) : rows(r), cols(c), values(r * c, 0.0) {}
    double& operator()(std::size_t r, std::size_t c) { return values[r * cols + c]; }
    double operator()(std::size_t r, std::size_t c) const { return values[r * cols + c]; }
};

struct PrismK2Input {
    std::vector<std::array<double, 2>>
        vertices; // Simple CCW footprint, metres (nonconvex allowed).
    double z0 = 0.0, z1 = 0.0;
    double young = 0.0, poisson = 0.0; // Isotropic, constant per cell, SI units.
    // Passive test-first interface stub: row-major engineering C in
    // (xx,yy,zz,yz,xz,xy) order; alpha3 is active only when C is supplied.
    std::optional<std::array<double, 36>> C{};
    std::array<double, 3> alpha3{};
};
struct K2QuadraturePoint {
    K2Point point;
    double weight;
};
struct K2Face {
    std::vector<K2Point> corners;  // Outward CCW.
    std::vector<std::size_t> dofs; // Vertices, edge midpoints, normalized face mean.
    K2Point normal{};
    double area = 0.0;
    std::vector<K2QuadraturePoint> quadrature;
    // Integrates polynomial data against the trace. On enhanced polygon faces these are
    // values of the enhanced L2 projection, not point values of virtual shapes.
    K2Matrix integration_values;
};
struct Q2MomentTrace {
    // Hex tensor order i+3*j, i,j=0,1,2; VEM order four CCW corners,
    // four corresponding edge midpoints, area mean. Includes all Q2 modes.
    K2Matrix nodal_to_moments, moments_to_nodal;
    std::array<K2Point, 9> nodes{};
    double area = 0.0;
};
Expected<Q2MomentTrace> q2_moment_trace(const std::array<K2Point, 4>& corners);

struct PrismK2Element {
    std::size_t boundary_dofs = 0; // Scalar count; vectors use 3*i+component.
    K2Point center{};
    double scale = 0.0, volume = 0.0;
    std::vector<K2Point> dof_points; // Means have representative locations only.
    std::vector<K2Face> faces;       // Bottom, top, then footprint edges in input order.
    std::vector<K2QuadraturePoint> quadrature;
    // Scalar basis [1,X,Y,Z,X^2,XY,XZ,Y^2,YZ,Z^2], X=(x-center)/scale.
    K2Matrix polynomial_dofs, displacement_projection;
    // Physical derivatives, each in [1,X,Y,Z].
    std::array<K2Matrix, 3> gradient_projection;
    K2Matrix stiffness, condensed_stiffness;
    K2Matrix cell_from_boundary; // ui = cell_from_boundary*ub + inverse_cell*fi.
    K2Matrix inverse_cell;
};
Expected<PrismK2Element> prism_element_k2(const PrismK2Input& cell);
Expected<std::vector<double>> prism_k2_body_load(const PrismK2Element& element,
                                                 const K2Field& body);
Expected<std::vector<double>>
prism_k2_face_load(const PrismK2Element& element, std::size_t face, const K2Field& traction);
Expected<std::vector<double>> prism_k2_condense_load(const PrismK2Element& element,
                                                     std::span<const double> full_load);
Expected<std::array<double, 3>> prism_k2_recover_mean(const PrismK2Element& element,
                                                      std::span<const double> boundary,
                                                      std::span<const double> full_load);
} // namespace chipcae::fem::detail
