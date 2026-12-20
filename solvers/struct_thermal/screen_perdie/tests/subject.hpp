#pragma once

#include <chipcae/solvers/struct_thermal/screen_perdie/perdie_v1.hpp>
#include <stdexcept>

namespace acceptance {
namespace api = chipcae::solvers::struct_thermal::screen_perdie::v1;
using namespace api;
using Region = RegionBindingV1;
using Field = FieldV1;
struct Prototype {
    std::string layout;
    Field arrays;
    std::optional<double> reference_K;
};
inline Normalized normalize(const Prototype& p) {
    return api::normalize({p.layout, p.arrays.view(), p.reference_K});
}
inline Failure validate(const Field& f) {
    return api::validate(f.view());
}
inline void checked(Failure error) {
    if (error)
        throw std::runtime_error(error->code + " " + error->field + " " + error->reason);
}
inline void
summarize_dies(const Field& f, Id chunk, std::span<const Request> r, std::ostream& out) {
    checked(api::summarize_dies(f.view(), r, out, {chunk}));
}
inline auto diagnose_supplied_snapshots(const Field& a, const Field& b) {
    return api::diagnose_supplied_snapshots(a.view(), b.view(), "D1").diagnostic;
}
} // namespace acceptance
