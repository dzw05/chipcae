#include "chipcae/adapt/cutcell/polymesh.hpp"
#include "common.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <iostream>
#include <map>
#include <numbers>

using namespace chipcae::adapt;
using namespace chipcae::adapt::cutcell;
namespace {
Geometry geometry() {
    Geometry g;
    g.domain = {{-1, -1, 0}, {1, 1, 1}};
    const double a = 17 * std::numbers::pi / 180;
    const Vec3 u{std::cos(a), std::sin(a), 0}, v{-std::sin(a), std::cos(a), 0};
    g.regions = {{2, {{u, .3}, {-u, .3}, {v, .3}, {-v, .3}, {{0, 0, 1}, .7}, {{0, 0, -1}, -.2}}},
                 {1, {{{1, 0, .2}, .8}}}};
    return g;
}
void check(const Mesh& mesh) {
    std::map<int, double> volumes;
    std::size_t hanging = 0;
    for (const auto& cell : mesh.cells) {
        volumes[cell.material] += cell.volume;
        Vec3 closure{};
        for (const auto& ref : cell.faces) {
            const auto& f = mesh.faces[ref.face];
            closure = closure + f.normal * (ref.sign * f.area);
            hanging += f.vertices.size() > 4;
        }
        test::require(norm(closure) < 1e-12 * 4, "cell is not closed");
        if (cell.volume / cell.background_volume < kThetaMerge) {
            for (const auto& ref : cell.faces) {
                const auto& owners = mesh.faces[ref.face].owners;
                for (const auto owner : owners)
                    test::require(owner == static_cast<std::size_t>(&cell - mesh.cells.data()) ||
                                      mesh.cells[owner].material != cell.material,
                                  "mergeable small cell survived");
            }
        }
    }
    test::require(std::abs(volumes[2] - .18) < 1e-12 * .18, "rotated prism analytic volume");
    test::require(std::abs(volumes[1] - 3.22) < 1e-12 * 3.22, "cut matrix analytic volume");
    test::require(hanging > 0, "fixture has no hanging polygon nodes");
    const auto g = geometry();
    for (const auto& f : mesh.faces)
        if (f.owners.size() == 1) {
            const auto outside = f.centroid + f.normal * 1e-8;
            test::require(g.material_at(outside) == 0, "unpaired face inside material domain");
        }
    for (const auto& f : mesh.faces) {
        test::require(f.owners.size() == 1 || f.owners.size() == 2, "nonmanifold face");
        if (f.owners.size() == 2) {
            int signs = 0;
            for (const auto c : f.owners)
                for (const auto r : mesh.cells[c].faces)
                    if (&f == &mesh.faces[r.face])
                        signs += r.sign;
            test::require(signs == 0, "interior face orientations disagree");
        }
    }
}
} // namespace
int main() {
    try {
        auto g = geometry();
        test::require(g.material_at({-2, 0, .5}) == 0, "outside domain must be void");
        const std::array<std::vector<double>, 3> seed{{{-1, 0, 1}, {-1, 0, 1}, {0, .5, 1}}};
        auto bg = Background::create(g.domain, seed, 4096, {.5});
        test::require(bool(bg), bg.error.c_str());
        const Request first{bg.value->leaves().front().id, Split::InPlane};
        auto refined = bg.value->refine({&first, 1});
        test::require(bool(refined), refined.error.c_str());
        const Request second{bg.value->leaves().back().id, Split::Octree};
        refined = bg.value->refine({&second, 1});
        test::require(bool(refined) && bg.value->balanced(), "edge/corner balance");
        for (const auto& leaf : bg.value->leaves()) {
            const auto center = (leaf.box.lower + leaf.box.upper) * .5;
            const auto located = bg.value->locate(center);
            test::require(bool(located), located.error.c_str());
            test::require(located.value->size() == 1 && located.value->front() == leaf.id,
                          "octree point location returned wrong stable leaf");
        }
        const auto at_corner = bg.value->locate({0, 0, .5});
        test::require(bool(at_corner) && at_corner.value->size() > 1,
                      "closed leaf point location lost corner neighbours");
        const auto outside = bg.value->locate({2, 0, 0});
        test::require(bool(outside) && outside.value->empty(), "outside point location");
        const auto mesh = build_mesh(*bg.value, g);
        test::require(bool(mesh), mesh.error.c_str());
        check(*mesh.value);
        test::require(mesh.value->merged_count > 0, "fixture did not exercise agglomeration");
        const auto again = build_mesh(*bg.value, g);
        test::require(bool(again), again.error.c_str());
        test::require(fingerprint(*mesh.value) == fingerprint(*again.value),
                      "nondeterministic recut");
        auto bounded = Background::create(g.domain, seed, 8, {.5});
        test::require(bool(bounded), "bounded seed");
        const auto before = bounded.value->leaves();
        const Request over{before.front().id, Split::Octree};
        test::require(!bounded.value->refine({&over, 1}), "budget truncation accepted");
        test::require(bounded.value->leaves().size() == before.size() &&
                          bounded.value->leaves().front().id == before.front().id,
                      "budget failure changed background");
        test::require(!Background::create(g.domain, seed, 4096, {.3}),
                      "missing layer plane accepted");
        Geometry invalid = g;
        invalid.regions[0].planes[0].normal = {};
        test::require(!build_mesh(*bg.value, invalid), "zero cutting normal accepted");
        PolyhedralRefiner direct;
        test::require(!direct.refine(*mesh.value, {}), "direct refinement is only an interface");
        std::cout << "T1 leaves=" << bg.value->leaves().size()
                  << " cells=" << mesh.value->cells.size()
                  << " pieces=" << mesh.value->pieces.size()
                  << " merged=" << mesh.value->merged_count
                  << " isolated_small=" << mesh.value->isolated_small_count
                  << " volume=3.4 material_1=3.22 material_2=0.18 deterministic=yes\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
