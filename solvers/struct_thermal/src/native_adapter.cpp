#include "native_boundary.hpp"

namespace chipcae::solvers::struct_thermal::detail {
mesh::Expected<Result> solve_native(const Problem& input, const Options& o, const BoundarySet& b) {
    Problem p = input;
    p.bottom_K = b.reference;
    // Explicit faces carry all physical data; legacy scalars remain valid placeholders.
    p.ambient_K = b.reference;
    p.h = 1;
    p.boundaries.clear();
    for (const auto& face : b.face)
        p.boundaries.push_back({face.kind == 0   ? BoundaryKind::adiabatic
                                : face.kind == 1 ? BoundaryKind::fixed
                                                 : BoundaryKind::convective,
                                face.temperature,
                                face.h});
    if (b.surface_load) {
        const auto ny = p.y.size() - 1, nz = p.z.size() - 1;
        if (b.surface_load->size() != p.material.size())
            return mesh::Error{"surface_source", "native load size mismatch"};
        for (std::size_t c = 0; c < b.surface_load->size(); ++c) {
            const double watts = (*b.surface_load)[c];
            if (watts == 0)
                continue;
            const auto i = c / (ny * nz), j = c / nz % ny, k = c % nz;
            p.sources.push_back(
                {{p.x[i], p.y[j], p.z[k]}, {p.x[i + 1], p.y[j + 1], p.z[k + 1]}, watts});
        }
    }
    return solve(p, o);
}
} // namespace chipcae::solvers::struct_thermal::detail
