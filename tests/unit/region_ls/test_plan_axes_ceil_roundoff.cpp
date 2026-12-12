#include "chipcae/mesh/background/tensor_grid.hpp"

#ifdef CHIPCAE_ENABLE_KOKKOS
#include <Kokkos_Core.hpp>
#endif

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
using namespace chipcae::mesh;
using chipcae::Real;

void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}

std::uint64_t bits(Real x) {
    return std::bit_cast<std::uint64_t>(x);
}

GridOptions options() {
    GridOptions o;
    o.nx = o.ny = 2;
    o.levels = o.ranks = 1;
    return o;
}

// Transpose the same two feature intervals to exercise both plan_axes branches.
StackModel fixture(int axis, Real feature, Real top = .010, Real bottom = 0) {
    StackModel s;
    s.outline.box = {0, 0, .004, .004};
    s.outline.box[axis] = bottom;
    s.outline.box[axis + 2] = top;
    Layer layer;
    layer.name = "layer";
    layer.kind = "Explicit";
    layer.material = "solid";
    layer.thickness = .001;
    layer.n_elem_min = 1;
    Inclusion region;
    region.name = "feature";
    region.material = "solid";
    region.footprint.box = s.outline.box;
    region.footprint.box[axis] = feature;
    layer.regions.push_back(region);
    s.layers.push_back(layer);
    return s;
}

HexMeshArrays grid(const StackModel& s, const GridOptions& o = options()) {
    auto result = build_tensor_grid(s, o);
    if (!result)
        throw std::runtime_error(result.error().path + ": " + result.error().reason);
    return std::move(result.value());
}

void counts(const HexMeshArrays& m,
            int axis,
            Real feature,
            std::size_t lower,
            std::size_t upper,
            const GridOptions& o = options()) {
    const auto& v = m.axes[axis];
    const auto it =
        std::find_if(v.begin(), v.end(), [&](Real x) { return bits(x) == bits(feature); });
    require(it != v.end(), "retained feature missing from axis");
    const auto below = static_cast<std::size_t>(it - v.begin());
    const auto above = v.size() - 1 - below;
    std::cout << "segments lower=" << below << " upper=" << above << " entries=" << v.size()
              << '\n';
    const auto minimum = static_cast<std::size_t>(axis == 0 ? o.nx : o.ny);
    require(below >= minimum && above >= minimum, "feature interval below configured minimum");
    const auto other_minimum = static_cast<std::size_t>(axis == 0 ? o.ny : o.nx);
    require(m.axes[1 - axis].size() - 1 >= other_minimum, "other axis below configured minimum");
    require(below == lower,
            "lower cells: expected " + std::to_string(lower) + ", got " + std::to_string(below));
    require(above == upper,
            "upper cells: expected " + std::to_string(upper) + ", got " + std::to_string(above));
    require(v.size() == lower + upper + 1, "wrong axis entry count");
}

void axes_within_one_ulp(const HexMeshArrays& a, const HexMeshArrays& b) {
    for (int axis = 0; axis < 3; ++axis) {
        const auto& x = a.axes[axis];
        const auto& y = b.axes[axis];
        require(x.size() == y.size(),
                "one ULP axes: axis " + std::to_string(axis) + " entry counts differ: " +
                    std::to_string(x.size()) + " versus " + std::to_string(y.size()));
        for (std::size_t i = 0; i < x.size(); ++i)
            require(bits(x[i]) == bits(y[i]) || bits(std::nextafter(x[i], y[i])) == bits(y[i]),
                    "one ULP axes: axis " + std::to_string(axis) + " entry " + std::to_string(i) +
                        " bits differ: " + std::to_string(bits(x[i])) + " versus " +
                        std::to_string(bits(y[i])));
    }
}

void budget_error(const StackModel& s) {
    const auto result = build_tensor_grid(s, options());
    require(!result, "oversized quotient unexpectedly succeeded");
    require(result.error().path == "cell_budget", "wrong error path: " + result.error().path);
    require(result.error().reason == "xy grading refinement exceeds budget; revise feature spacing "
                                     "or nx/ny explicitly",
            "changed budget reason: " + result.error().reason);
}
} // namespace

