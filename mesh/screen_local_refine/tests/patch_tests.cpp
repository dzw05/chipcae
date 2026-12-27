#include <Kokkos_Core.hpp>
#include <algorithm>
#include <bit>
#include <cctype>
#include <chipcae/mesh/screen_local_refine/v1.hpp>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <set>
#include <string>
#include <sys/resource.h>
#include <vector>
using namespace chipcae::mesh::screen_local_refine;
namespace {
int failures = 0, cases = 0;
void check(bool value, const std::string& message) {
    if (!value) {
        ++failures;
        std::cerr << "FAIL " << message << '\n';
    }
}
// Dyadic synthetic values only: this checks deterministic f8 behavior, not engineering tolerance.
bool exact(double a, double b) {
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}
void start(const std::string& id) {
    ++cases;
    std::cout << "CASE " << id << std::endl;
}
PatchInputV1 input() {
    PatchInputV1 in;
    in.layers = {0};
    in.materials = {7};
    in.blocks = {{2, 0, 7, "synthetic", {{{0, 1, 2, 3, 4}, {0, 1, 2}, {0, 1}}}}};
    in.selections = {{{0, 0, 0}, {2, 2, 1}}, {{1, 0, 0}, {3, 2, 1}}};
    in.step = {0.5, 0.5, 1};
    return in;
}
double volume(const Box& b) {
    return (b.hi[0] - b.lo[0]) * (b.hi[1] - b.lo[1]) * (b.hi[2] - b.lo[2]);
}
double overlap(const Box& a, const Box& b) {
    double v = 1;
    for (std::size_t d = 0; d < 3; ++d)
        v *= std::max(0.0, std::min(a.hi[d], b.hi[d]) - std::max(a.lo[d], b.lo[d]));
    return v;
}
void coverage(const PatchMeshV1& m) {
    double all = 0, selected = 0;
    for (const auto& c : m.cells) {
        all += volume(c.box);
        if (c.selected)
            selected += volume(c.box);
    }
    check(exact(all, 8), "union total volume = 8");
    check(exact(selected, 6), "union selected volume = 6");
    for (std::size_t i = 0; i < m.cells.size(); ++i)
        for (std::size_t j = 0; j < i; ++j)
            check(exact(overlap(m.cells[i].box, m.cells[j].box), 0),
                  "partition has no positive overlap");
    for (int x = 0; x < 8; ++x)
        for (int y = 0; y < 4; ++y) {
            const double px = (static_cast<double>(x) + 0.5) / 2,
                         py = (static_cast<double>(y) + 0.5) / 2;
            int count = 0;
            for (const auto& c : m.cells)
                if (px >= c.box.lo[0] && px < c.box.hi[0] && py >= c.box.lo[1] &&
                    py < c.box.hi[1] && 0.5 >= c.box.lo[2] && 0.5 < c.box.hi[2])
                    ++count;
            check(count == 1, "each atomic region covered once");
        }
}
// Reads the integer quadruples of one key in fixtures/rational-vectors.json.
std::vector<std::array<std::size_t, 4>> fixture_quads(const std::string& key) {
    std::ifstream f(std::string(SCREEN_LOCAL_REFINE_FIXTURE_DIR) + "/rational-vectors.json");
    const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::vector<std::array<std::size_t, 4>> out;
    auto at = text.find("\"" + key + "\"");
    if (at == std::string::npos || (at = text.find('[', at)) == std::string::npos)
        return out;
    std::vector<std::size_t> values;
    int depth = 0;
    for (std::size_t p = at; p < text.size(); ++p) {
        const char ch = text[p];
        if (ch == '[')
            ++depth;
        else if (ch == ']') {
            if (--depth == 0)
                break;
        } else if (std::isdigit(static_cast<unsigned char>(ch))) {
            std::size_t v = 0;
            while (p < text.size() && std::isdigit(static_cast<unsigned char>(text[p])))
                v = v * 10 + static_cast<std::size_t>(text[p++] - '0');
            --p;
            values.push_back(v);
        } else if (ch != ',' && !std::isspace(static_cast<unsigned char>(ch)))
            return {};
    }
    if (depth != 0 || values.size() % 4)
        return {};
    for (std::size_t n = 0; n < values.size(); n += 4)
        out.push_back({values[n], values[n + 1], values[n + 2], values[n + 3]});
    return out;
}
void reject(const PatchInputV1& in, const std::string& why) {
    const auto m = build_patch(in);
    check(!m.ok && !m.error.empty() && m.cells.empty() && m.blocks.empty(),
          "reject without partial output: " + why);
}
void run() {
    // Additional review regressions do not alter the frozen twelve-case manifest.
    // Positive tile widths survive quotient underflow on every axis.
    for (std::size_t d = 0; d < 3; ++d) {
        auto r = input();
        r.blocks[0].axes = {{{0, 1}, {0, 1}, {0, 1}}};
        r.blocks[0].axes[d] = {0, 1e-200};
        Box selected{{0, 0, 0}, {1, 1, 1}};
        selected.hi[d] = 1e-200;
        r.selections = {selected};
        r.step = {1, 1, 1};
        r.step[d] = 1e200;
        auto patch = build_patch(r);
        check(patch.ok && !patch.skipped && patch.cells.size() == 1,
              "underflowed quotient retains one selected tile");
        if (patch.cells.size() == 1)
            check(patch.cells[0].selected && patch.cells[0].box == selected,
                  "underflowed quotient preserves complete selected geometry");
    }
    // Reject an unrepresentable positive intersection, including partial output.
    for (std::size_t d = 0; d < 3; ++d)
        for (double width : {1e200, 1e-200}) {
            PatchMeshV1 mesh;
            mesh.ok = true;
            mesh.cells = {{{{0, 0, 0}, {1, 1, 1}}, 0, 0, 0, false},
                          {{{0, 0, 0}, {1, 1, 1}}, 0, 1, 1, false},
                          {{{0, 0, 0}, {1, 1, 1}}, 0, 2, 2, false}};
            mesh.cells[1].box.lo[d] = 1;
            mesh.cells[1].box.hi[d] = 2;
            mesh.cells[2].box.lo[d] = 2;
            mesh.cells[2].box.hi[d] = 3;
            for (auto c : {1, 2})
                for (std::size_t axis = 0; axis < 3; ++axis)
                    if (axis != d)
                        mesh.cells[c].box.hi[axis] = width;
            auto transitions = build_transitions(mesh);
            check(!transitions.ok && transitions.faces.empty() && transitions.adjacency.empty(),
                  "unrepresentable positive face area rejects without partial adjacency");
        }
    // Independent half-cell constitutive relations, using an extended-precision
    // face-temperature oracle (absolute + relative tolerance 1e-12).
    for (const auto& data : {std::array<double, 7>{3, 7, 0.25, 11, 0.5, 13, -5},
                             std::array<double, 7>{1, 0.5, 1, 0.25, 1, 1e308, -1e308},
                             std::array<double, 7>{1, std::ldexp(1.0, 54), 1, 1, 1, 1, 0}}) {
        const auto [a, k1, d1, k2, d2, t1, t2] = data;
        const long double g1 = static_cast<long double>(a) * k1 / d1;
        const long double g2 = static_cast<long double>(a) * k2 / d2;
        const long double face = (g1 * t1 + g2 * t2) / (g1 + g2);
        const long double left = g1 * (static_cast<long double>(t1) - face);
        const long double right = g2 * (static_cast<long double>(t2) - face);
        const auto recovered = recover_face_sides(a, k1, d1, k2, d2, t1, t2);
        auto near = [](long double actual, long double expected) {
            return std::abs(actual - expected) <= 1e-12L + 1e-12L * std::abs(expected);
        };
        check(recovered.ok && near(recovered.temperature, face) &&
                  near(recovered.left_outward, left) && near(recovered.right_outward, right),
              "each outward power satisfies its own half-cell constitutive relation");
        check(
            recovered.ok &&
                near(static_cast<long double>(recovered.left_outward) + recovered.right_outward, 0),
            "independently recovered half-cell powers conserve");
    }
    check(!recover_face_sides(1, 2, 1, 2, 1, 1e308, -1e308).ok,
          "unrepresentable half-cell outward power is rejected");
    {
        auto r = input();
        r.blocks = {{2, 0, 7, "a", {{{0, 0.1}, {0, 0.1}, {0, 1}}}},
                    {3, 0, 7, "b", {{{0.1, 1}, {0, 0.1}, {0, 1}}}}};
        r.selections = {{{0, 0, 0}, {1, 0.1, 1}}};
        check(build_patch(r).ok, "non-dyadic adjacent blocks cover selection");
        r.blocks[1].axes[0][0] = 0.2;
        reject(r, "geometric coverage gap");
        r = input();
        r.blocks[0].axes = {{{0.1, 0.4}, {0, 1}, {0, 1}}};
        r.selections = {{{0.1, 0, 0}, {0.4, 1, 1}}};
        r.step = {0.1, 1, 1};
        auto rounded = build_patch(r);
        check(rounded.ok && rounded.cells.size() == 3, "rounded ceil has no empty final cell");
        r = input();
        r.blocks[0].axes = {{{0, 1}, {0, 1, 2}, {0, 1}}};
        r.selections = {{{0.25, 0.25, 0}, {0.75, 0.75, 1}}};
        r.step = {1, 1, 1};
        r.cell_budget = 10;
        auto local = build_patch(r);
        check(local.ok && !local.skipped && local.cells.size() == 10,
              "disjoint cell remains unsplit within budget");
        r = input();
        r.blocks = {{2, 0, 7, "a", {{{0, 1}, {0, 1}, {0, 1}}}},
                    {3, 0, 7, "b", {{{1, 2}, {0, 1}, {0, 1}}}}};
        for (int i = 1; i < 16; ++i) {
            r.blocks[0].axes[1].insert(r.blocks[0].axes[1].end() - 1, i / 16.0);
            r.blocks[1].axes[2].insert(r.blocks[1].axes[2].end() - 1, i / 16.0);
        }
        r.selections = {{{0, 0, 0}, {2, 1, 1}}};
        r.step = {2, 2, 2};
        r.face_budget = 192;
        check(build_patch(r).skipped, "perpendicular strips exceed face budget");
        r.face_budget = std::numeric_limits<std::size_t>::max();
        r.byte_budget = 32 * sizeof(Cell) + 192 * (sizeof(Face) + 2 * sizeof(std::size_t));
        check(build_patch(r).skipped, "perpendicular strips exceed byte budget");
        // A face bound that saturates size_t is an overflow, not a budget skip,
        // even when every budget is unlimited.
        r = input();
        r.blocks = {{2, 0, 7, "a", {{{0, 1}, {0, 1}, {0, 1}}}}};
        r.selections = {{{0, 0, 0}, {1, 1, 1}}};
        r.step = {1e-4, 1e-4, 1e-4};
        reject(r, "saturated preflight bound");
        check(!build_patch(r).skipped, "saturated preflight bound is not a skip");
        // A failure after earlier tiles were already emitted returns no partial mesh:
        // block a yields eight cells before block b's axis cannot advance.
        r = input();
        r.blocks = {{2, 0, 7, "a", {{{0, 8}, {0, 1}, {0, 1}}}},
                    {3, 0, 7, "b", {{{1e16, 1e16 + 8}, {0, 1}, {0, 1}}}}};
        r.selections = {{{0, 0, 0}, {8, 1, 1}}, {{1e16, 0, 0}, {1e16 + 8, 1, 1}}};
        r.step = {1, 1, 1};
        reject(r, "failure after partial tile output");
        PatchMeshV1 target;
        target.ok = true;
        target.cells = {{{{0, 0, 0}, {2, 2, 2}}, 0, 0, 0, false}};
        for (const auto& box : {Box{{0, 0, 0}, {1, 1, 2}}, Box{{1, 1, 1}, {2, 2, 2}}}) {
            auto rejected =
                project_sources(target,
                                {{"valid", {{0, 0, 0}, {1, 1, 1}}, 1},
                                 {"overflow", box, std::numeric_limits<double>::max()}});
            check(!rejected.ok && rejected.entries.empty(), "derived overflow clears all entries");
        }
        auto stable = recover_face_sides(1, std::ldexp(1.0, 54), 1, 1, 1, 1, 0);
        check(stable.ok && std::abs(stable.left_outward - 1) < 1e-15 &&
                  std::abs(stable.left_outward + stable.right_outward) < 1e-15,
              "large conductance contrast conserves outward power");
    }
    start("union_coverage");
    auto in = input();
    auto m = build_patch(in);
    check(m.ok, "build_patch accepts overlap union");
    coverage(m);
    start("selection_order");
    std::reverse(in.selections.begin(), in.selections.end());
    auto reversed = build_patch(in);
    check(reversed.ok && m.ok && reversed.cells == m.cells && reversed.blocks == m.blocks,
          "selection permutation preserves canonical geometry and indices");
    start("block_order");
    in = input();
    in.selections.clear();
    in.blocks[0].axes[0] = {0, 1, 2};
    auto second = in.blocks[0];
    second.id = 10;
    second.axes[0] = {2, 3, 4};
    in.blocks.push_back(second);
    check(build_patch(in).ok, "numeric block ids 2,10 accepted");
    std::reverse(in.blocks.begin(), in.blocks.end());
    reject(in, "descending block ids");
    in.blocks[0].id = in.blocks[1].id;
    reject(in, "duplicate block id");
    start("empty_and_thin_layer");
    in = input();
    in.selections.clear();
    in.layers.push_back(1);
    second = in.blocks[0];
    second.id = 10;
    second.layer = 1;
    second.source = "thin";
    second.axes[2] = {1, 1.125};
    in.blocks.push_back(second);
    m = build_patch(in);
    check(m.ok && m.blocks == in.blocks,
          "empty selection preserves axes materials sources layer order and thin layer");
    check(m.cells.size() == 16,
          "empty selection preserves original cell count including thin layer");
    for (std::size_t b = 0; b < 2; ++b)
        for (std::size_t c = 0; c < 8; ++c) {
            auto it = std::find_if(m.cells.begin(), m.cells.end(), [&](const Cell& v) {
                return v.block == b && v.local == c;
            });
            check(it != m.cells.end() && it->original == c,
                  "empty selection original local backlink");
        }
    start("budget_boundaries");
    in = input();
    in.cell_budget = 26;
    auto accepted = build_patch(in);
    check(accepted.ok && !accepted.skipped && accepted.cells.size() == 26,
          "exact N=26 budget accepted");
    in.cell_budget = 25;
    auto skipped = build_patch(in);
    check(skipped.ok && skipped.skipped && !skipped.reason.empty() && skipped.blocks == in.blocks &&
              skipped.cells.size() == 8,
          "N-1 budget explicitly skips retaining original mesh");
    for (int budget = 0; budget < 2; ++budget) {
        in = input();
        if (budget == 0)
            in.face_budget = 0;
        else
            in.byte_budget = 0;
        skipped = build_patch(in);
        check(skipped.ok && skipped.skipped && !skipped.reason.empty() && skipped.cells.size() == 8,
              "face/byte allocation preflight preserves original");
    }
    start("coarse_fine_transition");
    PatchMeshV1 pair;
    pair.ok = true;
    pair.blocks = {{2, 0, 7, "coarse", {{{0, 1}, {0, 1}, {0, 1}}}},
                   {10, 1, 7, "fine", {{{1, 2}, {0, 0.5, 1}, {0, 0.5, 1}}}}};
    pair.cells.push_back({{{0, 0, 0}, {1, 1, 1}}, 0, 0, 0, false});
    for (std::size_t j = 0; j < 2; ++j)
        for (std::size_t k = 0; k < 2; ++k)
            pair.cells.push_back(
                {{{1, static_cast<double>(j) / 2, static_cast<double>(k) / 2},
                  {2, static_cast<double>(j + 1) / 2, static_cast<double>(k + 1) / 2}},
                 1,
                 j * 2 + k,
                 j * 2 + k,
                 false});
    auto tr = build_transitions(pair);
    double area = 0;
    std::set<std::size_t> fine;
    check(tr.ok, "cross-layer transition constructed");
    for (std::size_t f = 0; f < tr.faces.size(); ++f) {
        const auto& face = tr.faces[f];
        if (face.left != 0 && face.right != 0)
            continue;
        area += face.area;
        fine.insert(face.left == 0 ? face.right : face.left);
        check(exact(face.area, 0.25), "coarse-fine subface area 1/4");
        for (auto side : {face.left, face.right})
            check(side < tr.adjacency.size() &&
                      std::count(tr.adjacency[side].begin(), tr.adjacency[side].end(), f) == 1,
                  "bidirectional face adjacency exactly once");
        check(face.left < pair.cells.size() && face.right < pair.cells.size(),
              "face cell references valid");
        if (face.left < pair.cells.size() && face.right < pair.cells.size())
            check(face.left_local == pair.cells[face.left].local &&
                      face.right_local == pair.cells[face.right].local,
                  "both local cell indices recoverable");
    }
    check(fine.size() == 4 && exact(area, 1), "four unique subfaces tile original unit face");
    for (std::size_t d = 0; d < 3; ++d) {
        PatchMeshV1 thin;
        thin.ok = true;
        thin.cells.push_back({{{0, 0, 0}, {1, 1, 1}}, 0, 0, 0, false});
        thin.cells[0].box.hi[d] = thin.cells[0].box.lo[d];
        const auto isolated = build_transitions(thin);
        check(isolated.ok && isolated.faces.empty() && isolated.adjacency.size() == 1 &&
                  isolated.adjacency[0].empty(),
              "zero-thickness cell has no self-face or self-adjacency");
    }
    for (bool eligible : {false, true}) {
        auto candidate = pair;
        candidate.eligible = eligible;
        check(collect_evidence(candidate, {}).eligible == candidate.eligible,
              "evidence explicitly preserves mesh eligibility");
    }
    start("independent_face_power");
    auto flux = recover_face_sides(1, 2, 0.5, 4, 0.5, 10, 4);
    check(flux.ok && exact(flux.temperature, 6) && exact(flux.left_outward, 16) &&
              exact(flux.right_outward, -16),
          "independent half-cell conductance recovers T=6 and outward powers 16,-16");
    start("eccentric_source_moments");
    PatchMeshV1 target;
    target.ok = true;
    target.cells = {{{{0, 0, 0}, {2, 2, 2}}, 0, 0, 0, false}};
    auto p = project_sources(target, {{"eccentric", {{0, 0, 0}, {1, 1, 2}}, 2}});
    check(p.ok && p.entries.size() == 1, "source intersection emitted");
    if (p.entries.size() == 1) {
        const auto& e = p.entries[0];
        check(e.source == 0 && e.cell == 0 && exact(e.volume, 2) && exact(e.power, 4),
              "intersection volume 2 power 4");
        for (std::size_t d = 0; d < 3; ++d) {
            check(exact(e.center[d], d == 2 ? 1 : 0.5), "intersection centroid");
            check(exact(e.geometric_moment[d], d == 2 ? 4 : 2), "geometric moment 2,2,4");
            check(exact(e.load_moment[d], 4), "distinct discrete load moment 4,4,4");
        }
    }
    start("overlapping_and_zero_sources");
    p = project_sources(target,
                        {{"A", {{0, 0, 0}, {1, 1, 2}}, 2},
                         {"B", {{0, 0, 0}, {1, 1, 2}}, 2},
                         {"zero", {{0, 0, 0}, {2, 2, 2}}, 0}});
    double power = 0;
    std::set<std::size_t> sources;
    for (const auto& e : p.entries) {
        power += e.power;
        sources.insert(e.source);
    }
    check(p.ok && exact(power, 8) && sources.contains(0) && sources.contains(1),
          "overlapping sources integrate separately; positive-volume zero-power sources accepted");
    for (std::size_t d = 0; d < 3; ++d) {
        Box box{{0, 0, 0}, {1, 1, 1}};
        box.hi[d] = box.lo[d];
        auto rejected = project_sources(target, {{"empty", box, 2}});
        check(!rejected.ok && rejected.entries.empty(), "zero-thickness source rejected");
    }
    start("non_square_index");
    in = input();
    in.selections.clear();
    in.blocks[0].axes = {{{0, 1, 2}, {0, 1, 2, 3}, {0, 1, 2, 3, 4}}};
    m = build_patch(in);
    check(m.ok && m.cells.size() == 24, "non-square grid retains all 24 cells");
    // Expected [i, j, k, c] come from the generated rational fixture, not this file.
    const auto expected = fixture_quads("non_square");
    check(expected.size() == 24, "fixture provides 24 non-square indices");
    for (const auto& q : expected) {
        const std::size_t i = q[0], j = q[1], k = q[2], c = q[3];
        auto it = std::find_if(
            m.cells.begin(), m.cells.end(), [&](const Cell& v) { return v.local == c; });
        check(it != m.cells.end() && exact(it->box.lo[0], static_cast<double>(i)) &&
                  exact(it->box.lo[1], static_cast<double>(j)) &&
                  exact(it->box.lo[2], static_cast<double>(k)) && it->original == c,
              "c=(j*nx+i)*nz+k forward/backward including 4 and 8");
    }
    start("invalid_inputs");
    for (double bad : {0.0,
                       -1.0,
                       std::numeric_limits<double>::infinity(),
                       std::numeric_limits<double>::quiet_NaN()}) {
        in = input();
        in.step[0] = bad;
        reject(in, "invalid step");
        in = input();
        in.blocks[0].axes[0][1] = bad;
        reject(in, "invalid axis");
    }
    in = input();
    in.layers.clear();
    reject(in, "missing layer");
    in = input();
    in.materials.clear();
    reject(in, "missing material");
    in = input();
    in.blocks.clear();
    reject(in, "no blocks");
    in = input();
    in.selections[0].hi[0] = 5;
    reject(in, "out of domain");
    in = input();
    in.selections[0].hi[0] = 0;
    reject(in, "zero selection volume");
    in = input();
    in.selections[0].hi[0] = -1;
    reject(in, "negative selection volume");
    in = input();
    in.blocks[0].axes[1].clear();
    reject(in, "illegal shape");
    in = input();
    in.step = {std::numeric_limits<double>::min(),
               std::numeric_limits<double>::min(),
               std::numeric_limits<double>::min()};
    reject(in, "cell product overflow");
    start("boundary_remainder_step_sweep");
    for (double h : {1.0, 0.5, 0.25}) {
        in = input();
        in.step = {h, h, 1};
        in.selections = {{{0, 0, 0}, {2.125, 2, 1}}};
        m = build_patch(in);
        double v = 0;
        bool edge = false;
        for (const auto& c : m.cells) {
            if (c.selected)
                v += volume(c.box);
            edge = edge || exact(c.box.hi[0], 2.125);
        }
        check(m.ok && exact(v, 4.25) && edge,
              "touching domain edge and narrow remainder preserved at each step");
        auto ev = collect_evidence(m, project_sources(m, {{"fixed", {{0, 0, 0}, {1, 1, 1}}, 2}}));
        check(ev.eligible == m.eligible, "mesh/evidence eligibility mismatch");
        check(!ev.eligible, "offline candidate remains ineligible");
        for (const auto* quantity :
             {"power", "geometric_moment", "load_moment", "temperature", "interface_flux"}) {
            auto it = std::find_if(ev.items.begin(), ev.items.end(), [&](const EvidenceItem& e) {
                return e.quantity == quantity;
            });
            check(it != ev.items.end() && it->status == "UNVERIFIED" && !it->reason.empty() &&
                      !it->provenance.empty() && it->owner == "Zhiwei",
                  "missing approved references recorded per quantity");
        }
    }
}
} // namespace
int main() {
    const auto begin = std::chrono::steady_clock::now();
    PatchMeshV1 valid_mesh;
    valid_mesh.ok = true;
    check(!project_sources(valid_mesh, {}).ok, "projection requires caller runtime");
    {
        Kokkos::ScopeGuard runtime;
        run();
        check(Kokkos::is_initialized(), "projection preserves caller runtime");
    }
    check(Kokkos::is_finalized(), "caller finalizes runtime");
    check(!project_sources(valid_mesh, {}).ok, "projection rejects finalized runtime");
    check(cases == 12, "fixed case manifest fully executed");
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    std::cout << "cases=" << cases << " failures=" << failures
              << " skips=0 timeouts=0 elapsed_seconds="
              << std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count()
              << " peak_rss_bytes=" << usage.ru_maxrss * 1024L
              << " exchange_bytes=0 input_cells=8\n";
    return failures == 0 ? 0 : 1;
}
