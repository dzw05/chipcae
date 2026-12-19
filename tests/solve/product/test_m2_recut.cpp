#include "../../../apps/chipcae-solve/src/kokkos_session.hpp"
#include "chipcae/adapt/m2_recut.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace chipcae::adapt::private_adapter;
namespace {
constexpr double kVolumeTolerance = 2e-11;
constexpr std::size_t kCellBudget = 512;
void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
} // namespace
int main() {
    try {
        chipcae::solve::detail::KokkosSession kokkos;
        // Oblique prism x+y<=1: exact triangular area 1/2, unlike an axis cut.
        CutModel model;
        model.geometry.planes = {{0, {1, 1, 0}, 1}};
        auto created = Background::create({}, model, kCellBudget);
        require(bool(created), "M2 root recut");
        auto background = std::move(*created.value);
        auto state = background.leaves();
        state.front().temperature = 7;
        state.front().source = 3;
        state.front().material_fraction = .4;
        require(bool(background.set_averages(state)), "state injection");
        double maximum_volume_error = 0;
        for (unsigned level = 0; level < 3; ++level) {
            std::vector<Request> requests{{background.leaves().front().id, Split::Octree}};
            require(bool(background.refine(requests, model)), "M2 balanced recut");
            require(background.balanced(), "2:1 closure");
            double solid = 0, heat = 0;
            for (const auto& leaf : background.leaves()) {
                require(bool(leaf.geometry), "every output leaf retains fresh M2 arrays");
                require(leaf.geometry->background.elem_gid.size() == 1,
                        "one refined parent per cut");
                solid += volume(leaf.box) * leaf.cut_fraction;
                heat += volume(leaf.box) * leaf.temperature;
                require(leaf.geometry->cut.polyhedra.has_value(), "production polyhedron export");
            }
            maximum_volume_error = std::max(maximum_volume_error, std::abs(solid - .5));
            require(std::abs(solid - .5) <= kVolumeTolerance, "analytic oblique cut volume");
            require(std::abs(heat - 7) <= kVolumeTolerance,
                    "whole-background transfer conservation");
        }
        // Concave L outline: exact area 3/4, with a genuine reentrant corner.
        model.outline = chipcae::mesh::Footprint{
            {0, 0, 1, 1}, {{0, 0}, {1, 0}, {1, .5}, {.5, .5}, {.5, 1}, {0, 1}}};
        model.geometry = {};
        auto concave = recut_m2({}, model);
        require(bool(concave), "concave outline M2 recut");
        require(std::abs(concave.value->fraction - .75) <= kVolumeTolerance, "analytic L volume");
        model.geometry.planes = {{0, {NAN, 0, 0}, 1}};
        const auto saved = background.leaves().size();
        require(
            !background.refine(
                std::array<Request, 1>{{{background.leaves().front().id, Split::Octree}}}, model),
            "bad geometry fails");
        require(background.leaves().size() == saved, "failed M2 recut rolls back");
        std::cout << "oblique max volume error=" << maximum_volume_error
                  << " concave volume error=" << std::abs(concave.value->fraction - .75) << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
