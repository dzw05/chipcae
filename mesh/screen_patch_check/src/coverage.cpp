#include "check.hpp"

#include <algorithm>
#include <set>
namespace chipcae::mesh::screen_patch_check::v1 {
namespace {
bool contains(const Box& parent, const Box& child) {
    for (int d = 0; d < 3; ++d)
        if (parent[d] > child[d] || parent[d + 3] < child[d + 3])
            return false;
    return true;
}
bool intersects(const Box& a, const Box& b) {
    for (int d = 0; d < 3; ++d)
        if (a[d] >= b[d + 3] || a[d + 3] <= b[d])
            return false;
    return true;
}
} // namespace
void coverage(const InputV1& v, Check& check) {
    std::array<std::set<Index>, 3> cuts;
    std::array<Index, 3> step{};
    auto add = [&](const Box& box, const std::string& id) {
        check.row(id, array(v.domain), array(box), contains(v.domain, box), "outside domain");
        for (int d = 0; d < 3; ++d)
            for (int end : {d, d + 3})
                cuts[d].insert(std::clamp(box[end], v.domain[d], v.domain[d + 3]));
    };
    const auto count = v.shape[0] * v.shape[1] * v.shape[2];
    require(static_cast<std::uint64_t>(count) <= v.cells.max_size(), "shape overflow");
    // Do not allocate an axis from an untrusted shape when cells are absent.
    if (count > static_cast<Index>(v.cells.size()) + 1) {
        check.row("original count", count, v.cells.size(), false, "insufficient cells");
        return;
    }
    for (int d = 0; d < 3; ++d) {
        step[d] = (v.domain[d + 3] - v.domain[d]) / v.shape[d];
        for (Index i = 0; i <= v.shape[d]; ++i)
            cuts[d].insert(v.domain[d] + i * step[d]);
    }
    Index previous = -1;
    for (const auto& b : v.blocks) {
        add(b.box, "block/" + std::to_string(b.source));
        if (b.source <= previous)
            check.row("block order", previous, b.source, false, "duplicate or unordered block");
        previous = b.source;
    }
    for (std::size_t i = 0; i < v.patches.size(); ++i) {
        auto& p = v.patches[i];
        add(p, "patch/" + std::to_string(i));
        for (std::size_t j = 0; j < i; ++j)
            if (intersects(p, v.patches[j]))
                check.row("patch overlap", j, i, false, "duplicate or overlapping patches");
    }
    for (std::size_t i = 0; i < v.cells.size(); ++i) {
        const auto& c = v.cells[i];
        add(c.region.box, "cell/" + std::to_string(c.id));
        if (v.patches.empty()) {
            const auto& ref = v.document.at("reference");
            if (ref.contains("temperatures") && i < ref.at("temperatures").size()) {
                auto original = number(ref.at("temperatures")[i]);
                check.row("preserved/" + std::to_string(i),
                          original,
                          c.temperature,
                          bits(original, c.temperature),
                          "empty patch changed cell value",
                          "K");
            }
            check.row("order/" + std::to_string(i),
                      i,
                      Json::array({c.id, c.original}),
                      c.id == static_cast<Index>(i) && c.original == c.id,
                      "empty patch changed order");
        }
    }
    if (v.patches.empty())
        check.row("cell count",
                  count,
                  v.cells.size(),
                  count == static_cast<Index>(v.cells.size()),
                  "empty patch changed size");
    // Sweep one (x,y) column at a time. Endpoints, never physical extents, drive iteration.
    std::array<std::vector<Index>, 3> edges;
    for (int d = 0; d < 3; ++d)
        edges[d].assign(cuts[d].begin(), cuts[d].end());
    for (std::size_t i = 1; i < edges[0].size(); ++i)
        for (std::size_t j = 1; j < edges[1].size(); ++j) {
            Box tile{edges[0][i - 1],
                     edges[1][j - 1],
                     v.domain[2],
                     edges[0][i],
                     edges[1][j],
                     v.domain[5]};
            std::vector<const Cell*> cells;
            std::vector<const Block*> blocks;
            for (auto& c : v.cells)
                if (intersects(tile, c.region.box))
                    cells.push_back(&c);
            for (auto& b : v.blocks)
                if (intersects(tile, b.box))
                    blocks.push_back(&b);
            for (std::size_t k = 1; k < edges[2].size(); ++k) {
                tile[2] = edges[2][k - 1];
                tile[5] = edges[2][k];
                std::array<Index, 3> ijk{};
                Box original{};
                for (int d = 0; d < 3; ++d) {
                    ijk[d] = (tile[d] - v.domain[d]) / step[d];
                    original[d] = v.domain[d] + ijk[d] * step[d];
                    original[d + 3] = original[d] + step[d];
                }
                auto index = (ijk[1] * v.shape[0] + ijk[0]) * v.shape[2] + ijk[2];
                const Block* owner = nullptr;
                std::size_t nb = 0, nc = 0;
                for (auto b : blocks)
                    if (contains(b->box, tile)) {
                        owner = b;
                        ++nb;
                    }
                Json links = Json::array();
                bool ok = nb == 1;
                for (auto c : cells)
                    if (contains(c->region.box, tile)) {
                        ++nc;
                        auto& r = c->region;
                        links.push_back(
                            Json::array({c->id, c->original, r.source, r.layer, r.material}));
                        ok = ok && c->original == index && owner->source == r.source &&
                             owner->layer == r.layer && owner->material == r.material &&
                             contains(original, r.box);
                        bool selected = false;
                        for (const auto& p : v.patches)
                            if (intersects(original, p)) {
                                selected = true;
                                if (intersects(r.box, p))
                                    ok = ok && contains(p, r.box) && r.box != original;
                            }
                        if (!selected)
                            ok = ok && r.box == original;
                    }
                Json info = Json::array({array(tile),
                                         index,
                                         owner ? Json(owner->source) : Json(nullptr),
                                         std::move(links)});
                check.row("tile/" + std::to_string(i) + "/" + std::to_string(j) + "/" +
                              std::to_string(k),
                          Json::array({1, 1}),
                          Json::array({nb, nc}),
                          ok && nc == 1,
                          "coverage or ownership",
                          "count",
                          std::move(info));
            }
        }
}
} // namespace chipcae::mesh::screen_patch_check::v1
