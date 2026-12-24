#include "detail.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <set>
#include <tuple>

namespace chipcae::mesh::screen_axes::v1::detail {
namespace {
using Failure = std::optional<Error>;
using LayerIndex = std::map<std::string_view, std::size_t>;

bool aligned(double x, double pitch) {
    return std::isfinite(x) && std::fpclassify(std::fmod(x, pitch)) == FP_ZERO;
}

bool inside(const Rect& r, const Rect& parent, double pitch) {
    return parent[0] <= r[0] && r[0] < r[2] && r[2] <= parent[2] && parent[1] <= r[1] &&
           r[1] < r[3] && r[3] <= parent[3] &&
           std::ranges::all_of(r, [pitch](double x) { return aligned(x, pitch); });
}

Failure materials(const MeshInput& in, Stack& stack) {
    bool required = !in.blocks.empty();
    for (std::size_t i = 0; i < in.materials.size(); ++i) {
        const auto& m = in.materials[i];
        const auto path = "/materials/" + std::to_string(i);
        if (m.id.empty() || !stack.materials.emplace(m.id, MaterialRef{m}).second)
            return invalid(path + "/material_id", "material", m.id);
        const bool tensor = !m.kind.empty();
        if (tensor && m.kind != "scalar" && m.kind != "diag3")
            return Error{"UNSUPPORTED", path + "/tensor/kind", "material", m.id};
        required |= tensor;
        const auto values = path + (tensor ? "/tensor/values_W_mK" : "/k_W_mK");
        if (m.values.size() != (m.kind == "diag3" ? 3u : 1u))
            return invalid(values, "material", m.id);
        for (std::size_t n = 0; n < m.values.size(); ++n)
            if (!std::isfinite(m.values[n]) || m.values[n] <= 0)
                return invalid(
                    tensor ? values + "/" + std::to_string(n) : values, "material", m.id);
    }

    // The input adapter owns JSON/schema and dependency verification. Keep
    // the original bytes here, including whitespace and dependency order.
    if (in.material_evidence) {
        const std::string_view raw = *in.material_evidence;
        const auto first = raw.find_first_not_of(" \t\n\r");
        const auto last = raw.find_last_not_of(" \t\n\r");
        if (first == raw.npos || raw[first] != '{' || raw[last] != '}' ||
            raw.find_first_not_of(" \t\n\r", first + 1) == last)
            return invalid("/material_evidence");
    } else if (required) {
        return invalid("/material_evidence");
    }
    return {};
}

Failure dies(const MeshInput& in, const Rect& domain, const LayerIndex& layers, Stack& stack) {
    std::set<std::string_view> ids, spots;
    for (std::size_t i = 0; i < in.dies.size(); ++i) {
        const auto& d = in.dies[i];
        const auto path = "/dies/" + std::to_string(i);
        if (d.id.empty() || !ids.insert(d.id).second)
            return invalid(path + "/die_id", "die", d.id);
        auto layer = layers.find(d.layer_id);
        if (layer == layers.end())
            return invalid(path + "/layer_id", "die", d.id);
        if (!stack.materials.contains(d.material_id))
            return invalid(path + "/material_id", "die", d.id);
        if (!inside(d.rect_um, domain, 80))
            return invalid(path + "/rect_um", "die", d.id);
        if (!std::isfinite(d.power_W) || d.power_W < 0)
            return invalid(path + "/power_W", "die", d.id);
        if (d.spots.size() > 24 - spots.size())
            return invalid(path + "/spots", "die", d.id);
        for (std::size_t n = 0; n < d.spots.size(); ++n) {
            const auto& s = d.spots[n];
            const auto base = path + "/spots/" + std::to_string(n);
            if (s.id.empty() || !spots.insert(s.id).second)
                return invalid(base + "/spot_id", "spot", s.id);
            if (!inside(s.rect_um, d.rect_um, 1))
                return invalid(base + "/rect_um", "spot", s.id);
            if (!std::isfinite(s.power_W) || s.power_W <= 0)
                return invalid(base + "/power_W", "spot", s.id);
        }
        stack.layers[layer->second].sources.push_back({d.rect_um, d.material_id, -1, &d.id, i});
    }
    return {};
}

Failure blocks(const MeshInput& in, const Rect& domain, const LayerIndex& layers, Stack& stack) {
    Id previous = 0;
    for (std::size_t i = 0; i < in.blocks.size(); ++i) {
        const auto& b = in.blocks[i];
        const auto path = "/material_blocks/" + std::to_string(i);
        const auto* id = std::get_if<Id>(&b.id);
        if (!id || *id <= 0 || *id > 9007199254740991LL)
            return invalid(path + "/block_id", "block");
        const auto name = std::to_string(*id);
        if (*id <= previous)
            return invalid(path + "/block_id", "block", name);
        previous = *id;
        auto layer = layers.find(b.layer_id);
        if (layer == layers.end())
            return invalid(path + "/layer_id", "block", name);
        if (!stack.materials.contains(b.material_id))
            return invalid(path + "/material_id", "block", name);
        if (!inside(b.rect_um, domain, 1))
            return invalid(path + "/rect_um", "block", name);
        stack.layers[layer->second].sources.push_back({b.rect_um, b.material_id, *id, nullptr, i});
    }
    return {};
}

Error overlap(const Source& a, const Source& b) {
    // Report the block in a mixed pair, otherwise the later input record.
    const bool mixed = (a.die_id == nullptr) != (b.die_id == nullptr);
    const auto& bad = (mixed ? !a.die_id : a.index > b.index) ? a : b;
    if (bad.die_id)
        return invalid("/dies/" + std::to_string(bad.index) + "/rect_um", "die", *bad.die_id);
    return invalid("/material_blocks/" + std::to_string(bad.index) + "/rect_um",
                   "block",
                   std::to_string(bad.source_id));
}

Failure check_overlap(Slice& slice) {
    for (std::size_t i = 0; i < slice.sources.size(); ++i) {
        const auto& r = slice.sources[i].rect;
        slice.events.push_back({r[1], true, i});
        slice.events.push_back({r[3], false, i});
    }
    // Half-open intervals: expire at the upper edge before inserting starts.
    std::ranges::sort(slice.events, [](const Event& a, const Event& b) {
        return std::tie(a.y, a.start, a.source) < std::tie(b.y, b.start, b.source);
    });
    std::map<double, const Source*> active;
    for (auto e : slice.events) {
        const auto& s = slice.sources[e.source];
        const auto x = s.rect[0];
        if (!e.start) {
            active.erase(x);
            continue;
        }
        // The active intervals are disjoint until the first conflict.
        const auto right = active.lower_bound(x);
        if (right != active.end() && right->first < s.rect[2])
            return overlap(s, *right->second);
        if (right != active.begin() && std::prev(right)->second->rect[2] > x)
            return overlap(s, *std::prev(right)->second);
        active.emplace_hint(right, x, &s);
    }
    return {};
}
} // namespace

Result<Stack> validate(const MeshInput& in) {
    if (in.resolution_mode != "global_structured")
        return Error{"UNSUPPORTED", "/selection_constraints/resolution_mode", "case", ""};
    for (std::size_t i = 0; i < 2; ++i) {
        const double side = in.footprint_um[i];
        if (!aligned(side, 80) || side < 160 || side > 1600)
            return invalid("/footprint_um/" + std::to_string(i));
    }
    if (in.layers.size() < 2 || in.layers.size() > 10)
        return invalid("/layers");
    if (in.dies.empty() || in.dies.size() > 16)
        return invalid("/dies");
    if (in.materials.empty())
        return invalid("/materials");
    Stack stack;
    if (auto error = materials(in, stack))
        return *error;

    LayerIndex layers;
    double height = 0;
    for (std::size_t i = 0; i < in.layers.size(); ++i) {
        const auto& layer = in.layers[i];
        const auto path = "/layers/" + std::to_string(i);
        if (layer.id.empty() || !layers.emplace(layer.id, i).second)
            return invalid(path + "/layer_id", "layer", layer.id);
        if (!stack.materials.contains(layer.material_id))
            return invalid(path + "/material_id", "layer", layer.id);
        const double t = layer.thickness_um;
        if (!aligned(t, 40) || t < 40 || t > 80)
            return invalid(path + "/thickness_um", "layer", layer.id);
        height += t;
        stack.layers.push_back({metres(height), {}, {}});
    }
    const Rect domain{0, 0, in.footprint_um[0], in.footprint_um[1]};
    if (auto error = blocks(in, domain, layers, stack))
        return *error;
    if (auto error = dies(in, domain, layers, stack))
        return *error;
    for (auto& slice : stack.layers)
        if (auto error = check_overlap(slice))
            return *error;
    return stack;
}
} // namespace chipcae::mesh::screen_axes::v1::detail
