#pragma once
#include <chipcae/geometry/ecad/screen_layers/v1.hpp>
#include <chipcae/mesh/background/trace_mapping.hpp>
#include <chipcae/solvers/struct_thermal/thermal.hpp>
#include <jsoncons/json.hpp>
#include <limits>
namespace material_recheck {
namespace sl = chipcae::geometry::ecad::screen_layers;
namespace tr = chipcae::mesh::trace;
namespace th = chipcae::solvers::struct_thermal;
using J = jsoncons::json;
struct Request {
    chipcae::mesh::StackModel stack;
    chipcae::mesh::Polyset poly;
    std::vector<tr::Column> columns;
    std::map<std::string, double> conductivity;
    tr::Grid grid;
    std::string raw_layout, after_source, after_version;
    chipcae::geometry::ecad::EcadModel model;
    sl::AdaptContextV1 context;
    std::vector<th::Source> sources;
    double bottom_K = std::numeric_limits<double>::quiet_NaN();
    double ambient_K = std::numeric_limits<double>::quiet_NaN();
    double h = std::numeric_limits<double>::quiet_NaN();
};
// Failure publishes no reusable output evidence. Kokkos must be initialized.
J recheck(const Request&);
J produce(const Request&, bool recovery);
std::string digest(const J&);
} // namespace material_recheck

#include <chipcae/material/screen_diag3/v1.hpp>
namespace material_recheck {
Request fixture_request(const std::filesystem::path&);
J model_input(const Request&);
chipcae::material::screen_diag3::v1::RecheckServices services_for(const Request&);
}
