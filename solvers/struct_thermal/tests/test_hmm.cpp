#include "chipcae/solvers/struct_thermal/thermal.hpp"
#include "fvm_test_util.hpp"

#include <Kokkos_Core.hpp>
namespace st = chipcae::solvers::struct_thermal;

int main(int argc, char** argv) {
    using namespace fvm_test;
    PetscSession session(argc, argv);
    Suite suite;
    suite.run("orthogonal layered HMM and cc_struct_tpfa/1", [] {
        st::Problem a;
        a.x = {0, .17, .5, .72, 1};
        a.y = {0, .2, .6, 1};
        a.z = {0, .08, .26, .33, .5};
        a.materials = {{st::Tensor::scalar, {2}},
                       {st::Tensor::diag3, {10, 6, 1.2}},
                       {st::Tensor::scalar, {3}},
                       {st::Tensor::scalar, {.8}}};
        for (int c = 0; c < 12; ++c)
            a.material.insert(a.material.end(), {0, 1, 2, 3});
        a.ambient_K = 297;
        a.h = 7;
        a.sources = {{{0, 0, .26}, {.5, 1, .33}, 1.4}, {{.5, 0, .26}, {1, 1, .33}, .35}};
        auto m = boxes({a.x, a.y, a.z}, true);
        auto g = take(fv::build_grid(m), "box grid");
        auto b = problem(g);
        auto top = dirichlet("face:zmax", 0);
        top.kind = fv::ThermalBc::Kind::Robin;
        top.T_inf = a.ambient_K;
        top.h = a.h;
        b.bcs = {dirichlet("face:zmin", a.bottom_K), top};
        std::vector<std::size_t> ids;
        for (auto t : g.cv_centroid) {
            auto index = [](const auto& x, double v) {
                return std::upper_bound(x.begin(), x.end(), v) - x.begin() - 1;
            };
            auto k = index(a.z, t[2]);
            auto c = ids.size();
            ids.push_back((index(a.x, t[0]) * 3 + index(a.y, t[1])) * 4 + k);
            b.k[c] = std::array<Vec, 4>{{{2, 2, 2}, {10, 6, 1.2}, {3, 3, 3}, {.8, .8, .8}}}[k];
            if (k == 2)
                b.q_vol[c] = t[0] < .5 ? 40 : 10;
        }
        auto hmm = solve(g, m, b);
        require(hmm.gamma_floor_count == 0, "box TPFA equivalence requires inactive floor");
        auto r = take(st::solve(a), "structured");
        double worst = 0;
        std::array<double, 2> p{}, q{};
        for (std::size_t c = 0; c < ids.size(); ++c) {
            double t = r.reference_K + r.rise.at(ids[c]);
            near(t, hmm.T_cell[c], 1e-5, 0, "cell");
            worst = std::max(worst, std::abs(t - hmm.T_cell[c]));
            if (ids[c] % 4 == 2) {
                int die = g.cv_centroid[c][0] < .5 ? 0 : 1;
                p[die] = std::max(p[die], t);
                q[die] = std::max(q[die], hmm.T_cell[c]);
            }
        }
        std::cout << std::setprecision(16) << "max_difference_K=" << worst << '\n';
        for (int i = 0; i < 2; ++i) {
            require(p[i] > 0, "die populated");
            std::cout << "die=" << i << " read_method=cell_max structured=" << p[i]
                      << " hmm=" << q[i] << '\n';
            near(p[i], q[i], 1e-5, 0, "die peak");
        }
    });
    return suite.finish();
}
