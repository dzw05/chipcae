#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <vector>

// Test-owned inputs. No unmerged solver headers or public API dependencies.
namespace acceptance {
using Id = std::size_t;
using XYZ = std::array<double, 3>;
using Rect = std::array<double, 4>;

struct Part {
    Id elem_gid, subcell, cv_id, region;
    XYZ lo_m, hi_m;
};
struct Region {
    Id id;
    std::optional<std::string> die;
    std::string layer, material, side;
    std::vector<Id> parts;
    XYZ lo_m, hi_m;
};
struct Spot {
    std::string id;
    Rect rect_um;
    double power_W;
};
struct Source {
    std::string die;
    double input_W;
    std::vector<Spot> active;
};
struct Field {
    std::string method = "cc_struct_tpfa/1", temperature_kind = "absolute_K";
    double ambient_C = 35;
    std::array<Id, 3> shape{};
    std::vector<double> x_m, y_m, z_m, temperature, volume_m3, source_W;
    std::vector<XYZ> centroid_m;
    std::vector<Id> region, part_off, part;
    std::vector<Part> parts;
    std::vector<Region> bindings;
    std::vector<Source> sources;
};
struct Prototype {
    std::string layout = "ijk";
    Field arrays; // temperature holds rise, all CV columns in prototype order
    std::optional<double> reference_K;
};
struct Key {
    std::string result, die, frame;
    XYZ xyz_um;
    std::string side, read_method = "cv-cell/1";
};
struct Request {
    Key key;
    std::string origin;
};
struct Saved {
    Key key;
    Id cv;
    std::vector<Id> parts;
    double temperature_C, rise_ambient_K;
};
struct Error {
    std::string code, field, reason;
};
struct Normalized {
    std::optional<Field> field;
    Error error;
};
struct Diagnostic {
    double old_point_delta_K, peak_delta_K;
    bool temperature_risk, position_risk;
    Id additional_solves;
    std::string status;
};

// Temporary linkage seam for this test target only. Replace with calls to the
// leaf's v1 operations when available. Empty results exercise the assertions.
inline Normalized normalize(const Prototype&) {
    return {};
}
inline std::optional<Error> validate(const Field&) {
    return {};
}
inline void summarize_dies(const Field&, Id, std::span<const Request>, std::ostream& out) {
    out << R"({"dies":[],"probes":[]})";
}
inline void
lookup_saved_points(std::span<const Saved>, std::span<const Request>, std::ostream& out) {
    out << R"({"probes":[]})";
}
inline std::optional<Diagnostic> diagnose_supplied_snapshots(const Field&, const Field&) {
    return {};
}
inline std::optional<bool> refinement_temperature_risk(double) {
    return {};
}
} // namespace acceptance
