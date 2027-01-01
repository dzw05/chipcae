#pragma once

#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gap {
namespace st = chipcae::solvers::struct_thermal;
using Index = std::array<int, 3>;
using Pair = std::array<int, 2>;
using Ring = std::vector<Pair>;

struct Layer {
    int thickness;
    std::vector<Ring> polygons;
};
struct Fixture {
    std::string raw;
    double dbu, cu, base, cold, hot, h;
    Index extent, coarse, extraction;
    std::array<Index, 3> reference;
    Pair sections, branch;
    std::vector<Layer> layers;
    int normal;
    // Bounds of the open slit, or {0,0} for the intact and z controls.
    Pair gap{};
    int shift = 0; // downward shift of the upper layer's diagonal in DBU
};
struct Grid {
    std::array<std::vector<int>, 3> faces; // DBU
    Index shape() const;
    std::size_t size() const;
    std::size_t id(Index p) const;
    st::Field metres(int axis, double dbu) const;
};
struct Field {
    Grid grid;
    std::vector<st::Material> materials;
    std::vector<std::uint32_t> ids;
    std::vector<std::uint8_t> direction;
};

struct Diagnostics {
    double copper = 0, staircase = 0, max_vertical = 0;
    unsigned interface_bits = 0;
    bool channel = false;
    std::string extraction_gap = "n/a";
    std::size_t extraction_cells = 0, local_solves = 0, direction_count = 0;
    double local_max_residual = 0;
    std::string raw_sha256, signature, layout, projection, material, warning;
};
struct Measurement {
    double surface = 0, bottom = 0, top = 0, branch = 0, transverse = 0, absolute = 0;
    double global = 0, max_cell = 0, mismatch = 0, residual = 0;
    std::array<double, 2> sections{};
    int iterations = 0;
};

Grid make_grid(const Fixture&, Index pitch, bool fit_gap = false);
Field map_baseline(const Fixture&, Diagnostics&);
Field extract_materials(const Fixture&,
                        std::string_view method,
                        std::string_view resolution,
                        Diagnostics&);
Measurement solve_case(const Fixture&, const Field&, int normal, bool local);
std::array<double, 2> measure_sections(const Fixture&,
                                       const Grid&,
                                       const st::Field& rise,
                                       const std::array<long double, 2>& face_integrals);

struct Reference {
    std::optional<double> initial, mid;
    double fine;
};
struct Ranking {
    std::string_view reference_order, method_order, reversal, conclusion;
};
Ranking
compare_revisions(Reference before, Reference after, double method_before, double method_after);
} // namespace gap
