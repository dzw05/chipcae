#pragma once
#include <jsoncons/json.hpp>
namespace chipcae::mesh::screen_layer_check {
// Private offline protocol, independent of production method/capability versions.
using ObjectV1 = jsoncons::json;
struct ResultV1 {
    ObjectV1 actual;
    bool rejected = false;
    std::string diagnostic;
};
ResultV1 validate(const ObjectV1&);
ResultV1 check_interfaces(const ObjectV1&);
ResultV1 compare(const ObjectV1&);
ResultV1 execute(const ObjectV1&);
ObjectV1 report(const std::string&, const ResultV1&);
} // namespace chipcae::mesh::screen_layer_check

#include <array>
#include <span>
#include <vector>
namespace chipcae::mesh::screen_layer_check {
struct BlockV1 {
    std::int64_t input_source_id;
    std::size_t region, tensor;
    std::array<std::size_t, 3> begin, end;
};
struct BoundaryV1 {
    std::string kind;
    double temperature_K, h_W_m2K, diagonal_W_K, rhs_W;
};
struct StructuredViewV1 {
    std::array<std::span<const double>, 3> axes;
    std::span<const std::size_t> cv_dof, dof_cv, input_block_ids;
    std::span<const BlockV1> blocks;
    std::span<const std::array<double, 3>> tensor_diag;
    std::array<std::span<const double>, 3> conductance;
    std::span<const BoundaryV1> boundary;
    std::span<const double> rise_K, source_W;
    double reference_K;
};
struct LayerCandidateV1 {
    const ObjectV1& object;
}; // layer-local cells; never a StructuredViewV1
struct SampleSetV1 {
    const ObjectV1& object;
};
ResultV1 validate(const StructuredViewV1&);
ResultV1 check_interfaces(const StructuredViewV1&);
inline ResultV1 check_interfaces(const LayerCandidateV1& v) {
    return check_interfaces(v.object);
}
inline ResultV1 compare(const SampleSetV1& v) {
    return compare(v.object);
}
// Reject duplicate keys before decoding, including escaped spellings of the same key.
ObjectV1 parse_request(const std::string&);
} // namespace chipcae::mesh::screen_layer_check
