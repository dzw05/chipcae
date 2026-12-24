#include "detail.hpp"

#include <algorithm>

namespace chipcae::mesh::screen_axes::v1::detail {
namespace {
// The axis union already includes every endpoint, with the same conversion.
Id plane(std::span<const double> axis, double coordinate) {
    return std::lower_bound(axis.begin(), axis.end(), coordinate) - axis.begin();
}

Id add_region(MeshPlan& p, const Layer& layer, const Source* source) {
    const Id row = static_cast<Id>(p.regions.size());
    const auto& material = source ? source->material : layer.material_id;
    Region r{row, layer.id, material, "region-" + std::to_string(row), std::nullopt};
    if (source && source->die_id)
        r.die_id = *source->die_id;
    p.regions.push_back(std::move(r));
    return row;
}

struct Run {
    Id end, first_strip;
    const Source* source;
};

void build_layer(const Layer& layer, const Slice& slice, Id k0, Id k1, MeshPlan& p) {
    std::map<Id, Run> active;
    std::map<Id, std::size_t> last_background;
    std::optional<Id> background;
    const Id nx = static_cast<Id>(p.shape[0]), ny = static_cast<Id>(p.shape[1]);

    // Every validated foreground rectangle is itself one maximal run over
    // its full height. Only background gaps may split and reconnect.
    auto emit = [&](Id i0, Id i1, Id j0, Id j1, const Source* source) {
        Id region;
        if (source) {
            region = add_region(p, layer, source);
        } else {
            if (i0 == i1)
                return;
            if (auto it = last_background.find(i0); it != last_background.end()) {
                auto& previous = p.block_bounds[it->second];
                if (previous[1] == i1 && previous[3] == j0) {
                    previous[3] = j1;
                    return;
                }
            }
            last_background[i0] = p.block_bounds.size();
            if (!background)
                background = add_region(p, layer, nullptr);
            region = *background;
        }
        p.block_id.push_back(static_cast<Id>(p.block_bounds.size()));
        p.block_source_id.push_back(source ? source->source_id : 0);
        p.block_region.push_back(region);
        p.block_bounds.push_back({i0, i1, j0, j1, k0, k1});
    };

    // Coalesce strips between consecutive events: the active set cannot
    // change at a seed plane or a boundary belonging only to another layer.
    auto event = slice.events.begin();
    Id j = 0;
    while (j < ny) {
        while (event != slice.events.end() && metres(event->y) <= p.axes.y_m[j]) {
            const auto& source = slice.sources[event->source];
            const auto left = plane(p.axes.x_m, metres(source.rect[0]));
            if (event->start)
                active.emplace(left, Run{plane(p.axes.x_m, metres(source.rect[2])), j, &source});
            else
                active.erase(left);
            ++event;
        }
        const Id next = event == slice.events.end() ? ny : plane(p.axes.y_m, metres(event->y));
        Id i = 0;
        for (const auto& [left, run] : active) {
            emit(i, left, j, next, nullptr);
            const auto& rect = run.source->rect;
            if (run.first_strip == j)
                emit(left, run.end, j, plane(p.axes.y_m, metres(rect[3])), run.source);
            i = run.end;
        }
        emit(i, nx, j, next, nullptr);
        j = next;
    }
}

void assign_tensors(Stack& stack, MeshPlan& p) {
    for (const auto& r : p.regions)
        stack.materials.at(r.material_id).row = 0;
    // The map is ordered by UTF-8 bytes; skip every unused material.
    for (auto& [id, ref] : stack.materials) {
        if (ref.row < 0)
            continue;
        const auto& m = ref.material;
        const auto& v = m.values;
        const bool diag = m.kind == "diag3";
        ref.row = static_cast<Id>(p.tensors.size());
        p.tensors.push_back({m.id,
                             static_cast<std::uint8_t>(diag),
                             diag ? Triple{v[0], v[1], v[2]} : Triple{v[0], v[0], v[0]}});
    }
    p.block_tensor.reserve(p.block_id.size());
    for (Id region : p.block_region)
        p.block_tensor.push_back(stack.materials.at(p.regions[region].material_id).row);
}
} // namespace

void build_blocks(const MeshInput& input, Stack& stack, MeshPlan& p) {
    // Emit directly in (k0,j0,i0,k1,j1,i1) order. The first three
    // entries are unique because each lower corner belongs to one block.
    Id k0 = 0;
    for (std::size_t l = 0; l < stack.layers.size(); ++l) {
        const auto& slice = stack.layers[l];
        const Id k1 = plane(p.axes.z_m, slice.top_m);
        build_layer(input.layers[l], slice, k0, k1, p);
        k0 = k1;
    }
    assign_tensors(stack, p);
}
} // namespace chipcae::mesh::screen_axes::v1::detail
