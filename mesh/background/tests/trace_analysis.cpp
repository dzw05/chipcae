#include "chipcae/mesh/background/trace_analysis.hpp"

#include <cmath>
#include <iostream>
#include <sstream>
#include <stdexcept>

using namespace chipcae::mesh;
using namespace chipcae::mesh::trace;
namespace {
void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
void close(double got, double expected) {
    check(std::isfinite(got) && std::abs(got - expected) <= 1e-12 * std::abs(expected),
          "relative error > 1e-12");
}
PolysetLayer shape(std::initializer_list<std::array<int, 4>> boxes) {
    PolysetLayer p{"L", {0}, {}};
    for (auto [a, b, c, d] : boxes) {
        p.coordinates.insert(p.coordinates.end(), {a, b, c, b, c, d, a, d});
        p.ring_offsets.push_back(p.ring_offsets.back() + 4);
    }
    return p;
}
struct Sample {
    PolysetLayer copper;
    Grid grid{{0, 10}, {0, 10}, {0, 1}};
    Analysis run(bool correct = false, Kind kind = Kind::diag3) const {
        StackModel stack;
        auto& layer = stack.layers.emplace_back();
        layer.name = "L";
        layer.thickness = 1;
        layer.material = "base";
        layer.copper = CopperSpec{"cu", {}, CopperPolygons{"", "L"}};
        auto result = analyze_traces(
            stack, {1, {copper}}, {}, {{"cu", 100}, {"base", 1}}, grid, kind, "layout", correct);
        if (!result)
            throw std::runtime_error(result.error().reason);
        return std::move(result.value());
    }
};
double k(const Analysis& a, size_t d) {
    return a.mapping.materials.at(a.mapping.projection.material.at(0))[d];
}
void gaps() {
    Sample s{shape({{0, 1, 4, 3}, {6, 1, 10, 3}, {0, 6, 4, 8}, {6, 6, 10, 8}})};
    for (size_t d = 0; d < 2; ++d) {
        auto original = s.run(), fixed = s.run(true);
        const auto& r = fixed.refinement.at(0);
        check(r.axes & (1 << d), "missing gap axis");
        check(!r.warning().empty(), "gap escalation missing");
        close(fixed.mapping.layer_volume.at(0), 32);
        close(1 / k(original, d), .6832);
        close(k(fixed, d), .4 / .208 + .6);
        close(k(fixed, 2), k(original, 2));
        check(fixed.mapping.signature != original.mapping.signature, "correction not versioned");
        check(fixed.mapping.projection.through.at(0) == 4, "gap bridged");
        std::cout << "axis=" << d << " R=" << 1 / k(original, d) << " R_strip=" << 1 / k(fixed, d)
                  << " suggested_level=" << +r.level << " " << r.warning() << '\n';
        for (size_t i = 0; i < s.copper.coordinates.size(); i += 2)
            std::swap(s.copper.coordinates[i], s.copper.coordinates[i + 1]);
    }
    s.copper = shape({{0, 0, 10, 10}, {4, 8, 5, 2}});
    s.grid.x = {0, 3, 7, 10};
    auto hole = s.run(true);
    close(hole.mapping.layer_volume.at(0), 94);
    check(!hole.refinement.at(0).axes && hole.refinement.at(1).axes && !hole.refinement.at(2).axes,
          "negative ring localisation");
    s.grid.x = {0, 4.5, 10};
    auto split = s.run(true);
    check((split.refinement.at(0).axes & 1) && (split.refinement.at(1).axes & 1),
          "gap on grid face");
    s.copper = shape({{0, 0, 4, 10}, {5, 0, 10, 10}});
    auto seam = s.run();
    for (const auto r : seam.refinement)
        check(r.axes == 1, "full slot straddling face");
    s.grid.x = {0, 4, 10};
    auto aligned = s.run(true);
    check(!aligned.refinement.at(0).axes && aligned.refinement.at(1).axes == 1,
          "gap starts exactly at grid face");
    s.grid.x = {0, 10};
    s.copper = shape({{0, 2, 4, 8}, {5, 2, 10, 8}});
    auto narrower = s.run().refinement.at(0);
    check(narrower.axes & 1, "narrower gap");
    std::cout << "narrower gap suggested_level=" << +narrower.level << '\n';
    s.copper = shape({{0, 2, 6, 8}, {5, 2, 10, 8}});
    check(!s.run().refinement.at(0).axes, "overlapping copper");
    s.copper = shape({{0, 1, 10, 3}, {0, 6, 10, 8}});
    close(k(s.run(true), 0), 40.6);
    s.grid.x = {0, 1e9};
    s.copper = shape({{0, 0, 500000000, 10}, {500000001, 0, 1000000000, 10}});
    auto narrow = s.run(true);
    check(!(narrow.mapping.projection.through[0] & 1), "narrow gap bridged");
    close(narrow.mapping.layer_volume.at(0), 9999999990.);
    close(k(narrow, 0), 1 / (1e-9 + .999999999 / 100));
    // Even one interval across this gap would exceed the representable level.
    s.grid.x = {-2e9, 2e9};
    s.copper = shape({{-2000000000, 0, 0, 10}, {1, 0, 2000000000, 10}});
    check(s.run().refinement.at(0).level == 255, "subdivision overflow must request local solve");
}
void oblique() {
    for (int sign : {1, -1}) {
        Sample s{{"L", {0, 6}, {0, 0, 1, 0, 10, 9, 10, 10, 9, 10, 0, 1}}};
        if (sign < 0)
            for (size_t i = 1; i < s.copper.coordinates.size(); i += 2)
                s.copper.coordinates[i] = 10 - s.copper.coordinates[i];
        auto a = s.run(true);
        close(a.mapping.layer_volume.at(0), 19);
        check(a.mapping.projection.through.at(0) == 4 && a.mapping.direction_count == 1,
              "unproven x/y channel");
        check(!a.refinement.at(0).axes, "continuous diagonal flagged as broken");
        const auto& t = a.candidates.at(0);
        close(t.xx, t.yy);
        close(t.xx + sign * t.xy, 19.81);
        close(t.xx - sign * t.xy, 1 / .8119);
        close(t.kz, k(a, 2));
        close(k(a, 0), 1 / .8119);
        std::cout << "angle=" << sign * 45 << " qy(diag3)=0 qy(candidate)=" << -t.xy << "\n";
        s.grid.x = {0, 4, 10};
        auto parts = s.run();
        std::ostringstream archive;
        check(bool(write_field(archive, parts)), "oblique archive");
        std::istringstream stream(archive.str());
        auto imported = read_field(stream);
        check(imported && imported.value().direction == std::vector<std::uint8_t>{1, 1} &&
                  imported.value().kind == Kind::diag3,
              "v1 warning lost or candidate exported");
        for (size_t i : {0, 1}) {
            const auto& local = parts.candidates.at(i);
            close(local.xx, local.yy);
            check(sign * local.xy > 0, "physical slope on rectangular cell");
        }
    }
    Sample broken{{"L", {0, 4, 8}, {0, 0, 1, 0, 4, 3, 4, 4, 6, 6, 7, 6, 10, 9, 10, 10}}};
    auto a = broken.run(true);
    check(a.candidates.empty() && a.mapping.direction_count &&
              a.mapping.projection.through.at(0) == 4,
          "broken diagonal upgraded to conductor");
}
void stack_check() {
    StackModel stack;
    Polyset poly{1, {shape({{0, 1, 4, 3}, {6, 1, 10, 3}}), shape({{0, 6, 10, 8}})}};
    for (auto& layer : poly.layers) {
        auto& l = stack.layers.emplace_back();
        l.name = layer.name = "L" + std::to_string(stack.layers.size());
        l.material = "base";
        l.thickness = 1;
        l.copper = CopperSpec{"cu", {}, CopperPolygons{"", l.name}};
    }
    auto run = [&](Kind kind, bool correct) {
        return analyze_traces(stack,
                              poly,
                              {},
                              {{"base", 1}, {"cu", 100}},
                              {{0, 10}, {0, 10}, {0, 2}},
                              kind,
                              "mixed z",
                              correct);
    };
    auto a = run(Kind::diag3, true);
    check(a && a.value().refinement.at(0).axes == 1, "lost gap in a mixed z slice");
    const auto& m = a.value().mapping;
    check(m.projection.through.at(0) == 1, "disjoint layers joined in z");
    close(m.projection.vertical_fraction.at(0), 0);
    close(k(a.value(), 0), (.2 / .208 + .8 + 20.8) / 2);
    close(k(a.value(), 2), 1 / (.82 + .18 / 100));
    close(m.layer_volume.at(0), 16);
    close(m.layer_volume.at(1), 20);
    check(!run(Kind::scalar, true), "scalar strip correction accepted");
    for (bool correct : {true, false}) {
        auto bad = run(Kind::inplane2_kz, correct);
        check(!bad && bad.error().reason.find("UNSUPPORTED") != std::string::npos, "v1 kind guard");
    }
}
void exchange() {
    for (auto kind : {Kind::diag3, Kind::scalar}) {
        Sample s{shape({{0, 1, 4, 3}, {6, 1, 10, 3}}), {{0, 8, 10}, {0, 5, 10}, {0, .2, 1}}};
        auto a = s.run(kind == Kind::diag3, kind);
        std::ostringstream prefix;
        check(bool(write_n1_mapping(prefix, a.mapping)), "N1 export");
        std::istringstream n1(prefix.str());
        std::string tensor;
        size_t nx, ny, nz, nm;
        check(bool(n1 >> nx >> ny >> nz) && nx == 2 && ny == 2 && nz == 2, "N1 counts");
        double value;
        for (double expected : {0., 8., 10., 0., 5., 10., 0., .2, 1.}) {
            check(bool(n1 >> value), "N1 faces");
            close(value, expected);
        }
        check(bool(n1 >> tensor >> nm) && tensor == (kind == Kind::diag3 ? "diag3" : "scalar") &&
                  nm == a.mapping.materials.size(),
              "N1 kind");
        for (const auto& row : a.mapping.materials)
            for (double v : row) {
                check(bool(n1 >> value), "N1 table");
                close(value, v);
            }
        size_t index;
        for (auto id : a.mapping.projection.material)
            check(bool(n1 >> index) && index == id, "N1 index");
        for (int i = 0; i < 9; ++i)
            check(bool(n1 >> index) && !index, "N1 warnings");
        check(!(n1 >> tensor), "N1 prefix must end before BCs");
        std::ostringstream file;
        check(bool(write_field(file, a)), "write");
        auto bytes = file.str();
        std::istringstream input(bytes);
        auto result = read_field(input);
        check(bool(result), "read");
        const auto& field = result.value();
        check(field.kind == kind && field.material == a.mapping.projection.material &&
                  field.materials == a.mapping.materials && field.signature == a.mapping.signature,
              "material table roundtrip");
        close(field.grid.z.at(1), .2);
        check(field.refinement.at(0).axes && field.refinement.at(1).axes &&
                  !field.refinement.at(2).axes,
              "z-fastest diagnostics");
        for (auto bad :
             {bytes.substr(0, bytes.size() / 2), bytes + "extra", std::string("unsupported")}) {
            std::istringstream invalid(bad);
            check(!read_field(invalid), "invalid file accepted");
        }
        for (auto [from, to] :
             {std::pair{"trace_field/1", "trace_field/2"},
              std::pair{"cc_struct_tpfa/1", "other"},
              std::pair{kind == Kind::diag3 ? "diag3" : "scalar", "inplane2_kz"}}) {
            auto malformed = bytes;
            malformed.replace(malformed.find(from), std::string_view(from).size(), to);
            std::istringstream invalid(malformed);
            check(!read_field(invalid), "unsupported version or tensor accepted");
        }
        a.mapping.projection.material[0] = 999;
        std::ostringstream invalid;
        check(!write_field(invalid, a), "bad id written");
    }
}
} // namespace
int main(int argc, char** argv) try {
    check(argc == 2, "missing case");
    std::string_view name = argv[1];
    if (name == "gaps") {
        gaps();
        stack_check();
    } else if (name == "oblique")
        oblique();
    else if (name == "exchange")
        exchange();
    else
        throw std::runtime_error("unknown case");
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
