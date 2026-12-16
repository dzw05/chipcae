#include "chipcae/adapt/background.hpp"
#include "common.hpp"

#include <algorithm>
#include <array>

using namespace chipcae::adapt;
using namespace chipcae::adapt::private_adapter;
using namespace test;

std::array<double, 7> integrals(const Background& mesh) {
    std::array<double, 7> out{};
    for (const auto& c : mesh.leaves()) {
        const double v = volume(c.box);
        out[0] += v * c.temperature;
        out[1] += v * c.source;
        out[2] += v * c.material_fraction;
        for (std::size_t i = 0; i < 3; ++i)
            out[3 + i] += v * c.displacement[i];
        out[6] += v * c.cut_fraction;
    }
    return out;
}
void check_geometry(const Background& mesh) {
    constexpr double kMaximumNeighborSizeRatio = 2.0;
    const auto& cells = mesh.leaves();
    for (std::size_t i = 0; i < cells.size(); ++i) {
        if (i > 0)
            require(cells[i - 1].id < cells[i].id, "unique sorted leaf identifiers");
        for (std::size_t j = i + 1; j < cells.size(); ++j) {
            bool touch = true;
            for (std::size_t axis = 0; axis < 3; ++axis)
                touch &= std::max(cells[i].box.lower[axis], cells[j].box.lower[axis]) <=
                         std::min(cells[i].box.upper[axis], cells[j].box.upper[axis]);
            if (!touch)
                continue;
            for (std::size_t axis = 0; axis < 3; ++axis) {
                const double a = cells[i].box.upper[axis] - cells[i].box.lower[axis];
                const double b = cells[j].box.upper[axis] - cells[j].box.lower[axis];
                require(std::max(a, b) / std::min(a, b) <= kMaximumNeighborSizeRatio + kRoundoff,
                        "independent geometric 2:1 invariant at every closed contact");
            }
        }
    }
}
int main() {
    try {
        auto cut = axis_plane_cut(0, 0.3);
        auto created = Background::create({}, cut, kCellBudget);
        require(static_cast<bool>(created), "Cartesian root creation and cut");
        auto mesh = *created.value;
        auto state = mesh.leaves();
        state[0].temperature = 7.0;
        state[0].source = 11.0;
        state[0].material_fraction = 0.3;
        state[0].displacement = {2.0, -3.0, 4.0};
        require(static_cast<bool>(mesh.set_averages(state)), "keyed transfer state");
        const std::array<double, 7> root_integrals{7.0, 11.0, 0.3, 2.0, -3.0, 4.0, 0.3};
        const std::array<Request, 1> root{{{state[0].id, Split::Octree}}};
        require(static_cast<bool>(mesh.refine(root, cut)), "octree split");
        require(mesh.leaves().size() == 8, "octree has eight children");
        bool fresh_geometry = false;
        for (const auto& c : mesh.leaves()) {
            require(c.parent == state[0].id, "stable parent child IDs");
            fresh_geometry |= std::abs(c.cut_fraction - 0.3) > kRoundoff;
        }
        require(fresh_geometry, "recut must not copy old cut fraction");
        const auto initial_integrals = integrals(mesh);
        for (std::size_t i = 0; i < root_integrals.size(); ++i)
            close(initial_integrals[i], root_integrals[i], "analytic root conservation");
        state = mesh.leaves();
        for (std::size_t i = 0; i < state.size(); ++i) {
            const double value = static_cast<double>(i + 1);
            state[i].temperature = value;
            state[i].source = -2.0 * value;
            state[i].material_fraction = static_cast<double>(i) / 8.0;
            state[i].displacement = {value, 2.0 * value, -value};
        }
        require(static_cast<bool>(mesh.set_averages(state)), "nonuniform keyed state");
        // Eight octants of volume 1/8, with independent arithmetic sums 1+...+8.
        const std::array<double, 7> before{4.5, -9.0, 7.0 / 16.0, 4.5, 9.0, -4.5, 0.3};
        // Repeated local requests force balancing across faces, edges and corners.
        for (unsigned level = 0; level < 3; ++level) {
            const std::array<Request, 1> request{
                {{mesh.leaves().front().id, level % 2 == 0 ? Split::InPlane : Split::Thickness}}};
            require(static_cast<bool>(mesh.refine(request, cut)),
                    "directional refinement and closure");
            require(mesh.balanced(), "2:1 with no hanging face/edge/corner exceptions");
            check_geometry(mesh);
            const auto after = integrals(mesh);
            for (std::size_t i = 0; i < after.size(); ++i)
                close(after[i], before[i], "conservative field/cut integrals");
        }
        // Force depth disparity against an unchanged neighbouring octant.
        for (unsigned level = 0; level < 3; ++level) {
            const auto selected = std::min_element(
                mesh.leaves().begin(), mesh.leaves().end(), [](const Cell& a, const Cell& b) {
                    return a.box.upper[0] < b.box.upper[0];
                });
            const std::array<Request, 1> request{{{selected->id, Split::Octree}}};
            require(static_cast<bool>(mesh.refine(request, cut)) && mesh.balanced(),
                    "recursive unconditional closure");
            check_geometry(mesh);
            const auto after = integrals(mesh);
            for (std::size_t i = 0; i < after.size(); ++i)
                close(after[i], before[i], "nonuniform field conservation after closure");
        }
        const auto saved = mesh.leaves();
        const std::array<Request, 1> request{{{saved.front().id, Split::Octree}}};
        const Recut broken = [](const Box&) -> Result<double> {
            return {std::nullopt, "intentional failed geometry"};
        };
        require(!mesh.refine(request, broken), "failed recut must fail refinement");
        require(mesh.leaves().size() == saved.size() &&
                    mesh.leaves().front().id == saved.front().id,
                "recut transaction rollback");
        const std::array<Request, 1> missing{{{0, Split::Octree}}};
        require(!mesh.refine(missing, cut), "missing ID fails");
        auto invalid = saved;
        invalid[0].material_fraction = std::numeric_limits<double>::quiet_NaN();
        require(!mesh.set_averages(invalid), "nonfinite transfer input fails");
        auto limited = Background::create({}, cut, 1);
        require(!limited.value->refine(root, cut), "cell budget enforced before allocation");
        close(limited.value->leaves()[0].temperature, 0.0, "budget failure preserves root");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
