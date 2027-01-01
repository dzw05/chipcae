#include "detail.hpp"

#include <chipcae/solvers/struct_thermal/screen_perdie/structured_result_adapter.hpp>
#include <map>

namespace chipcae::solvers::struct_thermal::screen_perdie::v1 {

Normalized normalize_structured_result(StructuredResultViewV1 input) {
    Normalized result;
    auto failure = detail::guarded([&] {
        if (!input.reference_K)
            throw Error{"REFERENCE_MISSING", "/reference_K", "rise needs a reference"};
        if (!std::isfinite(*input.reference_K) || !(*input.reference_K > 0))
            detail::invalid("/reference_K", "invalid reference");
        if (!std::isfinite(input.ambient_K) || !(input.ambient_K > 0))
            detail::invalid("/ambient_K", "invalid absolute ambient");

        const std::array axes{input.x_m, input.y_m, input.z_m};
        std::array<Id, 3> shape{};
        Id n = 1;
        for (Id d = 0; d < axes.size(); ++d) {
            const auto axis = axes[d];
            if (axis.size() < 2)
                detail::invalid("/axes", "at least two faces per axis required");
            shape[d] = axis.size() - 1;
            if (shape[d] > detail::max_json_integer / n)
                detail::invalid("/shape", "overflowing structured lattice");
            n *= shape[d];
            for (Id i = 0; i < axis.size(); ++i)
                if (!std::isfinite(axis[i] * 1e6) || (i && !(axis[i - 1] < axis[i])))
                    detail::invalid("/axes", "non-finite or non-increasing coordinate");
        }
        if (input.rise.size() != n || input.source_W.size() != n || input.cells.size() != n)
            detail::invalid("/cv", "solver and original cell binding sizes differ");
        if (input.regions.empty() || input.regions.size() > n)
            detail::invalid("/regions", "invalid region inventory");

        // Geometry is derived from actual axis faces. The caller must supply
        // explicit immutable region/element identities, one for every CV.
        // Sort only support row indices, never the arrays in solver order.
        std::map<Id, Id> region_index;
        std::vector<RegionBindingV1> regions;
        regions.reserve(input.regions.size());
        for (const auto& r : input.regions) {
            if (!region_index.emplace(r.id, regions.size()).second)
                detail::invalid("/regions", "duplicate region identity");
            regions.push_back({r.id, r.die, r.layer, r.material, r.side, {}, r.lo_m, r.hi_m});
        }
        std::vector<Id> order(n), part_off(n + 1), cv_part(n), cv_region(n);
        std::iota(order.begin(), order.end(), Id{0});
        std::iota(part_off.begin(), part_off.end(), Id{0});
        std::sort(order.begin(), order.end(), [&](Id a, Id b) {
            return input.cells[a].elem_gid < input.cells[b].elem_gid;
        });

        std::vector<Part> parts;
        parts.reserve(n);
        std::vector<XYZ> centroid(n);
        std::vector<double> volume(n);
        const Id ny = shape[1], nz = shape[2];
        for (Id e = 0; e < n; ++e) {
            const Id p = order[e];
            const auto& binding = input.cells[p];
            if (e && input.cells[order[e - 1]].elem_gid == binding.elem_gid)
                detail::invalid("/parts", "duplicate native element identity");
            const auto r = region_index.find(binding.native_region_id);
            if (r == region_index.end())
                detail::invalid("/regions", "cell has no explicit region descriptor");
            Part part{binding.elem_gid, 0, p, binding.native_region_id, {}, {}};
            const std::array<Id, 3> pos{p / nz / ny, p / nz % ny, p % nz};
            double v = 1;
            for (Id d = 0; d < axes.size(); ++d) {
                part.lo_m[d] = axes[d][pos[d]];
                part.hi_m[d] = axes[d][pos[d] + 1];
                v *= part.hi_m[d] - part.lo_m[d];
            }
            if (!std::isfinite(v) || !(v > 0))
                detail::invalid("/cv/volume_m3", "invalid structured cell volume");
            centroid[p] = detail::center(part);
            volume[p] = v;
            cv_part[p] = e;
            cv_region[p] = binding.native_region_id;
            regions[r->second].parts.push_back(e);
            parts.push_back(std::move(part));
        }
        const FieldViewV1 view{"cc_struct_tpfa/1",
                               "rise",
                               input.ambient_K - 273.15,
                               shape,
                               input.x_m,
                               input.y_m,
                               input.z_m,
                               input.rise,
                               volume,
                               centroid,
                               cv_region,
                               part_off,
                               cv_part,
                               parts,
                               regions,
                               {input.source_W, input.sources}};
        result = normalize({"ijk", view, input.reference_K});
    });
    if (failure)
        result.error = std::move(*failure);
    return result;
}

} // namespace chipcae::solvers::struct_thermal::screen_perdie::v1
