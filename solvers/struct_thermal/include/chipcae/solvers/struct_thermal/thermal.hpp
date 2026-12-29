#pragma once

#include "chipcae/schema/stack.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iosfwd>
#include <span>
#include <string_view>
#include <vector>

namespace chipcae::solvers::struct_thermal {
inline constexpr std::string_view method = "cc_struct_tpfa/1";
inline constexpr std::size_t default_max_cells = 2500000;
using Triple = std::array<double, 3>;
using Field = std::vector<double>;
enum class Tensor { scalar, diag3, inplane2_kz };
struct Material {
    Tensor tensor;
    Triple k; // scalar uses k[0]; diag3 uses (kx,ky,kz), W/(m K).
};
struct Source {
    Triple lo, hi; // m, axis aligned, wholly inside the domain
    double watts;
};
enum class BoundaryKind { undeclared, adiabatic, fixed, convective };
struct Boundary {
    BoundaryKind kind = BoundaryKind::undeclared;
    double temperature_K = 0, h = 0;
};
struct SurfaceSource {
    Triple lo, hi; // lo.z == hi.z, grid face; rectangle in xy, meters
    double watts;
};
struct Problem {
    Field x, y, z; // strictly increasing face coordinates in m
    std::vector<Material> materials;
    // CV == DOF == (i*ny+j)*nz+k. Indices into materials start at zero.
    std::vector<std::uint32_t> material;
    std::vector<Source> sources; // input order, overlaps add
    double bottom_K = 300, ambient_K = 300, h = 20;
    std::vector<std::uint8_t> direction; // optional mapping flags, same order as material
    // Empty selects the legacy bottom-fixed/top-convective adapter. Otherwise exactly
    // six declarations in -x,+x,-y,+y,-z,+z order are mandatory.
    std::vector<Boundary> boundaries{};
    std::vector<SurfaceSource> surface_sources{};
};

// Read trace::Mapping fields without depending on ECAD. No reordering or
// deduplication. Callers should surface Mapping::direction_warning() to users.
mesh::Expected<Problem> mapped_problem(Tensor kind,
                                       const Field& x,
                                       const Field& y,
                                       const Field& z,
                                       std::span<const Triple> materials,
                                       std::span<const std::uint32_t> material,
                                       std::span<const std::uint8_t> direction,
                                       std::size_t direction_count,
                                       std::size_t max_cells = default_max_cells);

// JSON array of {name,lo:[x,y,z],hi:[x,y,z],material_id}. Cell-center
// coverage, half-open boxes; later boxes win. Unique names; transactional errors.
mesh::Expected<Problem> assembly_problem(const Problem&, std::string_view json);
// CSV includes axis order, cv_id, physical centers, absolute Kelvin and side receipts.
void write_audit_json(std::ostream&, const Problem&, const struct Result&);
void write_field(std::ostream&, const Problem&, const struct Result&);

struct Load {
    double volume = 0, watts = 0;
    Triple geometry_Wm{}, discrete_Wm{};
};
struct Intersection {
    std::size_t source, cell;
    Triple centroid;
    Load load;
};
struct Face {
    std::size_t cell, axis;             // interior keyed by lower cell and positive axis
    int side;                           // 0 interior, 1..6 exterior (-x,+x,-y,+y,-z,+z)
    double rise, out_W, neighbor_out_W; // outward from each incident cell
};
class HaloExchange;
class GlobalReduction;
enum class Operator { stencil, sparse, matrix_free };
struct Options {
    int max_iterations = 120;
    std::array<int, 3> blocks{1, 1, 1};   // x,y partitions. Keep each z line intact.
    HaloExchange* halo = nullptr;         // borrowed, null selects in-process copies
    GlobalReduction* reduction = nullptr; // null selects ordered local sums
    // Optional streaming sinks. Discard partial records if the solve fails.
    std::function<void(const Intersection&)> intersection;
    std::function<void(const Face&)> face;
    Operator op = Operator::stencil;
    std::size_t max_cells = default_max_cells;
    bool measure_products = false; // fence and time each outer CG direction product
};
struct Stencil {
    Field gx, gy, gz; // positive faces, including top Robin in gz
    Field bottom;     // i*ny+j
};
struct Balance {
    Field cell_W; // outward minus injected
    std::array<double, 6> side_W{};
    double input_W = 0, injected_W = 0, external_W = 0, global_W = 0;
    double max_cell_W = 0, max_jump_W = 0, max_robin_error_W = 0;
    std::size_t worst_cell = 0;
};
struct Result {
    Stencil op;
    Field rise, rhs, source_W;
    double reference_K = 0;
    // One per source: Problem::sources in input order, then one per surface source in
    // input order (index sources.size() + m). Overlapping, non-identical surface
    // rectangles add like overlapping volume sources; identical ones are rejected.
    std::vector<Load> loads;
    Balance balance;
    int iterations = 0;
    std::size_t levels = 0;
    double true_relative_residual = 0;
    std::size_t operator_bytes = 0; // fine operator data, excludes vectors and GMG
    double median_apply_s = 0;      // zero if not measured or no CG steps
};

// Caller owns the Kokkos runtime. Temperatures are rises above bottom_K.
// Stream order is source then CV, and CV then axis for faces.
mesh::Expected<Result> solve(const Problem&, const Options& = {});
} // namespace chipcae::solvers::struct_thermal
