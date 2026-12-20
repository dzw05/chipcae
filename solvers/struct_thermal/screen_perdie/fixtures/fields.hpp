#pragma once

#include "../tests/subject.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

namespace acceptance {
struct Index {
    Id i, j, k, p, c;
};
#include "vectors.inc"

inline std::vector<double> metres(std::vector<double> um) {
    for (double& x : um)
        x *= 1e-6;
    return um;
}

// Small field-level vectors use micrometres. Part rows are independent of CV
// order. Powers below are actual injection, supplied separately from the input.
inline Field grid(std::vector<double> x,
                  std::vector<double> y = {0, 1},
                  std::vector<double> z = {0, 1},
                  bool prototype = false) {
    Field f;
    f.ambient_C = ambient;
    f.x_m = metres(x);
    f.y_m = metres(y);
    f.z_m = metres(z);
    f.shape = {x.size() - 1, y.size() - 1, z.size() - 1};
    const auto [nx, ny, nz] = f.shape;
    const auto n = nx * ny * nz;
    f.temperature.assign(n, 310);
    f.source_W.assign(n, 1.0 / static_cast<double>(n));
    f.volume_m3.resize(n);
    f.centroid_m.resize(n);
    f.region.assign(n, 7);
    f.part_off.resize(n + 1);
    std::iota(f.part_off.begin(), f.part_off.end(), Id{0});
    f.part.resize(n);
    f.parts.reserve(n);
    f.bindings = {{7,
                   "D1",
                   "L1",
                   "M3",
                   "Si-A",
                   {},
                   {f.x_m.front(), f.y_m.front(), f.z_m.front()},
                   {f.x_m.back(), f.y_m.back(), f.z_m.back()}}};
    f.bindings[0].parts.reserve(n);
    f.sources = {{"D1", 1, {}}};
    for (Id i = 0; i < nx; ++i) {
        for (Id j = 0; j < ny; ++j) {
            for (Id k = 0; k < nz; ++k) {
                const Id e = f.parts.size();
                const Id c = prototype ? e : (j * nx + i) * nz + k;
                XYZ lo{f.x_m[i], f.y_m[j], f.z_m[k]};
                XYZ hi{f.x_m[i + 1], f.y_m[j + 1], f.z_m[k + 1]};
                f.parts.push_back({100 + e, 0, c, 7, lo, hi});
                f.part[c] = e;
                f.bindings[0].parts.push_back(e);
                f.volume_m3[c] = 1;
                for (Id d = 0; d < 3; ++d) {
                    f.centroid_m[c][d] = std::midpoint(lo[d], hi[d]);
                    f.volume_m3[c] *= hi[d] - lo[d];
                }
            }
        }
    }
    return f;
}

inline void bind_parts(Field& f, std::vector<Region> regions) {
    f.bindings = std::move(regions);
    for (const auto& r : f.bindings) {
        for (Id e : r.parts) {
            f.parts.at(e).region = r.id;
            f.region.at(f.parts[e].cv_id) = r.id;
        }
    }
}

inline Prototype nonsquare() {
    auto f = grid({0, 80, 160}, {0, 40, 120, 200}, {0, 10, 20, 40, 80}, true);
    f.temperature_kind = "rise";
    bind_parts(f,
               {{7,
                 "D1",
                 "L1",
                 "M3",
                 "Si-A",
                 {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11},
                 f.parts[0].lo_m,
                 f.parts[11].hi_m},
                {8,
                 "D2",
                 "L1",
                 "M3",
                 "Si-B",
                 {12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23},
                 f.parts[12].lo_m,
                 f.parts[23].hi_m}});
    f.sources = {{"D1", 78, {}}, {"D2", 222, {}}};
    std::iota(f.temperature.begin(), f.temperature.end(), 0.25);
    std::iota(f.source_W.begin(), f.source_W.end(), 1.0);
    return {"ijk", std::move(f), 308.15};
}

inline Field weighted() {
    auto f = grid({0, 1, 4});
    f.temperature = {300, 320};
    f.source_W = {1, 0};
    f.sources[0].active = {{"S1", {0, 0, 1, 1}, 1}};
    return f;
}

// Extend the supplied pair with dies above D1 and below D2. The
// non-die cap is hotter than any die and shares a material with D2.
inline Field ownership() {
    auto f = grid({0, 160, 320}, {0, 160}, {0, 40, 80, 120});
    bind_parts(f,
               {{1, std::nullopt, "L1", "M1", "base", {0}, f.parts[0].lo_m, f.parts[0].hi_m},
                {2, "片", "L1", "M3", "Si-D", {3}, f.parts[3].lo_m, f.parts[3].hi_m},
                {3, "D2", "L2", "M3", "Si-B", {4}, f.parts[4].lo_m, f.parts[4].hi_m},
                {7, "D1", "L2", "M3", "Si-A", {1}, f.parts[1].lo_m, f.parts[1].hi_m},
                {11, "d1", "L3", "M3", "Si-C", {2}, f.parts[2].lo_m, f.parts[2].hi_m},
                {12, std::nullopt, "L3", "M3", "cap", {5}, f.parts[5].lo_m, f.parts[5].hi_m}});
    f.sources = {
        {"片", 0.01, {}}, {"d1", 0.02, {}}, {"D2", neighbor_W, {}}, {"D1", input_W, {original}}};
    f.temperature = {335, 333.15, 317, 345, 319, 370};
    // One ULP from nominal, to catch copying input_W into integrated_power_W.
    f.source_W = {0, std::nextafter(0.08, 1.0), 0.02, 0.01, 0, 0};
    return f;
}

inline Field ties() {
    auto f = grid({0, 1, 2}, {0, 1, 2});
    // CV 2 sorts before CV 1 by x. CV 0 is only one ULP cooler.
    f.temperature = {std::nextafter(320.0, 0.0), 320, 320, 300};
    return f;
}

inline Field face() {
    auto f = grid({0, 1, 2});
    f.temperature = {307, 318};
    // Smallest support key belongs to CV 1. Both touch x=1 um.
    std::swap(f.parts[0], f.parts[1]);
    std::swap(f.parts[0].elem_gid, f.parts[1].elem_gid);
    f.part = {1, 0};
    return f;
}

inline Field multipart() {
    auto f = grid({0, 1, 2, 3});
    f.method = "fvm_hmm_face/1";
    // CV 0 owns parts 0 and 2. Its centroid is in the gap (CV 1).
    f.parts[2].cv_id = 0;
    f.centroid_m = {f.centroid_m[1], f.centroid_m[1]};
    f.volume_m3 = {2e-18, 1e-18};
    f.temperature = {320, 300};
    f.source_W = {0.75, 0.25};
    f.region = {7, 7};
    f.part_off = {0, 2, 3};
    f.part = {0, 2, 1};
    return f;
}

inline Field million() {
    std::vector<double> axis(101);
    std::iota(axis.begin(), axis.end(), 0.0);
    auto f = grid(axis, axis, axis);
    std::fill(f.temperature.begin(), f.temperature.end(), 315);
    return f;
}
} // namespace acceptance
