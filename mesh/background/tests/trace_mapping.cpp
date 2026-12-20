#include "chipcae/mesh/background/trace_mapping.hpp"

#include "chipcae/mesh/background/column_hierarchy.hpp"
#include "chipcae/mesh/background/copper_map.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>
using namespace chipcae::mesh;
using namespace chipcae::mesh::trace;
namespace {
void check(bool ok, const char* what) {
    if (!ok)
        throw std::runtime_error(what);
}
void close(double got, double want) {
    if (!std::isfinite(got) || std::abs(got - want) > 1e-12 * std::abs(want)) {
        std::cerr << std::setprecision(17) << got << " vs " << want << '\n';
        throw std::runtime_error("relative error > 1e-12");
    }
}
PolysetLayer box(int a, int b, int c, int d) {
    return {"shape", {0, 4}, {a, b, c, b, c, d, a, d}};
}
void append(PolysetLayer& p, const PolysetLayer& q) {
    p.coordinates.insert(p.coordinates.end(), q.coordinates.begin(), q.coordinates.end());
    p.ring_offsets.push_back(p.coordinates.size() / 2);
}
struct Board {
    StackModel stack;
    Polyset poly{1, {}};
    std::vector<Column> columns;
    std::map<std::string, double> k{{"resin", 1}, {"cu", 100}, {"solder", 30}};
    Grid grid{{0, 10}, {0, 10}, {0, 1}};
    void layer(PolysetLayer p = {}) {
        auto& l = stack.layers.emplace_back();
        l.thickness = 1;
        l.material = "resin";
        l.name = "L" + std::to_string(stack.layers.size());
        if (!p.coordinates.empty()) {
            p.name = l.name;
            l.copper = CopperSpec{"cu", {}, CopperPolygons{"", p.name}};
            poly.layers.push_back(p);
        }
    }
    Mapping run(Kind kind = Kind::diag3, std::string_view src = "abc") const {
        auto m = map_traces(stack, poly, columns, k, grid, kind, src);
        if (!m)
            throw std::runtime_error(m.error().reason);
        return std::move(m.value());
    }
};
const auto& tensor(const Mapping& m, size_t i = 0) {
    return m.materials.at(m.projection.material.at(i));
}
void bounds(const Mapping& m) {
    for (size_t i = 0; i < m.projection.material.size(); ++i) {
        double f = m.projection.fraction[i];
        check(f >= 0 && f <= 1, "invalid phi");
        for (double k : tensor(m, i))
            check(k > 0 && k >= 1 / (1 - f + f / 100) * (1 - 1e-12) &&
                      k <= (1 + 99 * f) * (1 + 1e-12),
                  "Wiener bounds");
    }
}
void fractions() {
    Board b;
    auto p = box(0, 0, 10, 10);
    append(p, box(3, 7, 7, 3));
    append(p, box(0, 0, 2, 2));
    b.layer(p);
    b.layer({"", {0, 3}, {0, 0, 10, 0, 0, 10}});
    b.grid = {{0, 2.5, 6, 10}, {0, 4, 10}, {0, .75, 1.5, 2}};
    auto m = b.run();
    bounds(m);
    double total = 0;
    for (size_t i = 0; i < 18; ++i) {
        auto x = i / 6, y = i / 3 % 2, z = i % 3;
        total += m.projection.fraction.at(i) * (b.grid.x[x + 1] - b.grid.x[x]) *
                 (b.grid.y[y + 1] - b.grid.y[y]) * (b.grid.z[z + 1] - b.grid.z[z]);
    }
    // Compare every cell, including the mixed z interval, against existing
    // native column integration in dense Morton order.
    auto a = copper_column_ref_phi(b.grid.x, b.grid.y, b.poly.layers[0], 1);
    auto c = copper_column_ref_phi(b.grid.x, b.grid.y, b.poly.layers[1], 1);
    for (unsigned x = 0; x < 3; ++x)
        for (unsigned y = 0; y < 2; ++y) {
            auto col = level0_dense(3, 2, x, y);
            auto id = (x * 2 + y) * 3;
            close(m.projection.fraction[id], a[col]);
            close(m.projection.fraction[id + 1], (a[col] + 2 * c[col]) / 3);
            close(m.projection.fraction[id + 2], c[col]);
        }
    close(total, 134);
    close(m.layer_volume.at(0), 84);
    close(m.layer_volume.at(1), 50);
    close(m.projection.fraction.at(6), 1 - 3. / 14);
    close(m.projection.fraction.at(11), 1.75 / 6);
    close(m.projection.fraction.at(17), 0);
    std::cout << "volume=" << total << " relative=" << std::abs(total - 134) / 134 << '\n';
    check(m.raw_sha256 == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "source hash");
    check(m.signature == b.run().signature && m.signature != b.run(Kind::diag3, "abcd").signature,
          "source invalidation");
    b.grid.x[1] = 2;
    check(m.signature != b.run().signature, "grid invalidation");
    auto cached = b.run();
    b.k["cu"] = 70;
    auto different = b.run();
    check(different.material_signature != cached.material_signature &&
              different.layout_signature == cached.layout_signature &&
              different.signature != cached.signature,
          "changed phase");
    check(m.materials != b.run().materials, "material invalidation");
    auto err = map_traces(b.stack, b.poly, b.columns, b.k, b.grid, Kind::inplane2_kz, "abc");
    check(!err && err.error().reason.find("UNSUPPORTED") != std::string::npos,
          "unsupported tensor");
    b.grid.x[1] = 0;
    check(!map_traces(b.stack, b.poly, b.columns, b.k, b.grid, Kind::diag3, "abc"), "zero width");
}
void connectivity() {
    Board b;
    auto slot = box(0, 2, 4, 8);
    append(slot, box(5, 2, 10, 8));
    b.layer(slot);
    auto m = b.run();
    bounds(m);
    check(m.direction_warning().empty(), "orthogonal warning");
    close(tensor(m)[0], 1 / (.46 + .54 / 100));
    check(m.projection.through[0] == 4, "slot creates bridge");
    b.poly.layers[0] = box(0, 2, 10, 8);
    b.poly.layers[0].name = "L1";
    auto t = b.run();
    close(tensor(t)[0], 60.4);
    close(tensor(t)[1], 1 / .406);
    auto s = b.run(Kind::scalar);
    bounds(s);
    close(tensor(s)[0], tensor(s)[2]);
    close(tensor(s)[1], tensor(s)[2]);
    Board mask;
    mask.layer(box(0, 0, 2, 10));
    mask.stack.layers[0].copper->role = "opening";
    auto opened = mask.run();
    close(opened.projection.fraction[0], 0);
    close(tensor(opened)[2], 20.8);
    check(!opened.projection.through[0], "soldermask fill counted as conductor");
    close(opened.projection.vertical_fraction[0], 0);
    close(opened.layer_volume[0], 0);
    auto mixed = mask;
    mixed.layer(box(0, 0, 10, 10));
    mixed.grid.z = {0, 2};
    auto covered = mixed.run();
    close(covered.projection.fraction[0], .5);
    close(covered.projection.vertical_fraction[0], 0);
    check(covered.projection.through[0] == 3, "opening certified a vertical metal path");
    close(tensor(covered)[2], 2 / (.8 + .2 / 100 + 1. / 100));
    mask.stack.layers[0].copper->orientation = "vertical";
    check(!map_traces(mask.stack, mask.poly, mask.columns, mask.k, mask.grid, Kind::diag3, "abc"),
          "vertical mask opening");
    Board native;
    native.layer(box(0, 0, 10, 10));
    native.layer(box(2, 2, 6, 6));
    native.layer(box(0, 0, 10, 10));
    native.stack.layers[1].copper->orientation = "vertical";
    native.grid.z = {0, 3};
    auto barrel = native.run();
    bounds(barrel);
    close(barrel.projection.vertical_fraction[0], .16);
    close(barrel.projection.fraction[0], .72);
    close(tensor(barrel)[2], 16 + .84 * 3 / 1.02);
    Board v;
    for (int i = 0; i < 5; ++i)
        v.layer();
    auto ring = box(1, 1, 5, 5);
    append(ring, box(2, 4, 4, 2));
    v.columns.push_back({Feature::via, "L4", "L2", "cu", ring});
    v.columns.push_back(v.columns.front());
    v.grid.z = {0, 1, 2, 3, 4, 5};
    auto r = v.run();
    bounds(r);
    for (size_t i = 0; i < 5; ++i) {
        bool inside = i > 0 && i < 4;
        close(r.projection.fraction[i], inside ? .12 : 0);
        close(tensor(r, i)[2], inside ? 12.88 : 1);
        check(bool(r.projection.through[i] & 4) == inside, "via span");
    }
    v.grid.z = {0, 2, 4, 5};
    auto blind = v.run();
    check(!(blind.projection.through[0] & 4), "blind via");
    close(tensor(blind)[2], 1 / (.94 + .06 / 100));
    v.columns = {{Feature::tsv, "L1", "L1", "cu", box(1, 1, 4, 4)},
                 {Feature::bump, "L2", "L2", "cu", box(4, 1, 7, 4)},
                 {Feature::ball, "L5", "L5", "solder", box(1, 1, 5, 5)}};
    auto shifted = v.run();
    close(tensor(shifted, 2)[2], 5.64);
    check(!(shifted.projection.through[0] & 4), "zero area contact");
    v.columns[1].section = box(3, 1, 6, 4);
    auto overlap = v.run();
    close(overlap.projection.vertical_fraction[0], .03);
    check(tensor(overlap)[2] > tensor(shifted)[2], "missing connection");
    // Diagonal contact between oppositely wound edges has zero area.
    v.columns[0].section = {"", {0, 3}, {0, 0, 10, 0, 0, 10}};
    v.columns[1].section = {"", {0, 3}, {10, 10, 0, 10, 10, 0}};
    v.grid.x = {0, 2.3, 10};
    auto touch = v.run();
    for (auto i : {0, 3})
        check(!(touch.projection.through[i] & 4), "shared sloping edge");
    v.columns[0].first = "missing";
    check(!map_traces(v.stack, v.poly, v.columns, v.k, v.grid, Kind::diag3, "abc"),
          "missing endpoint");
}
void snap_xy() {
    Board b;
    b.poly.dbu_m = 1e-9;
    b.grid = {{0, .0005, .001}, {0, .001}, {0, 1}};
    b.layer(box(500000, 200000, 1000000, 400000));
    for (size_t d = 0; d < 2; ++d) {
        auto m = b.run();
        close(m.projection.fraction[0], 0);
        close(tensor(m, 1)[d], 20.8);
        check(m.projection.through[1] == (4 | (1 << d)), "lost DBU-aligned channel");
        auto& axis = d ? b.grid.y : b.grid.x;
        axis[1] = std::nextafter(.0005, 0.);
        auto shifted = b.run();
        close(tensor(shifted, 1)[d], 20.8);
        check(m.projection_signature != shifted.projection_signature, "raw grid signature");
        axis[1] = .0005 - 1e-15;
        auto gap = b.run();
        check(!(gap.projection.through[1] & (1 << d)), "real sub-DBU boundary gap");
        axis[1] = .0005;
        std::swap(b.grid.x, b.grid.y);
        auto& xy = b.poly.layers.front().coordinates;
        for (size_t i = 0; i < xy.size(); i += 2)
            std::swap(xy[i], xy[i + 1]);
    }
    b.grid.x = {0, .0005, std::nextafter(.0005, .001), .001};
    check(!map_traces(b.stack, b.poly, b.columns, b.k, b.grid, Kind::diag3, "abc"),
          "collapsed DBU cell");
}
void snap_z() {
    Board b;
    for (double h : {.1, .2, .3}) {
        b.layer();
        b.stack.layers.back().thickness = h;
    }
    b.grid.z = {0, .1, .3, .6};
    b.columns = {{Feature::via, "L3", "L3", "cu", box(2, 2, 6, 7)}};
    auto m = b.run();
    close(tensor(m, 2)[2], 20.8);
    close(m.projection.vertical_fraction[2], .2);
    check(m.projection.through[2] == 4, "dielectric leaked into via");
    b.grid.z[2] = .3 - 1e-12;
    check(!(b.run().projection.through[2] & 4), "real dielectric overlap lost");

    // The third cell is dielectric above the via. No spurious parallel path.
    b.grid.z[2] = .3;
    b.columns.front().first = b.columns.front().last = "L2";
    auto upper = b.run();
    check(upper.projection.through[1] == 4 && !upper.projection.through[2], "via end");
    close(tensor(upper, 1)[2], 20.8);
    close(tensor(upper, 2)[2], 1);
    close(upper.projection.fraction[2], 0);
    b.grid.z = {0, .3, .1 + .2, .6};
    check(!map_traces(b.stack, b.poly, b.columns, b.k, b.grid, Kind::diag3, "abc"),
          "collapsed interface cell");
}
void shared_edges() {
    for (int height : {3, 5}) {
        for (int winding = 0; winding < 4; ++winding) {
            Board b;
            b.grid = {{0, .7, 1.3, 2.9, 5.11, 6.8, 7}, {0, .4, 1.7, 2.2, 2.93, 5}, {0, 2}};
            PolysetLayer lower{"", {0, 3}, {0, 0, 7, 0, 7, height}};
            PolysetLayer upper{"", {0, 3}, {0, 0, 7, height, 0, height}};
            auto reverse = [](PolysetLayer& p) {
                std::swap(p.coordinates[2], p.coordinates[4]);
                std::swap(p.coordinates[3], p.coordinates[5]);
            };
            if (winding & 1)
                reverse(lower);
            if (winding & 2)
                reverse(upper);
            b.layer(lower);
            b.layer(upper);
            auto m = b.run();
            for (size_t i = 0; i < m.projection.material.size(); ++i) {
                close(m.projection.vertical_fraction[i], 0);
                check(!(m.projection.through[i] & 4), "sloped contact reported through");
                const auto f = m.projection.fraction[i];
                close(tensor(m, i)[2], 1 / (1 - f + f / 100));
            }
            close(m.layer_volume[0], 3.5 * height);
            close(m.layer_volume[1], 3.5 * height);

            // In one layer, the same two features must tile without any gap.
            Board tiled;
            tiled.layer(lower);
            tiled.columns = {{Feature::via, "L1", "L1", "cu", upper}};
            tiled.grid.x = b.grid.x;
            tiled.grid.y = b.grid.y;
            tiled.grid.y.back() = height;
            auto solid = tiled.run();
            for (auto bits : solid.projection.through)
                check(bits == 7, "artificial gap along shared edge");
            for (auto flag : solid.projection.unconfirmed)
                check(!flag, "unconfirmed tiled cell");
        }
    }
    // A single straight strip integrated in many slabs must still be fully certified.
    Board strip;
    auto copper = box(0, 0, 1, 7);
    for (int x = 1; x < 80; ++x)
        append(copper, box(x, 0, x + 1, 7));
    strip.layer(copper);
    strip.grid = {{0, 80}, {0, 8}, {0, 1}};
    auto m = strip.run();
    close(m.projection.fraction[0], 7. / 8);
    check(m.projection.through[0] == 5 && !m.projection.unconfirmed[0],
          "unconfirmed segmented strip");
}
// Opposite sides of y = 3x/7. The diagonal runs from (7a,3a) to (7b,3b).
PolysetLayer triangle(int a, int b, bool lower) {
    return {"", {0, 3}, {7 * a, 3 * a, 7 * b, 3 * b, 7 * (lower ? b : a), 3 * (lower ? a : b)}};
}
void collinear(bool stacked) {
    auto run = [stacked](int a, int b, int c, int d, bool lower) {
        Board board;
        board.grid = {{3000001, 3001001}, {1285800, 1286000}, {0, stacked ? 2. : 1.}};
        board.layer(triangle(a, b, lower));
        auto other = triangle(c, d, !lower);
        if (stacked)
            board.layer(other);
        else
            board.columns = {{Feature::via, "L1", "L1", "cu", other}};
        return board.run();
    };
    for (bool lower : {true, false}) {
        // Equal endpoints, nested subsegment (T-junction), and partial overlap.
        for (auto [a, b] : {std::pair{0, 1000000}, {428500, 428800}, {428500, 1000100}}) {
            auto m = run(0, 1000000, a, b, lower);
            const auto& p = m.projection;
            std::cout << "second=[" << a << "," << b << "] lower=" << lower
                      << " through=" << +p.through[0] << " common=" << p.vertical_fraction[0]
                      << '\n';
            if (stacked) {
                check(!(p.through[0] & 4), "collinear edges created a vertical channel");
                close(p.vertical_fraction[0], 0);
                close(tensor(m)[2], 1 / (.5 + .5 / 100));
            } else {
                check(p.through[0] == 7, "collinear edges broke a straight channel");
                check(!p.unconfirmed[0], "tiled copper marked unconfirmed");
                close(p.fraction[0], 1);
            }
        }
        // The supporting line is the same but the segments are disjoint.
        auto separated = run(0, 428630, 428640, 1000000, lower);
        check(!(separated.projection.through[0] & (stacked ? 4 : 1)), "bridged disjoint edges");
    }
}
void junction_strip() {
    // Two short edges meet a reversed long edge inside a 20% strip.
    // Moving the short edges one DBU to the right opens a real gap.
    for (int dx : {0, 1}) {
        Board strip;
        strip.grid = {{0, 1000}, {0, 1000}, {0, 1}};
        PolysetLayer left{"", {0, 4}, {0, 0, 100, 0, 800, 200, 0, 200}};
        PolysetLayer right{"", {0, 4}, {100 + dx, 0, 1000, 0, 1000, 80, 380 + dx, 80}};
        append(right, {"", {0, 4}, {380 + dx, 80, 1000, 80, 1000, 200, 800 + dx, 200}});
        strip.layer(left);
        strip.columns = {{Feature::via, "L1", "L1", "cu", right}};
        auto m = strip.run();
        std::cout << "gap_dbu=" << dx << " kx=" << tensor(m)[0] << '\n';
        close(m.projection.fraction[0], .2 * (1000 - dx) / 1000);
        if (!dx)
            close(tensor(m)[0], 20.8);
        check(m.projection.through[0] == (dx ? 4 : 5), "T-junction strip connectivity");
    }
}
void channel_floor() {
    Board b;
    b.layer(box(0, 0, 10, 1));
    b.k["cu"] = 1e9;
    constexpr double thin = 8 * std::numeric_limits<long double>::epsilon();
    b.grid.y = {0, 1 / thin};
    auto tiny = b.run();
    close(tiny.projection.fraction[0], thin);
    close(tiny.projection.vertical_fraction[0], 0);
    check(!tiny.projection.through[0], "unresolved parallel area");
    check(tiny.projection.unconfirmed[0], "unresolved copper must remain visible");
    close(tensor(tiny)[0], 1);
    close(tensor(tiny)[2], 1);
    b.grid.y = {0, 1e12};
    auto resolved = b.run();
    check(resolved.projection.through[0] == 5, "lost resolved thin channel");
    close(resolved.projection.vertical_fraction[0], 1e-12);
    close(tensor(resolved)[0], 1.001 - 1e-12);
}
void direction() {
    for (int sign : {1, -1}) {
        Board b;
        PolysetLayer p{"", {0, 4}, {0, 0, 2, 0, 10, 8, 10, 10}};
        if (sign < 0)
            for (size_t j = 1; j < p.coordinates.size(); j += 2)
                p.coordinates[j] = 10 - p.coordinates[j];
        b.layer(p);
        b.grid.x = {0, 5, 10, 11};
        auto m = b.run();
        bounds(m);
        check(m.direction_count == 2 && m.projection.direction[0] && m.projection.direction[1] &&
                  !m.projection.direction[2],
              "oblique coverage");
        close(m.layer_volume[0], 18);
        check(m.direction_warning().find("方向性未表达") != std::string_view::npos,
              "missing directional limitation");
        std::cout << 45 * sign << " " << m.direction_warning() << " " << m.direction_count << '\n';
    }
}
// Independent cell-centred finite-volume reference. Unit depth, unit temperature
// drop between left/right faces, insulated sides. Explicitly resolve two wires
// and their break on nested grids. Only the oblique edges use a staircase.
enum class Pattern { along, across, gap, plus, minus };
bool wire(Pattern p, int x, int y, int n) {
    if (p == Pattern::across)
        std::swap(x, y);
    if (p == Pattern::plus || p == Pattern::minus) {
        if (p == Pattern::minus)
            y = n - 1 - y;
        return std::abs(x - y) * 10 < n;
    }
    if (p == Pattern::gap && x * 10 >= 4 * n && x * 10 < 6 * n)
        return false;
    return (y * 10 >= n && y * 10 < 3 * n) || (y * 10 >= 6 * n && y * 10 < 8 * n);
}
double fine(Pattern p, int n, const Mapping* grid = nullptr) {
    using Field = std::vector<double>;
    int size = n * n;
    Field diag(size), gx(size), gy(size), u(size), r(size), d(size), q(size);
    auto k = [&](int i, int axis = 0) {
        if (grid)
            return tensor(*grid, (i % n) * n + i / n)[axis];
        return wire(p, i % n, i / n, n) ? 100. : 1.;
    };
    auto connect = [&](int i, int j) {
        int axis = (j - i == n);
        double g = 2 / (1 / k(i, axis) + 1 / k(j, axis));
        diag[i] += g;
        diag[j] += g;
        return g;
    };
    for (int i = 0; i < size; ++i) {
        if (i % n != n - 1)
            gx[i] = connect(i, i + 1);
        if (i + n < size)
            gy[i] = connect(i, i + n);
        if (i % n == 0 || i % n == n - 1)
            diag[i] += 2 * k(i);
        if (i % n == 0)
            r[i] = 2 * k(i);
        d[i] = r[i] / diag[i];
    }
    auto dot = [](const Field& a, const Field& b) {
        return std::inner_product(a.begin(), a.end(), b.begin(), 0.);
    };
    double rho = dot(r, d), start = rho;
    for (int step = 0; rho > start * 1e-26; ++step) {
        check(step < 20 * n, "fine CG convergence");
        for (int i = 0; i < size; ++i) {
            q[i] = diag[i] * d[i];
            if (i > 0)
                q[i] -= gx[i - 1] * d[i - 1];
            if (i + 1 < size)
                q[i] -= gx[i] * d[i + 1];
            if (i >= n)
                q[i] -= gy[i - n] * d[i - n];
            if (i + n < size)
                q[i] -= gy[i] * d[i + n];
        }
        const auto alpha = rho / dot(d, q);
        double next = 0;
        for (int i = 0; i < size; ++i) {
            u[i] += alpha * d[i];
            r[i] -= alpha * q[i];
            next += r[i] * r[i] / diag[i];
        }
        for (int i = 0; i < size; ++i)
            d[i] = r[i] / diag[i] + next / rho * d[i];
        rho = next;
    }
    double heat = 0;
    for (int i = n - 1; i < size; i += n)
        heat += 2 * k(i) * u[i];
    check(heat > 0 && std::isfinite(heat), "reference heat");
    return 1 / heat;
}
void reference() {
    double intact = 0;
    for (auto p : {Pattern::along, Pattern::across, Pattern::gap, Pattern::plus, Pattern::minus}) {
        Board b;
        auto shape = box(0, 1, 10, 3);
        append(shape, box(0, 6, 10, 8));
        if (p == Pattern::across)
            for (size_t i = 0; i < shape.coordinates.size(); i += 2)
                std::swap(shape.coordinates[i], shape.coordinates[i + 1]);
        if (p == Pattern::gap) {
            shape = box(0, 1, 4, 3);
            append(shape, box(6, 1, 10, 3));
            append(shape, box(0, 6, 4, 8));
            append(shape, box(6, 6, 10, 8));
        }
        if (p == Pattern::plus || p == Pattern::minus) {
            shape = {"", {0, 6}, {0, 0, 1, 0, 10, 9, 10, 10, 9, 10, 0, 1}};
            if (p == Pattern::minus)
                for (size_t i = 1; i < shape.coordinates.size(); i += 2)
                    shape.coordinates[i] = 10 - shape.coordinates[i];
        }
        b.layer(shape);
        auto m = b.run();
        bounds(m);
        double mapped = 1 / tensor(m)[0], coarse = fine(p, 40), mid = fine(p, 80),
               ref = fine(p, 160);
        b.grid.x.clear();
        for (int i = 0; i <= 20; ++i)
            b.grid.x.push_back(i * .5);
        b.grid.y = b.grid.x;
        auto refined = b.run();
        bounds(refined);
        double r20 = fine(p, 20, &refined);
        if (p == Pattern::gap) {
            check(std::abs(r20 - ref) < std::abs(mapped - ref), "resolved gap");
            std::cout << "gap relative20_percent=" << std::setprecision(12)
                      << 100 * (r20 / ref - 1);
        }
        std::cout << " R_map20=" << std::setprecision(12) << r20 << " " << std::setprecision(12)
                  << "pattern=" << static_cast<int>(p) << " R_map=" << mapped << " R40=" << coarse
                  << " R80=" << mid << " R160=" << ref << " relative=" << (mapped / ref - 1)
                  << '\n';
        if (p == Pattern::along || p == Pattern::across)
            check(std::abs(mapped / ref - 1) < 1e-8, "straight wires");
        if (p == Pattern::along)
            intact = ref;
        if (p == Pattern::gap)
            check(ref > intact && mapped > intact && std::abs(mid - ref) < std::abs(coarse - mid),
                  "gap direction or refinement");
    }
}
void million() {
    Board b;
    b.grid.x.clear();
    b.grid.y.clear();
    b.grid.z.clear();
    for (int i = 0; i <= 500; ++i)
        b.grid.x.push_back(i);
    for (int i = 0; i <= 200; ++i)
        b.grid.y.push_back(i);
    for (int i = 0; i <= 10; ++i)
        b.grid.z.push_back(i);
    b.poly.dbu_m = .125;
    for (int l = 0; l < 10; ++l) {
        auto p = box(0, 0, 4000, 2 + l % 4);
        for (int j = 1; j < 200; ++j)
            append(p, box(0, j * 8, 4000, j * 8 + 2 + (l + j) % 4));
        b.layer(p);
    }
    for (int j = 0; j < 200; ++j) {
        int x = 8 * (j * 37 % 500);
        b.columns.push_back(
            {Feature::tsv, "L3", "L8", "cu", box(x + 1, 8 * j + 6, x + 5, 8 * j + 7)});
    }
    auto m = b.run();
    bounds(m);
    check(m.projection.material.size() == 1000000, "cell count");
    for (size_t i = 0; i < 10; ++i)
        close(m.layer_volume.at(i), 43750 + (i >= 2 && i < 8 ? 12.5 : 0));
    std::cout << "cells=" << m.projection.material.size() << " materials=" << m.materials.size()
              << " signature=" << m.signature << '\n';
}
} // namespace
int main(int argc, char** argv) try {
    check(argc == 2, "case required");
    std::string_view c = argv[1];
    if (c == "fractions")
        fractions();
    else if (c == "connectivity")
        connectivity();
    else if (c == "snap_xy")
        snap_xy();
    else if (c == "snap_z")
        snap_z();
    else if (c == "shared_edges")
        shared_edges();
    else if (c == "collinear_z")
        collinear(true);
    else if (c == "collinear_xy") {
        collinear(false);
        junction_strip();
    } else if (c == "channel_floor")
        channel_floor();
    else if (c == "direction")
        direction();
    else if (c == "reference")
        reference();
    else if (c == "million")
        million();
    else
        throw std::runtime_error("unknown case");
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
