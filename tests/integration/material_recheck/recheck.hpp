#pragma once
#include <chipcae/geometry/ecad/screen_layers/v1.hpp>
#include <chipcae/mesh/background/trace_mapping.hpp>
#include <chipcae/solvers/struct_thermal/thermal.hpp>
#include <jsoncons/json.hpp>
#include <limits>
#include <optional>
#include <utility>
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
// Auxiliary TEST cache only: bypasses production validation on a hit.
// Its counter is not a production counter and proves no product reuse.
// The synthetic marker identifies a fixture, not supplier authenticity or product evidence.
// A source-edit session owns a fixed snapshot of all other inputs. A new
// model/version/physics/context requires a new session. Only successful sealed
// results are reusable; returning by value keeps callers from editing the seal.
class SourceSession {
public:
    explicit SourceSession(Request request) : request_(std::move(request)) {}
    J run(const std::string& source);
    std::size_t service_calls() const { return service_calls_; }

private:
    Request request_;
    std::optional<J> sealed_;
    std::string sealed_source_;
    std::size_t service_calls_ = 0;
};
J produce(const Request&, bool recovery);
std::string digest(const J&);
} // namespace material_recheck

#include <chipcae/material/screen_diag3/v1.hpp>
namespace material_recheck {
Request fixture_request(const std::filesystem::path&);
std::size_t fixture_cells(const Request&, bool projection);
J model_input(const Request&);
chipcae::material::screen_diag3::v1::RecheckServices services_for(const Request&);
} // namespace material_recheck
