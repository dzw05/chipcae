#pragma once
#include "chipcae/adapt/cutcell/loop.hpp"
#include "common.hpp"

#include <numbers>

namespace package_study {
using namespace chipcae::adapt;
using namespace chipcae::adapt::cutcell;
struct Fixture {
    Geometry geometry;
    Background background;
    HeatProblem heat;
    MechanicsProblem mechanics;
    LoopOptions options;
    Fixture() {
        geometry.domain = {{-.005, -.005, 0}, {.005, .005, .0012}};
        const double angle = 17 * std::numbers::pi / 180;
        const Vec3 u{std::cos(angle), std::sin(angle), 0}, v{-std::sin(angle), std::cos(angle), 0};
        geometry.regions = {{2,
                             {{u, .003},
                              {-u, .003},
                              {v, .003},
                              {-v, .003},
                              {{0, 0, -1}, -.0006},
                              {{0, 0, 1}, .001}}},
                            {1, {{{0, 0, 1}, .0006}}},
                            {3, {}}};
        const std::array<std::vector<double>, 3> seed{
            {{-.005, -.0025, 0, .0025, .005}, {-.005, -.0025, 0, .0025, .005}, {0, .0006, .0012}}};
        auto bg = Background::create(geometry.domain, seed, 1000000, {.0006});
        test::require(bool(bg), bg.error.c_str());
        background = std::move(*bg.value);
        const Materials materials{
            {1, {5, 20e9, .3, 17e-6}}, {2, {150, 130e9, .28, 2.6e-6}}, {3, {.8, 20e9, .3, 10e-6}}};
        heat.materials = materials;
        heat.dirichlet = [](std::size_t, const Vec3& x, std::size_t) -> std::optional<double> {
            if (std::abs(x[2]) < 1e-14)
                return 293.15;
            return std::nullopt;
        };
        heat.source = [](const Vec3&, int m) { return m == 2 ? 1e8 : 0.; };
        mechanics.materials = materials;
        auto initial = build_mesh(background, geometry);
        test::require(bool(initial), initial.error.c_str());
        mechanics.dirichlet = rigid_constraints(*initial.value);
        options.maximum_levels = 17;
        options.reference_temperature = 293.15;
        options.traction_restriction = TractionRestriction{{}, u, v, .003, .003, .0006, .001, 2};
        options.characteristic = {1.44, .8, .01, 0., 14.4e-6, 20e9, .0001456};
        options.tolerances = {.01, .02, .05};
        for (auto& p : options.gci_policy)
            p = {2., .5, 1e-10, 16.};
    }
};
} // namespace package_study