int main() {
#ifdef CHIPCAE_ENABLE_KOKKOS
    Kokkos::ScopeGuard guard;
#endif
    int failures = 0;
    int cases = 0;
    auto test = [&](const std::string& name, auto body) {
        ++cases;
        try {
            body();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& e) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << e.what() << '\n';
        }
    };
    for (int axis : {0, 1}) {
        const auto prefix = std::string(axis == 0 ? "X " : "Y ");
        const Real p = .004;
        const Real down = std::nextafter(p, Real(0));
        const Real up = std::nextafter(p, std::numeric_limits<Real>::infinity());

        // Catch ceil amplifying the downward one-ULP import perturbation.
        test(prefix + "downward fixture reaches ceil defect", [&] {
            require(bits(p) - bits(down) == 1 && bits(up) - bits(p) == 1,
                    "inputs must differ by exactly one ULP");
            const Real q = (.010 - down) / (down / 2);
            const Real tolerance = 64 * std::numeric_limits<Real>::epsilon() * q;
            require(q > 3 && q - 3 <= tolerance,
                    "fixture must be just above three within tolerance");
            require(static_cast<int>(std::ceil(q)) == 4, "old ceil must request four upper cells");
        });
        for (const auto& [name, feature] :
             {std::pair{"exact", p}, {"one ULP down", down}, {"one ULP up", up}}) {
            test(prefix + name + " counts",
                 [&] { counts(grid(fixture(axis, feature)), axis, feature, 2, 3); });
        }
        // The revised acceptance preserves input coordinates and permits one ULP,
        // while requiring identical axis sizes and feature-interval counts.
        for (const auto& [name, feature] : {std::pair{"one ULP down", down}, {"one ULP up", up}}) {
            test(prefix + name + " axes within one ULP", [&] {
                const auto exact = grid(fixture(axis, p));
                const auto perturbed = grid(fixture(axis, feature));
                axes_within_one_ulp(exact, perturbed);
                counts(exact, axis, p, 2, 3);
                counts(perturbed, axis, feature, 2, 3);
            });
        }
        test(prefix + "real relative excess still rounds up",
             [&] { counts(grid(fixture(axis, p, p + .006 * (1 + 1e-9))), axis, p, 2, 4); });

        // With lower interval [-2,0] and minimum=2, spacing is exactly one.
        // At q~3 the threshold is 96 ULPs; the next representable q is outside.
        const Real inside = 0x1.8000000000060p+1;
        const Real outside = 0x1.8000000000061p+1;
        test(prefix + "binary threshold fixture", [&] {
            const Real epsilon = std::numeric_limits<Real>::epsilon();
            require(bits(outside) - bits(inside) == 1, "threshold inputs must be adjacent doubles");
            require(inside - 3 <= 64 * epsilon * inside, "inside fixture exceeds threshold");
            require(outside - 3 > 64 * epsilon * outside, "outside fixture falls within threshold");
        });
        test(prefix + "inclusive 64 epsilon boundary",
             [&] { counts(grid(fixture(axis, 0, inside, -2)), axis, 0, 2, 3); });
        test(prefix + "immediately outside 64 epsilon boundary",
             [&] { counts(grid(fixture(axis, 0, outside, -2)), axis, 0, 2, 4); });
        test(prefix + "just below integer", [&] {
            counts(grid(fixture(axis, 0, std::nextafter(Real(3), Real(0)), -2)), axis, 0, 2, 3);
        });
        test(prefix + "half integer uses ceil",
             [&] { counts(grid(fixture(axis, 0, 3.5, -2)), axis, 0, 2, 4); });
        test(prefix + "per interval minima with unequal nx ny", [&] {
            auto o = options();
            o.nx = axis == 0 ? 5 : 3;
            o.ny = axis == 1 ? 5 : 3;
            counts(grid(fixture(axis, .5, .75), o), axis, .5, 10, 5, o);
        });
        test(prefix + "finite oversized quotient retains budget error", [&] {
            const Real top = 1000;
            const Real q = (top - p) / (p / 2);
            require(std::isfinite(q) && q > options().cell_budget,
                    "fixture must exceed budget finitely");
            budget_error(fixture(axis, p, top));
        });
        test(prefix + "overflowing quotient retains budget error", [&] {
            const Real top = std::numeric_limits<Real>::max() / 4;
            require(std::isfinite(top) && !std::isfinite((top - p) / (p / 2)),
                    "finite coordinates must overflow the quotient");
            budget_error(fixture(axis, p, top));
        });
    }
    std::cout << cases - failures << '/' << cases << " cases passed; " << failures << " failed\n";
    return failures == 0 ? 0 : 1;
}
