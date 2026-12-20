#pragma once
#include "fixture.hpp"

#include <fstream>
#include <iomanip>
#include <limits>
#include <stdexcept>

namespace fixture {
constexpr double um(double value) {
    return value * 1.e-6;
}

// Only the two internal x subdivisions come from the seed. The remaining
// coordinates must come from the footprint, layers, blocks and dies.
inline AxisSeed coverage_seed() {
    return {{0, um(80), um(240), um(320)}, {0, um(240)}, {0, um(80)}};
}

// Compare visible data from the two separately linked programs, including
// region and side identities whose spelling/numbering is local to the leaf.
inline void write_plan(const MeshPlan& p, const char* path) {
    std::ofstream out(path);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out << std::hexfloat;
    for (const auto* values : {&p.axes.x_m, &p.axes.y_m, &p.axes.z_m}) {
        for (double x : *values)
            out << x << ' ';
        out << '\n';
    }
    for (const auto& r : p.regions)
        out << r.id << ' ' << r.layer_id << ' ' << r.material_id << ' ' << r.material_side << ' '
            << r.die_id.value_or("-") << '\n';
    for (const auto& t : p.tensors)
        out << t.material_id << ' ' << static_cast<int>(t.kind) << ' ' << t.diag[0] << ' '
            << t.diag[1] << ' ' << t.diag[2] << '\n';
    for (std::size_t b = 0; b < p.block_id.size(); ++b) {
        out << p.block_id[b] << ' ' << p.block_source_id.at(b) << ' ' << p.block_region.at(b) << ' '
            << p.block_tensor.at(b);
        for (auto index : p.block_bounds.at(b))
            out << ' ' << index;
        out << '\n';
    }
    out.close();
}
} // namespace fixture
