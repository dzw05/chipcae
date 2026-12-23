#pragma once
#include <array>
#include <chipcae/geometry/ecad/ipc2581.hpp>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>
namespace chipcae::material::screen_connections {
// Internal synthetic acceptance seam, not a frozen public contract.
struct RectV1 {
    double x0, y0, x1, y1;
};
struct FeatureV1 {
    std::string id;
    std::size_t first = 0, last = 2;
    std::vector<RectV1> copper;
    std::optional<bool> lower_contact = std::nullopt, upper_contact = std::nullopt;
};
struct InputV1 {
    geometry::ecad::EcadModel model;
    // Explicit bounds for the historical rectangular acceptance seam only.
    RectV1 domain{};
    std::vector<FeatureV1> features;
    std::vector<RectV1> projected;
    std::vector<unsigned> block_ids{1};
    unsigned nx = 1, ny = 1;
    double conductivity = 4, length = 2, volume = 0;
    std::string projection_version = "projection/1";
    bool lock = false, signed_checker = false, reference = false, known_violation = false;
};
struct ResultV1 {
    bool accepted = false, eligible = false;
    std::string error, source, mapping, discretization, equivalence, owner, criterion;
    std::vector<std::string> connections;
    // One source per connection, in the same order.
    std::vector<std::string> connection_sources;
    std::vector<double> cell_volumes, through_area, residual_area, added_area;
    std::optional<double> conductance;
    std::size_t duplicate_contributions = 0;
};
ResultV1 assess_v1(const InputV1&);
} // namespace chipcae::material::screen_connections
