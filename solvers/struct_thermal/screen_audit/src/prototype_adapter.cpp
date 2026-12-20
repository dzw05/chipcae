#include "chipcae/solvers/struct_thermal/screen_audit/structured_v1.hpp"

#include <cmath>
namespace chipcae::solvers::struct_thermal::screen_audit::v1 {
Error adapt_prototype(const PrototypeAdapterV1& in, AdaptedPrototypeV1& out) {
    if (in.producer_commit != "32c09f2b7d41744d7aa95f3cb7c1c9607604b196" ||
        in.grid_order != "prototype-ijk/1")
        return {"prototype_adapter", "unsupported explicit producer or grid order"};
    std::size_t count;
    if (auto e = checked_shape(in.shape, count))
        return e;
    if (in.bottom_G.size() != in.shape[0] * in.shape[1] || !std::isfinite(in.reference_K) ||
        !std::isfinite(in.ambient_K))
        return {"prototype_adapter", "bottom array or reference shape"};
    out = AdaptedPrototypeV1{};
    out.reference_K = in.reference_K;
    for (std::size_t a = 0; a < 3; ++a) {
        out.G[a].resize(count);
        if (auto e = permute(in.shape, in.G[a], true, out.G[a]))
            return e;
    }
    const std::array<std::span<const double>, 3> from{in.rhs, in.x, in.source};
    std::array<std::vector<double>*, 3> to{&out.rhs, &out.x, &out.source};
    for (std::size_t a = 0; a < 3; ++a) {
        to[a]->resize(count);
        if (auto e = permute(in.shape, from[a], true, *to[a]))
            return e;
    }
    for (std::size_t c = 0; c < count; ++c) {
        std::array<std::size_t, 3> p{
            c / in.shape[2] % in.shape[0], c / (in.shape[0] * in.shape[2]), c % in.shape[2]};
        for (std::size_t a = 0; a < 3; ++a) {
            if (p[a] == 0) {
                double g = a == 2 ? in.bottom_G[p[0] * in.shape[1] + p[1]] : 0.;
                if (g < 0 || !std::isfinite(g))
                    return {"prototype_adapter", "invalid bottom production conductance"};
                out.boundary.push_back({c, static_cast<unsigned char>(2 * a + 1), g, 0});
            }
            if (p[a] + 1 == in.shape[a]) {
                double g = a == 2 ? out.G[a][c] : 0.;
                if (g < 0 || !std::isfinite(g))
                    return {"prototype_adapter", "invalid top production conductance"};
                out.boundary.push_back({c,
                                        static_cast<unsigned char>(2 * a + 2),
                                        g,
                                        a == 2 ? g * (in.ambient_K - in.reference_K) : 0.});
                out.G[a][c] = 0.;
            }
        }
    }
    // The producer Result has no actual mg/order originals. This adapter cannot
    // create an eligible production view; callers must obtain those independently.
    out.missing = {
        "actual production order: producer Result omits it; owner Zhiwei",
        "actual mg arrays and application order: producer Result omits them; owner Zhiwei"};
    return {};
}
} // namespace chipcae::solvers::struct_thermal::screen_audit::v1
