#pragma once
#include <array>
#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <vector>
namespace chipcae::solvers::struct_thermal::screen_audit::v1 {
struct Error {
    std::string stage, reason;
    explicit operator bool() const { return !reason.empty(); }
};
struct Face {
    std::size_t axis, j, i, k, lo;
    std::ptrdiff_t hi;
    unsigned side;
};
// Series conductance for positive finite half-cell conductances.
double series_conductance(double a, double b);
struct Recovery {
    double xf, out_lo_W, out_hi_W;
    long double exact_xf = 0, exact_lo = 0, exact_hi = 0;
};
struct Boundary {
    double diag, rhs, xf, out_W;
    long double exact_xf = 0, exact_out = 0;
};
enum class Gate { residual, cell, global, side };
Error checked_shape(std::array<std::size_t, 3>, std::size_t&);
Error permute(std::array<std::size_t, 3>,
              std::span<const double>,
              bool prototype_to_contract,
              std::span<double>);
Error enumerate(std::array<std::size_t, 3>, const std::function<Error(const Face&)>&);
Recovery recover_internal(double g1, double g2, double x1, double x2);
Boundary recover_boundary(
    unsigned side, double g, double hA, double x, double reference, double bottom, double ambient);
bool compare(Gate, double);
struct Edge {
    std::size_t lo, hi;
    double G;
};
struct BoundaryTerm {
    std::size_t cv;
    double diag, rhs;
};
struct ProductionAuditViewV1 {
    std::span<const double> rhs, x;
    std::span<const Edge> edges;
    std::span<const BoundaryTerm> boundary;
    bool boundary_first = false;
    int native_exit = 0;
};
struct Replay {
    std::vector<double> residual;
    bool zero_rhs = false, pass = false;
    double relative = 0;
};
Error replay(const ProductionAuditViewV1&, Replay&);
Error write_f8(const std::string& path, std::span<const double>, std::size_t chunk);
struct Halfcell {
    double g1, g2, G, difference;
};
Halfcell check_halfcell(double area, double d1, double d2, double k1, double k2, double production);
struct Balance {
    std::array<bool, 4> side_pass;
    double global, external_minus_injected, cell_sum, internal_jump_sum;
    std::size_t argmax;
};
Balance balance(std::span<const double, 6> sides,
                std::span<const double> source,
                double rated,
                std::span<const double> cells,
                std::span<const double> jumps);
struct GridInputV1 {
    std::array<std::vector<double>, 3> axes;
    std::vector<double> rhs, x, source, volume;
    std::vector<std::size_t> block_id, tensor, region, tensor_kind;
    std::vector<std::array<std::size_t, 6>> bounds;
    std::vector<std::array<double, 3>> conductivity;
    std::vector<std::size_t> cv_dof, boundary_cv, boundary_side;
};
// Structural validation alone does not certify production provenance or eligibility.
Error validate(const GridInputV1&);
struct SourceMoments {
    std::array<double, 3> geometry, load;
};
SourceMoments source_moments(double watts,
                             std::array<double, 3> overlap_centroid,
                             std::array<double, 3> cv_centroid);
struct ExactValue {
    std::string hex, f8_hex;
    std::size_t width;
};
Error exact_roundtrip(const std::string&, std::size_t width, ExactValue&);
// Reject malformed publication locks. Success only permits external signature verification.
Error validate_publication_lock(const std::string& lock_json, const std::string& method);
Error probe_hdf5(const std::string&);
Error canonical_digest(const std::string& type, const std::string& metadata, std::string& digest);
} // namespace chipcae::solvers::struct_thermal::screen_audit::v1
