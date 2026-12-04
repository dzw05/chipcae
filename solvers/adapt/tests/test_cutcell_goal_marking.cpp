#include "chipcae/adapt/cutcell/loop.hpp"
#include "common.hpp"

using namespace chipcae::adapt;
using namespace chipcae::adapt::cutcell;
int main() {
    try {
        Mesh mesh;
        const std::array<std::vector<double>, 3> seed{{{0, .25, .75, 1}, {0, 1}, {0, 1}}};
        const auto bg = Background::create({}, seed, 100);
        test::require(bool(bg), bg.error.c_str());
        mesh.background = *bg.value;
        mesh.cells.resize(3);
        DwrReport dwr;
        for (std::size_t q = 0; q < 3; ++q) {
            mesh.cells[q].leaves = {bg.value->leaves()[q].id};
            dwr.goal[q].indicators.resize(3);
            dwr.goal[q].indicators[q] = 1;
        }
        // Each goal has disjoint support. Only warpage exceeds its tolerance;
        // equal normalised weights would mark an irrelevant leaf as well.
        const auto marked = goal_marking(mesh, dwr, {.01, 2, .002});
        test::require(bool(marked), marked.error.c_str());
        test::require(marked.value->size() == 1 &&
                          marked.value->front().id == bg.value->leaves()[1].id,
                      "the failing QoI must drive refinement");
        const auto rescaled = goal_marking(mesh, dwr, {1e198, 2e200, 2e197});
        test::require(bool(rescaled) && rescaled.value->size() == 1 &&
                          rescaled.value->front().id == marked.value->front().id,
                      "goal priority weighting must be invariant to common scaling");
        dwr.goal[1].indicators[1] = -1;
        test::require(!goal_marking(mesh, dwr, {.01, 2, .002}),
                      "negative squared goal indicators must fail closed");
        std::cout << "goal marking prioritises the failing warp functional\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
