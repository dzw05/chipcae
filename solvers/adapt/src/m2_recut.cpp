#include "chipcae/adapt/m2_recut.hpp"

#include "chipcae/mesh/cut/detail/outline_nonconvex.hpp"
#include "chipcae/mesh/cut/outline_cut.hpp"
#include "chipcae/mesh/cut/region_cut.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace chipcae::adapt::private_adapter {
namespace {
constexpr double kFractionRoundoff = 2e-12;
using BoxKey = std::array<Vec3, 2>;
BoxKey key(const Box& box) {
    return {box.lower, box.upper};
}
Result<CutCell> fail(const std::string& error) {
    return {std::nullopt, error};
}
} // namespace
namespace {
Result<CutCell> recut_impl(const Box& box, const CutModel& model) {
    for (std::size_t a = 0; a < 3; ++a)
        if (!std::isfinite(box.lower[a]) || !std::isfinite(box.upper[a]) ||
            !(box.upper[a] > box.lower[a]))
            return fail("invalid refined background box");
    CutCell result;
    auto& grid = result.background;
    grid.attr_table = model.attributes;
    if (grid.attr_table.entries.empty()) {
        grid.attr_table.entries.push_back({"solid", "", 1, 1});
        grid.attr_table.layers.emplace("solid", 1);
        grid.attr_table.bodies.emplace("solid", 1);
        grid.attr_table.materials.emplace("solid", 1);
        grid.attr_table.references.emplace("layer:solid", std::vector<mesh::Local>{1});
    }
    if (model.attribute < 1 ||
        static_cast<std::size_t>(model.attribute) > grid.attr_table.entries.size())
        return fail("missing refined-parent material attribute");
    // MFEM/M2 Hex8 order, same physical affine map as tensor_grid. Local GID is
    // zero; the owning Background leaf ID is the stable cross-leaf identity.
    constexpr std::array<std::array<unsigned, 3>, 8> corners{
        {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}}};
    for (std::size_t i = 0; i < corners.size(); ++i) {
        for (std::size_t a = 0; a < 3; ++a)
            grid.vertices.push_back(corners[i][a] ? box.upper[a] : box.lower[a]);
        grid.hex.push_back(static_cast<mesh::Local>(i));
        grid.node_gid.push_back(static_cast<Index>(i));
        grid.node_layer.push_back(static_cast<mesh::Local>(corners[i][2]));
        grid.node_column.push_back(static_cast<Index>(i % 4));
    }
    grid.attribute = {model.attribute};
    grid.elem_gid = {0};
    grid.partitioning = {0};
    for (std::size_t a = 0; a < 3; ++a)
        grid.axes[a] = {box.lower[a], box.upper[a]};
    auto geometry = model.geometry;
    if (model.regions) {
        auto extra = mesh::cut::region_cut_planes(*model.regions, grid);
        if (!extra)
            return fail(extra.error().path + ": " + extra.error().reason);
        geometry.planes.insert(
            geometry.planes.end(), extra.value().planes.begin(), extra.value().planes.end());
        geometry.unions.insert(
            geometry.unions.end(), extra.value().unions.begin(), extra.value().unions.end());
    }
    auto options = model.options;
    options.export_polyhedra = true;
    options.keep_void = true;
    if (model.outline) {
        // Public mutable outline builder; keep_void preserves this parent even
        // when empty. Its internal path calls the same production cut builder.
        auto cut =
            mesh::cut::detail::apply_outline_cut_general(grid, *model.outline, options, geometry);
        if (!cut)
            return fail(cut.error().path + ": " + cut.error().reason);
        if (cut.value())
            result.cut = std::move(*cut.value());
        else {
            auto full = mesh::cut::build_cut_layer(std::as_const(grid), geometry, options);
            if (!full)
                return fail(full.error().path + ": " + full.error().reason);
            result.cut = std::move(full.value());
        }
    } else {
        auto cut = mesh::cut::build_cut_layer(std::as_const(grid), geometry, options);
        if (!cut)
            return fail(cut.error().path + ": " + cut.error().reason);
        result.cut = std::move(cut.value());
    }
    result.fraction = 1;
    if (!result.cut.void_elem.empty())
        result.fraction = 0;
    else if (!result.cut.cut_elem.empty()) {
        if (result.cut.cut_elem.size() != 1 || result.cut.sub_off.size() != 2)
            return fail("incompatible M2 refined-parent cut layout");
        result.fraction = 0;
        for (auto i = result.cut.sub_off[0]; i < result.cut.sub_off[1]; ++i)
            result.fraction += result.cut.sub_volfrac.at(static_cast<std::size_t>(i));
    }
    if (!std::isfinite(result.fraction) || result.fraction < -kFractionRoundoff ||
        result.fraction > 1 + kFractionRoundoff)
        return fail("M2 cut returned invalid solid volume");
    result.fraction = std::clamp(result.fraction, 0.0, 1.0);
    return {std::move(result), {}};
}
} // namespace
Result<CutCell> recut_m2(const Box& box, const CutModel& model) {
    try {
        return recut_impl(box, model);
    } catch (const std::exception& error) {
        return fail(std::string("M2 recut failed: ") + error.what());
    }
}
Result<Background> Background::create(Box box, const CutModel& model, std::size_t budget) {
    auto cut = recut_m2(box, model);
    if (!cut)
        return {std::nullopt, cut.error};
    auto geometry = std::make_shared<CutCell>(std::move(*cut.value));
    auto result = create(
        box, [geometry](const Box&) -> Result<double> { return {geometry->fraction, {}}; }, budget);
    if (result)
        result.value->leaves_.front().geometry = std::move(geometry);
    return result;
}
Result<Background> Background::from_tensor_grid(const mesh::HexMeshArrays& input,
                                                const CutModel& model,
                                                std::size_t budget) {
    if (input.elem_gid.empty() || input.elem_gid.size() > budget ||
        input.hex.size() != 8 * input.elem_gid.size() ||
        input.attribute.size() != input.elem_gid.size())
        return {std::nullopt, "invalid or over-budget M2 seed background"};
    std::set<Index> gids;
    Background result;
    result.budget_ = budget;
    const auto selected = model.attribute;
    for (std::size_t e = 0; e < input.elem_gid.size(); ++e) {
        if (!gids.insert(input.elem_gid[e]).second || input.attribute[e] != selected)
            return {std::nullopt, "duplicate M2 seed GID or heterogeneous seed attribute"};
        Box box;
        constexpr std::array<std::array<unsigned, 3>, 8> corners{{{0, 0, 0},
                                                                  {1, 0, 0},
                                                                  {1, 1, 0},
                                                                  {0, 1, 0},
                                                                  {0, 0, 1},
                                                                  {1, 0, 1},
                                                                  {1, 1, 1},
                                                                  {0, 1, 1}}};
        auto vertex = [&](std::size_t i) -> std::optional<Vec3> {
            const auto node = input.hex[8 * e + i];
            if (node < 0 || 3 * static_cast<std::size_t>(node) + 2 >= input.vertices.size())
                return std::nullopt;
            return Vec3{input.vertices[3 * static_cast<std::size_t>(node)],
                        input.vertices[3 * static_cast<std::size_t>(node) + 1],
                        input.vertices[3 * static_cast<std::size_t>(node) + 2]};
        };
        const auto lo = vertex(0), hi = vertex(6);
        if (!lo || !hi)
            return {std::nullopt, "invalid M2 seed connectivity"};
        box.lower = *lo;
        box.upper = *hi;
        for (std::size_t i = 0; i < 8; ++i) {
            const auto p = vertex(i);
            if (!p)
                return {std::nullopt, "invalid M2 seed node"};
            for (std::size_t d = 0; d < 3; ++d)
                if ((*p)[d] != (corners[i][d] ? box.upper[d] : box.lower[d]))
                    return {std::nullopt, "M2 seed requires affine tensor boxes"};
        }
        for (const auto& leaf : result.leaves_) {
            bool overlap = true;
            for (std::size_t d = 0; d < 3; ++d)
                overlap &= box.lower[d] < leaf.box.upper[d] && leaf.box.lower[d] < box.upper[d];
            if (overlap)
                return {std::nullopt, "overlapping M2 seed parents"};
        }
        auto cut = recut_m2(box, model);
        if (!cut)
            return {std::nullopt, cut.error};
        Cell cell;
        cell.id = result.next_id_++;
        cell.box = box;
        cell.cut_fraction = cut.value->fraction;
        cell.geometry = std::make_shared<CutCell>(std::move(*cut.value));
        result.leaves_.push_back(std::move(cell));
    }
    // Directional dimensions must be 2:1 at every closed contact already at
    // seed time; refinement's level closure then preserves that invariant.
    for (std::size_t i = 0; i < result.leaves_.size(); ++i)
        for (std::size_t j = i + 1; j < result.leaves_.size(); ++j) {
            const auto& a = result.leaves_[i].box;
            const auto& b = result.leaves_[j].box;
            bool touch = true;
            for (std::size_t d = 0; d < 3; ++d)
                touch &= a.lower[d] <= b.upper[d] && b.lower[d] <= a.upper[d];
            if (touch)
                for (std::size_t d = 0; d < 3; ++d)
                    if (a.upper[d] - a.lower[d] != b.upper[d] - b.lower[d])
                        return {std::nullopt, "M2 seed parents must share directional sizes"};
        }
    return {std::move(result), {}};
}
Result<bool> Background::refine(std::span<const Request> requests, const CutModel& model) {
    auto candidate = *this;
    std::map<BoxKey, std::shared_ptr<const CutCell>> cuts;
    const auto updated = candidate.refine(requests, [&](const Box& box) -> Result<double> {
        auto cut = recut_m2(box, model);
        if (!cut)
            return {std::nullopt, cut.error};
        auto value = std::make_shared<CutCell>(std::move(*cut.value));
        const auto fraction = value->fraction;
        cuts.emplace(key(box), std::move(value));
        return {fraction, {}};
    });
    if (!updated)
        return updated;
    for (auto& leaf : candidate.leaves_)
        leaf.geometry = cuts.at(key(leaf.box));
    *this = std::move(candidate);
    return {true, {}};
}
} // namespace chipcae::adapt::private_adapter
