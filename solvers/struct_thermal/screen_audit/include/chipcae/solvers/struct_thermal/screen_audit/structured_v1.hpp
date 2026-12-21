#pragma once
#include "v1.hpp"

#include <cstdint>
#include <memory>
namespace chipcae::solvers::struct_thermal::screen_audit::v1 {
struct BlockV1 {
    std::int64_t id, region, tensor, source_id;
    std::array<std::size_t, 6> bounds;
};
struct TensorV1 {
    unsigned char kind;
    std::array<double, 3> k;
};
struct StructuredBoundaryV1 {
    std::size_t cv;
    unsigned char side;
    double diag, rhs;
};
struct PrototypeAdapterV1 {
    std::string producer_commit, grid_order;
    std::array<std::size_t, 3> shape;
    std::array<std::span<const double>, 3> G;
    std::span<const double> bottom_G, rhs, x, source;
    double reference_K, ambient_K;
};
struct AdaptedPrototypeV1 {
    std::array<std::vector<double>, 3> G;
    std::vector<double> rhs, x, source;
    std::vector<StructuredBoundaryV1> boundary;
    double reference_K = 0;
    bool eligible = false;
    std::vector<std::string> missing;
};
Error adapt_prototype(const PrototypeAdapterV1&, AdaptedPrototypeV1&);
struct RawArrayViewV1 {
    std::string path, dtype;
    std::span<const std::size_t> shape;
    std::span<const std::byte> little_endian_bytes;
};
struct StructuredProductionViewV1 {
    std::array<std::span<const double>, 3> axes, G;
    std::span<const BlockV1> blocks;
    std::span<const TensorV1> tensors;
    std::span<const StructuredBoundaryV1> boundary;
    std::span<const double> rhs, x, source;
    double reference_K, bottom_K, ambient_K, h, rated_W;
    // Explicit row operation order; permutation of {-x,+x,-y,+y,-z,+z}.
    std::array<unsigned char, 6> directions;
    std::string order_json, mg_json, binding_json;
    int native_exit = 0;
    std::span<const RawArrayViewV1> raw_arrays{};
    // Original production CV volumes, in cv_id (jik) order; required, finite and positive.
    std::span<const double> volume_m3{};
};
struct FaceEvidenceV1 {
    Face face;
    double area, g1, g2, production_G, independent_G, G_difference;
    double temperature_K, out_lo_W, out_hi_W, boundary_diag_difference, boundary_rhs_difference;
    std::array<double, 3> centroid, normal;
    long double exact_temperature = 0, exact_lo = 0, exact_hi = 0;
};
struct StructuredResultV1 {
    std::vector<double> cell_balance, residual;
    std::array<double, 6> side_W{};
    double global_W = 0, external_minus_injected_W = 0, cell_sum_W = 0, internal_jump_sum_W = 0;
    double residual_relative = 0;
    std::size_t argmax_cv = 0;
    bool zero_rhs = false, numerical_comparators_pass = false, eligible = false;
    std::string status = "UNVERIFIED", owner = "Zhiwei",
                reason = "independent method lock signatures unavailable";
};
Error validate(const StructuredProductionViewV1&);
Error validate_metadata(const StructuredProductionViewV1&);
Error replay_and_recover(const StructuredProductionViewV1&,
                         StructuredResultV1&,
                         const std::function<Error(const FaceEvidenceV1&)>&);
// Callback errors propagate immediately; no face table is retained.
struct LogicalArrayV1 {
    std::string path, dtype;
    std::vector<std::size_t> shape;
    std::string sha256;
};
class AuditSinkV1 {
public:
    virtual ~AuditSinkV1() = default;
    virtual Error
    begin(const std::string&, const std::string& dtype, std::span<const std::size_t> shape) = 0;
    virtual Error
    write(const std::string&, std::size_t element_offset, std::span<const std::byte>) = 0;
    virtual Error text(const std::string&, const std::string&) = 0;
    virtual Error finish(std::vector<LogicalArrayV1>&) = 0;
};
// Exclusive file creation. Failed partial files are retained for diagnostics.
std::unique_ptr<AuditSinkV1> make_hdf5_sink(const std::string&, std::size_t chunk_elements, Error&);
Error write_audit(const StructuredProductionViewV1&,
                  AuditSinkV1&,
                  StructuredResultV1&,
                  std::vector<LogicalArrayV1>&);
Error digest_bytes(std::span<const std::byte>, std::string&);
struct SourceBoxV1 {
    std::array<double, 3> lo, hi;
    double density_W_m3;
};
struct SourceInjectionV1 {
    std::size_t source, cv;
    double actual_W;
};
struct SourceIntersectionV1 {
    std::size_t source, cv;
    double volume_m3, geometry_W, actual_W;
    std::array<double, 3> centroid, geometry_moment, load_moment;
};
// Supply an explicit injection, including actual_W=0, for every positive overlap.
// Injections must be sorted by (source, cv).
Error source_intersections(std::array<std::span<const double>, 3> axes,
                           std::span<const SourceBoxV1>,
                           std::span<const SourceInjectionV1>,
                           const std::function<Error(const SourceIntersectionV1&)>&);
} // namespace chipcae::solvers::struct_thermal::screen_audit::v1
