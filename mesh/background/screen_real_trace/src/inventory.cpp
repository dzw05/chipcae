#include <chipcae/geometry/ecad/ipc2581.hpp>
#include <cmath>
#include <iomanip>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2)
        return 2;
    auto imported = chipcae::geometry::ecad::read_ipc2581(argv[1]);
    if (!imported) {
        std::cerr << imported.error << '\n';
        return 1;
    }
    const auto& model = imported.model;
    std::cout << std::setprecision(20);
    // Reader polygons have already been unioned. Signed rings subtract holes.
    for (const auto& layer : model.layers) {
        long double twice_area = 0;
        for (const auto& polygon : layer.polygons) {
            const auto& points = polygon.points;
            for (std::size_t i = 0; i < points.size(); ++i) {
                const auto& a = points[i];
                const auto& b = points[(i + 1) % points.size()];
                twice_area +=
                    static_cast<long double>(a[0]) * b[1] - static_cast<long double>(b[0]) * a[1];
            }
        }
        std::cout << "LAYER " << std::quoted(layer.name) << " copper=" << layer.copper
                  << " area_m2=" << std::abs(twice_area) / 2 * model.dbu_m * model.dbu_m
                  << " polygons=" << layer.polygons.size() << '\n';
    }
    for (const auto& entry : model.report.unsupported)
        std::cout << "UNSUPPORTED " << entry.line << ' ' << std::quoted(entry.element) << ' '
                  << std::quoted(entry.context) << '\n';
}
