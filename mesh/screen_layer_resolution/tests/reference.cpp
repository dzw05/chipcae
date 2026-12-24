#include "reference.hpp"

namespace reference {
api::Input pair(double lower_dx, double upper_dx, double upper_dy) {
    api::Input p;
    p.layers = {{"lower", "m", .5, lower_dx, 1}, {"upper", "m", .5, upper_dx, upper_dy}};
    return p;
}
Fixture balanced() {
    Fixture f;
    f.mesh.input = pair();
    f.mesh.input.materials = {{"m", {1, 1, 2}}};
    f.mesh.layers = {{"lower", "m", 1, 1, 0, {0, 1}, {0, 1}, 0, .5},
                     {"upper", "m", 2, 2, 1, {0, .5, 1}, {0, .5, 1}, .5, 1}};
    f.mesh.cells = 5;
    // Hand-derived five-cell steady field: T = 300 + z, k_z=2.
    f.solution.temperature_K = {300.25, 300.75, 300.75, 300.75, 300.75};
    f.solution.lateral_face_K.resize(5);
    for (std::size_t c = 0; c < 5; ++c)
        f.solution.lateral_face_K[c].fill(f.solution.temperature_K[c]);
    f.thermal.ambient_K = 302;
    f.thermal.top_h = 2;
    f.thermal.source_W = {0, 0, 0, 0, 0};
    f.interfaces.by_parent = {{0, 1, 2, 3}, {0}, {1}, {2}, {3}};
    for (std::size_t n = 0; n < 4; ++n) {
        const double x = n % 2 == 0 ? 0 : .5;
        const double y = n < 2 ? 0 : .5;
        f.interfaces.faces.push_back({0,
                                      0,
                                      n + 1,
                                      0,
                                      n + 1,
                                      {x, y, x + .5, y + .5},
                                      .25,
                                      {x + .25, y + .25, .5},
                                      {0, 0, 1}});
        f.solution.powers.push_back({n, 300.5, 2, 2, -.5, .5});
    }
    return f;
}
double layered_rise(std::size_t layer, bool thin) {
    const std::array<double, 4> h{thin ? 1e-9 : .02, .18, .45, .35};
    constexpr std::array<double, 4> k{.4, 1.2, 40, .25};
    double resistance = 1.0 / 3.0;
    double below = 0;
    for (std::size_t l = 0; l < 4; ++l) {
        resistance += h[l] / k[l];
        if (l < layer)
            below += h[l] / k[l];
    }
    return 6 * (below + h[layer] / (2 * k[layer])) / resistance;
}
// Eccentric manufactured source. T=300+z+x^2(1-x)y(1-y)z(2-z).
// -Laplacian(T) is prescribed independently of candidate output.
double local_temperature(double x, double y, double z) {
    return 300 + z + x * x * (1 - x) * y * (1 - y) * z * (2 - z);
}
std::array<double, 3> local_flux(double x, double y, double z) {
    return {-(2 * x - 3 * x * x) * y * (1 - y) * z * (2 - z),
            -x * x * (1 - x) * (1 - 2 * y) * z * (2 - z),
            -1 - x * x * (1 - x) * y * (1 - y) * (2 - 2 * z)};
}
double local_source(double x, double y, double z) {
    return -(2 - 6 * x) * y * (1 - y) * z * (2 - z) + 2 * x * x * (1 - x) * z * (2 - z) +
           2 * x * x * (1 - x) * y * (1 - y);
}
} // namespace reference
