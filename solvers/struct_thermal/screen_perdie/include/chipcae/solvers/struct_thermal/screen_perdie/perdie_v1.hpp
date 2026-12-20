#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <filesystem>
#include <limits>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace chipcae::solvers::struct_thermal::screen_perdie::v1 {
using Id = std::size_t;
using XYZ = std::array<double, 3>;
using Rect = std::array<double, 4>;

struct Part {
    Id elem_gid, subcell, cv_id, region;
    XYZ lo_m, hi_m;
};
struct RegionBindingV1 {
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
struct SourceViewV1 {
    std::span<const double> source_W; // assembled contributions per CV
    std::span<const Source> sources;  // nominal inputs, including zero-power dies
};

// Arrays remain borrowed for the duration of one synchronous operation.
struct FieldViewV1 {
    std::string_view method, temperature_kind;
    double ambient_C;
    std::array<Id, 3> shape;
    std::span<const double> x_m, y_m, z_m, temperature, volume_m3;
    std::span<const XYZ> centroid_m;
    std::span<const Id> region, part_off, part;
    std::span<const Part> parts;
    std::span<const RegionBindingV1> bindings;
    SourceViewV1 loads;
};
struct FieldV1 {
    std::string method = "cc_struct_tpfa/1", temperature_kind = "absolute_K";
    double ambient_C = std::numeric_limits<double>::quiet_NaN();
    std::array<Id, 3> shape{};
    std::vector<double> x_m, y_m, z_m, temperature, volume_m3, source_W;
    std::vector<XYZ> centroid_m;
    std::vector<Id> region, part_off, part;
    std::vector<Part> parts;
    std::vector<RegionBindingV1> bindings;
    std::vector<Source> sources;

    [[nodiscard]] FieldViewV1 view() const& {
        return {method,
                temperature_kind,
                ambient_C,
                shape,
                x_m,
                y_m,
                z_m,
                temperature,
                volume_m3,
                centroid_m,
                region,
                part_off,
                part,
                parts,
                bindings,
                {source_W, sources}};
    }
    FieldViewV1 view() const&& = delete;
};
struct PrototypeArrayViewV1 {
    std::string_view layout;
    FieldViewV1 arrays; // temperature is rise and CV columns use prototype order
    std::optional<double> reference_K;
};
struct Key {
    std::string result, die, frame;
    XYZ xyz_um;
    std::string side, read_method = "cv-cell/1";
    auto operator<=>(const Key&) const = default;
};
struct Request {
    Key key;
    std::string origin;
};
struct CorrespondenceV1 {
    Key material_key;
    std::string version, target_side;
    XYZ design_xyz_um;
};
struct PointLocation {
    std::string side;
    XYZ xyz_um;
};
struct Saved {
    Key key;
    Id cv;
    std::vector<Id> parts;
    double temperature_C, rise_ambient_K;
    // Material-frame history must retain the actual resolved design point.
    std::optional<PointLocation> resolved = std::nullopt;
};
struct Error {
    std::string code, field, reason;
};
using Failure = std::optional<Error>;
struct Normalized {
    std::optional<FieldV1> field;
    Error error;
};

struct Diagnostic {
    std::optional<double> old_point_delta_K;
    double peak_delta_K;
    bool temperature_risk;
    std::optional<bool> position_risk; // unknown when there is no agreed position rule
    Failure missing;
    Id additional_solves = 0;
    std::string status = "UNVERIFIED";
};
struct Comparison {
    std::optional<Diagnostic> diagnostic;
    Error error;
};
struct OutputOptions {
    Id chunk = 8192;
    std::filesystem::path scratch = ".";
};

[[nodiscard]] Failure validate(FieldViewV1);
[[nodiscard]] Normalized normalize(PrototypeArrayViewV1);

// JSON fragments of the audit receipt. Discard partial output on error.
[[nodiscard]] Failure summarize_dies(FieldViewV1,
                                     std::span<const Request>,
                                     std::ostream&,
                                     OutputOptions = {},
                                     std::span<const CorrespondenceV1> = {});
[[nodiscard]] Failure query_points(FieldViewV1,
                                   std::span<const Request>,
                                   std::ostream&,
                                   std::span<const CorrespondenceV1> = {},
                                   OutputOptions = {});
[[nodiscard]] Failure lookup_saved_points(std::span<const Saved>,
                                          std::span<const Request>,
                                          std::ostream&,
                                          OutputOptions = {});
[[nodiscard]] Comparison
diagnose_supplied_snapshots(FieldViewV1 before, FieldViewV1 after, std::string_view die_id);
[[nodiscard]] std::optional<bool> refinement_temperature_risk(double delta_K);
} // namespace chipcae::solvers::struct_thermal::screen_perdie::v1
