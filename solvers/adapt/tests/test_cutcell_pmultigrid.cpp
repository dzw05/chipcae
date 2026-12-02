#include "chipcae/adapt/cutcell/vem2.hpp"
#include "common.hpp"

#include <algorithm>
#include <numeric>
using namespace chipcae::adapt::cutcell;
int main() {
    try {
        Geometry g;
        g.regions = {{1, {{{1, .2, .1}, .73}}}, {2, {}}};
        const std::array<std::vector<double>, 3> seed{{{0, .5, 1}, {0, .5, 1}, {0, .5, 1}}};
        auto bg = Background::create({}, seed, 10000);
        test::require(bool(bg), bg.error.c_str());
        const Request request{bg.value->leaves().front().id, Split::Octree};
        test::require(bool(bg.value->refine({&request, 1})), "hanging p-multigrid fixture");
        const auto mesh = build_mesh(*bg.value, g);
        test::require(bool(mesh), mesh.error.c_str());
        const auto dofs = k2::layout(*mesh.value);
        std::vector<std::size_t> free(3 * dofs.size());
        std::iota(free.begin(), free.end(), 0);
        const auto space = k2::vertex_auxiliary_space(*mesh.value, dofs, free);
        test::require(space.vertex_space && space.vertex_prolongation.size() == free.size(),
                      "p-multigrid must expose the k2 to k1 vertex transition");
        const auto& coarse = *space.vertex_space;
        test::require(coarse.modes.size() == 6 && coarse.node.size() < free.size(),
                      "six coarse RBMs");
        double error = 0;
        // Affine rigid modes are exact at vertices/edge midpoints and moment centroids.
        for (std::size_t mode = 0; mode < 6; ++mode) {
            std::vector<double> values;
            for (const auto& dof : dofs) {
                if (dof.kind != k2::DofKind::Vertex)
                    continue;
                for (std::size_t d = 0; d < 3; ++d) {
                    Vec3 unit{};
                    unit[mode % 3] = 1;
                    values.push_back(mode < 3 ? unit[d] : cross(unit, dof.point)[d]);
                }
            }
            const auto fine = space.vertex_prolongation.multiply(values);
            for (std::size_t i = 0; i < dofs.size(); ++i)
                for (std::size_t d = 0; d < 3; ++d) {
                    Vec3 unit{};
                    unit[mode % 3] = 1;
                    const double expected = mode < 3 ? unit[d] : cross(unit, dofs[i].point)[d];
                    error = std::max(error, std::abs(fine[3 * i + d] - expected));
                }
        }
        std::cout << "p-transfer fine=" << free.size() << " vertex=" << coarse.node.size()
                  << " P_nnz=" << space.vertex_prolongation.values.size()
                  << " max_RBM_error=" << error << '\n';
        test::require(error < 1e-11,
                      "p-transfer preserves six physical rigid modes on cut/merged/hanging mesh");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
