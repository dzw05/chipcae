#include <algorithm>
#include <chipcae/mesh/screen_local_refine/v1.hpp>
#include <cmath>
#include <set>
#include <stdexcept>
namespace chipcae::mesh::screen_local_refine {
namespace {
std::size_t mul(std::size_t a, std::size_t b) {
    if (b && a > std::numeric_limits<std::size_t>::max() / b)
        throw std::overflow_error("size product");
    return a * b;
}
bool contains(const Box& a, const Box& b) {
    for (std::size_t d = 0; d < 3; ++d)
        if (b.lo[d] < a.lo[d] || b.hi[d] > a.hi[d])
            return false;
    return true;
}
void unique(std::vector<double>& v) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
}
PatchMeshV1 original(const PatchInputV1& in) {
    PatchMeshV1 m;
    m.ok = true;
    m.blocks = in.blocks;
    for (std::size_t b = 0; b < in.blocks.size(); ++b) {
        const auto& a = in.blocks[b].axes;
        std::size_t c = 0;
        for (std::size_t j = 0; j + 1 < a[1].size(); ++j)
            for (std::size_t i = 0; i + 1 < a[0].size(); ++i)
                for (std::size_t k = 0; k + 1 < a[2].size(); ++k, ++c)
                    m.cells.push_back(
                        {{{a[0][i], a[1][j], a[2][k]}, {a[0][i + 1], a[1][j + 1], a[2][k + 1]}},
                         b,
                         c,
                         c,
                         false});
    }
    return m;
}
} // namespace
PatchMeshV1 build_patch(const PatchInputV1& in) {
    try {
        auto require = [](bool v) {
            if (!v)
                throw std::invalid_argument("invalid geometry, identity or reference");
        };
        require(!in.blocks.empty() && !in.layers.empty() && !in.materials.empty());
        require(std::set<std::size_t>(in.layers.begin(), in.layers.end()).size() ==
                in.layers.size());
        require(std::set<std::size_t>(in.materials.begin(), in.materials.end()).size() ==
                in.materials.size());
        for (double h : in.step)
            require(std::isfinite(h) && h > 0);
        require(std::count(in.layers.begin(), in.layers.end(), in.selected_layer) == 1);
        for (std::size_t b = 0; b < in.blocks.size(); ++b) {
            const auto& block = in.blocks[b];
            require(b == 0 || in.blocks[b - 1].id < block.id);
            require(std::count(in.layers.begin(), in.layers.end(), block.layer) == 1 &&
                    std::count(in.materials.begin(), in.materials.end(), block.material) == 1);
            std::size_t n = 1;
            for (const auto& a : block.axes) {
                require(a.size() >= 2);
                n = mul(n, a.size() - 1);
                for (std::size_t i = 0; i < a.size(); ++i)
                    require(std::isfinite(a[i]) && (i == 0 || a[i] > a[i - 1]));
            }
            for (std::size_t p = 0; p < b; ++p) {
                bool overlap = true;
                for (std::size_t d = 0; d < 3; ++d)
                    overlap = overlap &&
                              std::min(block.axes[d].back(), in.blocks[p].axes[d].back()) >
                                  std::max(block.axes[d].front(), in.blocks[p].axes[d].front());
                require(!overlap);
            }
        }
        for (const auto& s : in.selections) {
            for (std::size_t d = 0; d < 3; ++d)
                require(std::isfinite(s.lo[d]) && std::isfinite(s.hi[d]) && s.hi[d] > s.lo[d]);
            double covered = 0;
            for (const auto& b : in.blocks)
                if (b.layer == in.selected_layer) {
                    double v = 1;
                    for (std::size_t d = 0; d < 3; ++d)
                        v *= std::max(0.0,
                                      std::min(s.hi[d], b.axes[d].back()) -
                                          std::max(s.lo[d], b.axes[d].front()));
                    covered += v;
                }
            double v = 1;
            for (std::size_t d = 0; d < 3; ++d)
                v *= s.hi[d] - s.lo[d];
            require(std::isfinite(v) && covered == v);
        }
        // Reject impossible requested counts before converting to size_t or allocating axes.
        for (const auto& s : in.selections) {
            std::size_t n = 1;
            for (std::size_t d = 0; d < 3; ++d) {
                double r = std::ceil((s.hi[d] - s.lo[d]) / in.step[d]);
                require(std::isfinite(r) &&
                        r < static_cast<double>(std::numeric_limits<std::size_t>::max()));
                n = mul(n, static_cast<std::size_t>(r));
            }
        }
        auto base = original(in);
        if (in.selections.empty())
            return base;
        struct Tile {
            Box box;
            std::size_t block, original;
            bool selected;
            std::array<std::size_t, 3> n;
        };
        std::vector<Tile> tiles;
        std::size_t count = 0;
        for (const auto& c : base.cells) {
            std::array<std::vector<double>, 3> a;
            for (std::size_t d = 0; d < 3; ++d) {
                a[d] = {c.box.lo[d], c.box.hi[d]};
                if (in.blocks[c.block].layer == in.selected_layer)
                    for (const auto& s : in.selections)
                        for (double x : {s.lo[d], s.hi[d]})
                            if (x > c.box.lo[d] && x < c.box.hi[d])
                                a[d].push_back(x);
                unique(a[d]);
            }
            for (std::size_t j = 0; j + 1 < a[1].size(); ++j)
                for (std::size_t i = 0; i + 1 < a[0].size(); ++i)
                    for (std::size_t k = 0; k + 1 < a[2].size(); ++k) {
                        Tile t{
                            {{a[0][i], a[1][j], a[2][k]}, {a[0][i + 1], a[1][j + 1], a[2][k + 1]}},
                            c.block,
                            c.original,
                            false,
                            {1, 1, 1}};
                        if (in.blocks[c.block].layer == in.selected_layer)
                            for (const auto& s : in.selections)
                                t.selected = t.selected || contains(s, t.box);
                        std::size_t n = 1;
                        for (std::size_t d = 0; d < 3; ++d) {
                            if (t.selected)
                                t.n[d] = static_cast<std::size_t>(
                                    std::ceil((t.box.hi[d] - t.box.lo[d]) / in.step[d]));
                            n = mul(n, t.n[d]);
                        }
                        require(count <= std::numeric_limits<std::size_t>::max() - n);
                        count += n;
                        tiles.push_back(t);
                    }
        }
        // Conservative upper bound: six face incidences per cell, including boundaries.
        auto faces = mul(count, 6);
        auto bytes = mul(count, sizeof(Cell) + 6 * (sizeof(Face) + 2 * sizeof(std::size_t)));
        if (count > in.cell_budget || faces > in.face_budget || bytes > in.byte_budget) {
            base.skipped = true;
            base.reason = "preflight cell/face/byte budget exceeded (conservative face bound)";
            return base;
        }
        PatchMeshV1 m;
        m.ok = true;
        m.blocks = in.blocks;
        m.cells.reserve(count);
        std::vector<std::size_t> local(in.blocks.size());
        for (const auto& t : tiles) {
            std::array<std::vector<double>, 3> a;
            for (std::size_t d = 0; d < 3; ++d) {
                a[d].push_back(t.box.lo[d]);
                for (std::size_t i = 1; i < t.n[d]; ++i) {
                    double x = t.box.lo[d] + static_cast<double>(i) * in.step[d];
                    require(x > a[d].back() && x < t.box.hi[d]);
                    a[d].push_back(x);
                }
                a[d].push_back(t.box.hi[d]);
            }
            for (std::size_t j = 0; j < t.n[1]; ++j)
                for (std::size_t i = 0; i < t.n[0]; ++i)
                    for (std::size_t k = 0; k < t.n[2]; ++k)
                        m.cells.push_back(
                            {{{a[0][i], a[1][j], a[2][k]}, {a[0][i + 1], a[1][j + 1], a[2][k + 1]}},
                             t.block,
                             local[t.block]++,
                             t.original,
                             t.selected});
        }
        return m;
    } catch (const std::exception& e) {
        PatchMeshV1 m;
        m.error = e.what();
        m.code = chipcae::ErrorCode::INPUT_INVALID;
        return m;
    }
}
} // namespace chipcae::mesh::screen_local_refine
