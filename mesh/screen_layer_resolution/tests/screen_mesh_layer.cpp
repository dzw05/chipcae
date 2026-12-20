#include "reference.hpp"
#include "vectors.hpp"

#include <Kokkos_Core.hpp>
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>
#if defined(__linux__) || defined(__APPLE__)
#include <sys/resource.h>
#endif

namespace {
namespace api = chipcae::mesh::screen_layer_resolution::v1;
using api::Expected;
void check(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}
template <class T>
T need(Expected<T> result) {
    if (const auto* e = std::get_if<api::Error>(&result))
        throw std::runtime_error(e->path + ": " + e->reason);
    return std::get<T>(std::move(result));
}
// Only exact synthetic binary coordinates and nonphysical f8 serialization use bit equality.
bool bits(double a, double b) {
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}
void exact(double actual, double expected, const std::string& what) {
    check(bits(actual, expected), what + ": exact synthetic binary value differs");
}
void near(double actual, double expected, double tolerance, const std::string& what) {
    check(std::isfinite(actual) && std::abs(actual - expected) <= tolerance, what);
}
struct Case {
    std::string name;
    std::function<void()> body;
};
std::vector<Case> cases;
void add(std::string name, std::function<void()> body) {
    cases.push_back({std::move(name), std::move(body)});
}
void invalid(std::string name, std::function<void(api::Input&)> mutate, std::string path) {
    add("reject/" + name, [mutate, path] {
        auto p = reference::pair();
        mutate(p);
        auto result = api::build_layers(p);
        const auto* e = std::get_if<api::Error>(&result);
        check(e != nullptr, "invalid input accepted");
        check(e->path == path && !e->reason.empty() &&
                  e->reason.find("NOT_IMPLEMENTED") == std::string::npos,
              "expected located input rejection at " + path + ", got " + e->path + ": " +
                  e->reason);
    });
}
const api::Evidence&
evidence(const api::Audit& a, const std::string& id, const std::string& object) {
    const api::Evidence* found = nullptr;
    for (const auto& e : a.items)
        if (e.check == id && e.object == object) {
            check(found == nullptr, "duplicate evidence key");
            found = &e;
        }
    check(found != nullptr, "missing evidence " + id + "/" + object);
    check(!found->source.empty(), "missing criterion provenance");
    return *found;
}
void unverified(const api::Evidence& e) {
    check(e.status == "UNVERIFIED" && !e.reason.empty(), "unsigned criterion counted as passed");
}
void no_eligibility(const api::Audit& a) {
    check(!a.eligible && !a.dispatch_allowed, "missing signed method lock must block dispatch");
}
void powers(const api::Mesh& m, const api::Interfaces& faces, const api::Solution& s) {
    check(s.powers.size() == faces.faces.size(), "missing raw subface power record");
    std::set<std::size_t> seen;
    for (const auto& p : s.powers) {
        check(p.subface < faces.faces.size() && seen.insert(p.subface).second, "bad power key");
        const auto& f = faces.faces[p.subface];
        check(f.lower < s.temperature_K.size() && f.upper < s.temperature_K.size(),
              "power cell id");
        const auto& lo = m.layers.at(f.layer);
        const auto& hi = m.layers.at(f.layer + 1);
        auto conductivity = [&](const std::string& id) {
            for (const auto& material : m.input.materials)
                if (material.id == id)
                    return material.k[2];
            throw std::runtime_error("unresolved test material");
        };
        const double gl = f.area * conductivity(lo.material) / ((lo.z_hi - lo.z_lo) / 2);
        const double gh = f.area * conductivity(hi.material) / ((hi.z_hi - hi.z_lo) / 2);
        const double ql = gl * (s.temperature_K[f.lower] - p.face_K);
        const double qh = gh * (s.temperature_K[f.upper] - p.face_K);
        check(std::isfinite(ql) && std::isfinite(qh) && std::abs(ql + qh) < 1e-8,
              "independent half-cell powers fail strict jump gate");
        check(std::abs(p.lower_W - ql) < 1e-8 && std::abs(p.upper_W - qh) < 1e-8,
              "raw powers disagree with independently recovered sides");
        check(std::abs(p.g_lower - gl) < 1e-8 && std::abs(p.g_upper - gh) < 1e-8,
              "wrong half-cell conductivity");
    }
}
template <std::size_t N>
void geometry(const api::Input& input, const std::array<fixtures::Face, N>& expected) {
    const auto mesh = need(api::build_layers(input));
    const auto interfaces = need(api::build_interfaces(mesh));
    check(interfaces.faces.size() == N, "subface count differs from rational oracle");
    std::set<std::tuple<std::size_t, std::size_t, std::size_t>> keys;
    double area = 0;
    for (std::size_t n = 0; n < N; ++n) {
        const auto& f = interfaces.faces[n];
        const auto& e = expected[n];
        check(f.layer == 0 && f.lower == e.lower && f.upper == e.upper, "subface pair/order");
        check(keys.insert({f.layer, f.lower, f.upper}).second, "duplicate subface key");
        check(f.lower_parent == e.lower && f.upper_parent == e.upper, "parent face identity");
        for (std::size_t d = 0; d < 4; ++d)
            exact(f.rect[d], e.rect[d], "overlap rectangle");
        exact(f.area, e.area, "overlap area");
        exact(f.center[0], (e.rect[0] + e.rect[2]) / 2, "centroid x");
        exact(f.center[1], (e.rect[1] + e.rect[3]) / 2, "centroid y");
        exact(f.center[2], .5, "interface height");
        check(f.normal == std::array<double, 3>{0, 0, 1}, "fixed interface direction");
        area += f.area;
        for (std::size_t previous = 0; previous < n; ++previous) {
            const auto& r = interfaces.faces[previous].rect;
            check(std::min(r[2], f.rect[2]) <= std::max(r[0], f.rect[0]) ||
                      std::min(r[3], f.rect[3]) <= std::max(r[1], f.rect[1]),
                  "positive overlap counted twice");
        }
    }
    exact(area, 1, "complete interface area");
    check(interfaces.by_parent.size() == mesh.cells, "parent reverse table shape");
    for (std::size_t parent = 0; parent < mesh.cells; ++parent) {
        std::vector<std::size_t> wanted;
        for (std::size_t n = 0; n < N; ++n)
            if (expected[n].lower == parent || expected[n].upper == parent)
                wanted.push_back(n);
        check(interfaces.by_parent[parent] == wanted, "coarse/fine parent reverse incidence");
    }
    const auto again = need(api::build_interfaces(mesh));
    check(again.by_parent == interfaces.by_parent && again.faces.size() == N,
          "nondeterministic incidence");
    for (std::size_t n = 0; n < N; ++n) {
        check(again.faces[n].lower == expected[n].lower &&
                  again.faces[n].upper == expected[n].upper,
              "nondeterministic connection order");
        for (std::size_t d = 0; d < 4; ++d)
            exact(again.faces[n].rect[d], expected[n].rect[d], "repeat geometry");
    }
}
void geometry_cases() {
    add("geometry/rounded_thirds", [] {
        api::Input p;
        p.layers = {{"a", "m", 1, 1.0 / 3, 1.0 / 3}};
        const auto m = need(api::build_layers(p));
        check(m.cells == 9, "rounded terminal edge created extra cells");
        for (std::size_t i = 0; i < 3; ++i)
            check(m.layers[0].x_edges[i + 1] > m.layers[0].x_edges[i], "nonpositive rounded cell");
    });

    add("geometry/ratio1", [] { geometry(reference::pair(1, 1, 1), fixtures::ratio1); });
    add("geometry/ratio2", [] { geometry(reference::pair(), fixtures::ratio2); });
    add("geometry/ratio4", [] { geometry(reference::pair(1, .25, .25), fixtures::ratio4); });
    add("geometry/nonintegral_remainder",
        [] { geometry(reference::pair(.5, .375, 1), fixtures::remainder); });
    add("geometry/non_square", [] {
        auto p = reference::pair();
        p.height = 1.5;
        p.layers = {{"a", "m", .5, .5, .5}};
        const auto m = need(api::build_layers(p));
        check(m.layers.size() == 1 && m.cells == 6, "non-square shape");
        const auto& l = m.layers[0];
        check(l.nx == 2 && l.ny == 3 && need(api::local_index(l, 1, 2)) == 5, "j*nx+i indexing");
        check(std::holds_alternative<api::Error>(api::local_index(l, 2, 0)),
              "out-of-range x accepted");
        check(std::holds_alternative<api::Error>(api::local_index(l, 0, 3)),
              "out-of-range y accepted");
    });
    for (const auto row : fixtures::indices)
        add("index/handoff_" + std::to_string(row.v3), [row] {
            check(need(api::adapt_index(row.i, row.j, row.k, 2, 3, 4)) == row.v3,
                  "handoff v3 index adaptation");
            api::LayerGrid l;
            l.nx = 2;
            l.ny = 3;
            check(need(api::local_index(l, row.i, row.j)) == row.v3 / 4,
                  "layer-local versus frozen 3D index");
        });
    add("geometry/order_thin_case_sensitive", [] {
        auto p = reference::pair();
        p.materials = {{"z", {1, 1, 1}}, {"A", {2, 2, 2}}, {"a", {3, 3, 3}}};
        p.layers = {{"z", "a", .5, 1, 1}, {"A", "A", 0x1p-30, .5, .5}, {"a", "z", .25, 1, 1}};
        const auto m = need(api::build_layers(p));
        check(m.layers.size() == 3 && m.cells == 6, "thin layer merged");
        check(m.layers[0].id == "z" && m.layers[1].id == "A" && m.layers[2].id == "a",
              "layer order/case changed");
        check(m.input.materials[0].id == "A" && m.input.materials[1].id == "a" &&
                  m.input.materials[2].id == "z",
              "unordered material keys must have UTF-8 order");
        exact(m.layers[1].z_lo, .5, "continuous lower boundary");
        exact(m.layers[1].z_hi, .5 + 0x1p-30, "thin thermal thickness");
        exact(m.layers[2].z_lo, .5 + 0x1p-30, "continuous upper boundary");
        check(m.layers[0].offset == 0 && m.layers[1].offset == 1 && m.layers[2].offset == 5,
              "layer-contiguous global ids");
    });
    add("geometry/zero_power_empty_spots_selection", [] {
        const auto m = need(api::build_layers(reference::pair()));
        const auto f = need(api::build_interfaces(m));
        api::ThermalInput t;
        t.ambient_K = 300;
        t.source_W.assign(m.cells, 0);
        const auto r = need(api::solve_candidate(m, f, t));
        check(r.temperature_K.size() == 5 && f.faces.size() == 4, "zero input removed geometry");
        for (double value : r.temperature_K)
            near(value, 300, 1e-6, "zero source equilibrium");
    });
}
void rejection_cases() {
    invalid("empty_layers", [](auto& p) { p.layers.clear(); }, "layers");
    invalid("missing_materials", [](auto& p) { p.materials.clear(); }, "materials");
    invalid(
        "missing_reference",
        [](auto& p) { p.layers[1].material = "absent"; },
        "layers[1].material");
    invalid(
        "case_sensitive_reference",
        [](auto& p) { p.layers[1].material = "M"; },
        "layers[1].material");
    invalid("duplicate_layer", [](auto& p) { p.layers[1].id = "lower"; }, "layers[1].id");
    invalid(
        "duplicate_material",
        [](auto& p) { p.materials.push_back(p.materials[0]); },
        "materials[1].id");
    invalid("empty_identity", [](auto& p) { p.layers[0].id.clear(); }, "layers[0].id");
    invalid("enum_spelling", [](auto& p) { p.contact = "None"; }, "contact");
    invalid("unknown_contact", [](auto& p) { p.contact = "nonzero_undefined"; }, "contact");
    for (const auto& [name, value] : std::vector<std::pair<std::string, double>>{
             {"zero", 0},
             {"negative", -1},
             {"nan", std::numeric_limits<double>::quiet_NaN()},
             {"infinity", std::numeric_limits<double>::infinity()}}) {
        invalid("width_" + name, [value](auto& p) { p.width = value; }, "width");
        invalid("height_" + name, [value](auto& p) { p.height = value; }, "height");
        invalid(
            "thickness_" + name,
            [value](auto& p) { p.layers[0].thickness = value; },
            "layers[0].thickness");
        invalid("dx_" + name, [value](auto& p) { p.layers[0].dx = value; }, "layers[0].dx");
        invalid("dy_" + name, [value](auto& p) { p.layers[0].dy = value; }, "layers[0].dy");
        for (std::size_t d = 0; d < 3; ++d)
            invalid(
                "k" + std::to_string(d) + "_" + name,
                [value, d](auto& p) { p.materials[0].k[d] = value; },
                "materials[0].k[" + std::to_string(d) + "]");
    }
    invalid(
        "cell_volume_underflow",
        [](auto& p) {
            p.width = 1e-180;
            p.height = 1e-180;
        },
        "layers[0].volume");
    invalid("axis_count_overflow", [](auto& p) { p.layers[0].dx = 1e-300; }, "layers[0].count");
    invalid(
        "count_product_overflow",
        [](auto& p) {
            p.layers[0].dx = 0x1p-40;
            p.layers[0].dy = 0x1p-40;
        },
        "layers[0].count");
    invalid(
        "allocation_bytes_overflow", [](auto& p) { p.layers[0].dx = 0x1p-61; }, "layers[0].count");
    invalid(
        "stack_height_overflow",
        [](auto& p) {
            p.layers[0].thickness = 1e308;
            p.layers[1].thickness = 1e308;
        },
        "layers[1].thickness");
}
void gate_cases() {
    for (const auto& [gate, threshold] :
         std::vector<std::pair<api::Gate, double>>{{api::Gate::jump_W, 1e-8},
                                                   {api::Gate::cell_W, 1e-8},
                                                   {api::Gate::global_W, 1e-9},
                                                   {api::Gate::adiabatic_W, 1e-9},
                                                   {api::Gate::layered_K, 1e-6}}) {
        const std::array<double, 3> v{
            std::nextafter(threshold, 0),
            threshold,
            std::nextafter(threshold, std::numeric_limits<double>::infinity())};
        for (std::size_t n = 0; n < 3; ++n)
            for (const double sign : {-1., 1.}) {
                add("gate/" + std::to_string(static_cast<int>(gate)) + "/" + std::to_string(n) +
                        "/" + std::to_string(sign),
                    [gate, n, sign, v] {
                        const bool wanted = n == 0 || (n == 1 && gate == api::Gate::layered_K);
                        check(api::accepts(gate, sign * v[n]) == wanted,
                              "wrong strict/inclusive threshold boundary");
                    });
            }
        for (const double vbad : {std::numeric_limits<double>::quiet_NaN(),
                                  std::numeric_limits<double>::infinity(),
                                  -std::numeric_limits<double>::infinity()})
            add("gate/nonfinite/" + std::to_string(cases.size()), [gate, vbad] {
                check(!api::accepts(gate, vbad), "nonfinite gate input accepted");
            });
    }
}
void thermal_cases() {
    add("thermal/tiny_area", [] {
        api::Input p;
        p.width = p.height = 1e-8;
        p.layers = {{"a", "m", 1, 1e-8, 1e-8}};
        const auto m = need(api::build_layers(p));
        const auto f = need(api::build_interfaces(m));
        const auto s = need(api::solve_candidate(m, f, {}));
        near(s.temperature_K[0] - 300, 2.25, 1e-12, "tiny-area analytic rise");
        check(need(api::audit(m, f, {}, s)).synthetic_ok, "tiny-area audit");
    });

    for (const bool thin : {false, true})
        for (const double step : {1., .5, .25})
            add("thermal/layered/" + std::to_string(thin) + "/" + std::to_string(step),
                [thin, step] {
                    api::Input p;
                    p.materials = {{"a", {.4, .4, .4}},
                                   {"b", {5, 3, 1.2}},
                                   {"c", {40, 40, 40}},
                                   {"d", {.25, .25, .25}}};
                    p.layers = {{"0", "a", thin ? 1e-9 : .02, 1, 1},
                                {"1", "b", .18, step, step},
                                {"2", "c", .45, .375, .5},
                                {"3", "d", .35, .5, .25}};
                    const auto m = need(api::build_layers(p));
                    const auto f = need(api::build_interfaces(m));
                    api::ThermalInput t;
                    const auto s = need(api::solve_candidate(m, f, t));
                    check(s.temperature_K.size() == m.cells, "missing cell-center temperature");
                    double worst = 0;
                    for (std::size_t l = 0; l < 4; ++l)
                        for (std::size_t c = 0; c < m.layers[l].nx * m.layers[l].ny; ++c) {
                            const double actual = s.temperature_K.at(m.layers[l].offset + c) - 300;
                            check(std::isfinite(actual), "nonfinite layered temperature");
                            worst = std::max(worst,
                                             std::abs(actual - reference::layered_rise(l, thin)));
                        }
                    std::cout << "layered_max_absolute_K=" << worst << '\n';
                    check(worst <= 1e-6, "four-layer analytic resistance temperature gate");
                    powers(m, f, s);
                    const auto a = need(api::audit(m, f, t, s));
                    check(a.synthetic_ok, "analytic field synthetic audit failed");
                    no_eligibility(a);
                });
    // Local comparisons collect raw errors; there is no signed local tolerance.
    for (const bool eccentric : {false, true})
        add(eccentric ? "thermal/eccentric_local_source" : "thermal/slanted_gradient", [eccentric] {
            const auto m = need(api::build_layers(reference::pair(1, .5, .5)));
            const auto f = need(api::build_interfaces(m));
            api::ThermalInput t;
            std::vector<double> expected(m.cells);
            for (const auto& l : m.layers)
                for (std::size_t j = 0; j < l.ny; ++j)
                    for (std::size_t i = 0; i < l.nx; ++i) {
                        const auto c = l.offset + j * l.nx + i;
                        const double x = (l.x_edges[i] + l.x_edges[i + 1]) / 2;
                        const double y = (l.y_edges[j] + l.y_edges[j + 1]) / 2;
                        const double z = (l.z_lo + l.z_hi) / 2;
                        expected[c] = eccentric ? reference::local_temperature(x, y, z)
                                                : 300 + 2 * x - 3 * y + 4 * z;
                        const double volume = (l.x_edges[i + 1] - l.x_edges[i]) *
                                              (l.y_edges[j + 1] - l.y_edges[j]) * (l.z_hi - l.z_lo);
                        t.source_W.push_back(eccentric ? reference::local_source(x, y, z) * volume
                                                       : 0);
                        const std::array<std::array<double, 3>, 6> centers{
                            {{l.x_edges[i], y, z},
                             {l.x_edges[i + 1], y, z},
                             {x, l.y_edges[j], z},
                             {x, l.y_edges[j + 1], z},
                             {x, y, l.z_lo},
                             {x, y, l.z_hi}}};
                        for (const auto& xyz : centers)
                            t.dirichlet_K.push_back(
                                eccentric ? reference::local_temperature(xyz[0], xyz[1], xyz[2])
                                          : 300 + 2 * xyz[0] - 3 * xyz[1] + 4 * xyz[2]);
                    }
            const auto s = need(api::solve_candidate(m, f, t));
            check(s.temperature_K.size() == m.cells, "missing local field");
            const auto a = need(api::audit(m, f, t, s));
            check(a.synthetic_ok, "manufactured applicable audit gates failed");
            no_eligibility(a);
            for (std::size_t c = 0; c < m.cells; ++c) {
                check(std::isfinite(s.temperature_K[c]), "nonfinite local temperature");
                unverified(evidence(a, "local_temperature", std::to_string(c)));
                std::cout << "local_cell=" << c << " actual_K=" << s.temperature_K[c]
                          << " reference_K=" << expected[c]
                          << " abs_K=" << std::abs(s.temperature_K[c] - expected[c]) << " relative="
                          << std::abs((s.temperature_K[c] - expected[c]) / expected[c]) << '\n';
            }
            check(s.powers.size() == f.faces.size(), "missing local subface samples");
            for (std::size_t n = 0; n < f.faces.size(); ++n) {
                const auto& face = f.faces[n];
                const auto xyz = face.center;
                const double q =
                    (eccentric ? reference::local_flux(xyz[0], xyz[1], xyz[2])[2] : -4) * face.area;
                unverified(evidence(a, "local_flux", std::to_string(n)));
                std::cout << "subface=" << n << " xyz=" << xyz[0] << ',' << xyz[1] << ',' << xyz[2]
                          << " reference_W=" << q << " delta_W=" << s.powers[n].lower_W - q
                          << " relative=" << std::abs((s.powers[n].lower_W - q) / q) << '\n';
            }
            const auto actual_peak = static_cast<std::size_t>(
                std::max_element(s.temperature_K.begin(), s.temperature_K.end()) -
                s.temperature_K.begin());
            const auto reference_peak = static_cast<std::size_t>(
                std::max_element(expected.begin(), expected.end()) - expected.begin());
            unverified(evidence(a, "peak_location", "all"));
            std::cout << "peak_cell=" << actual_peak << " reference_peak_cell=" << reference_peak
                      << '\n';
        });
}
void mutation(std::string name, std::function<void(reference::Fixture&)> mutate) {
    add("audit/mutation/" + name, [mutate] {
        auto f = reference::balanced();
        mutate(f);
        auto r = api::audit(f.mesh, f.interfaces, f.thermal, f.solution);
        if (const auto* e = std::get_if<api::Error>(&r)) {
            check(e->reason.find("NOT_IMPLEMENTED") == std::string::npos && !e->path.empty(),
                  "mutation not inspected: " + e->reason);
        } else {
            const auto& a = std::get<api::Audit>(r);
            check(!a.synthetic_ok, "known violation accepted");
            check(std::any_of(a.items.begin(),
                              a.items.end(),
                              [](const auto& item) { return item.status == "FAIL"; }),
                  "known violation must be FAIL, not merely UNVERIFIED");
            no_eligibility(a);
        }
    });
}
void audit_cases() {
    add("audit/parent_orientations", [] {
        api::Input p;
        p.layers = {{"a", "m", 1, .5, .5}, {"b", "m", 1, 1, 1}, {"c", "m", 1, .5, .5}};
        const auto m = need(api::build_layers(p));
        const auto f = need(api::build_interfaces(m));
        const auto sol = need(api::solve_candidate(m, f, {}));
        const auto a = need(api::audit(m, f, {}, sol));
        check(a.coarse_W.size() == 2, "middle cell needs two parent face accounts");
        unverified(evidence(a, "coarse_face", "4/zmin"));
        unverified(evidence(a, "coarse_face", "4/zmax"));
        check(a.synthetic_ok, "three-layer balance");
        p.layers = {{"a", "m", 1, 1, 1}, {"b", "m", 1, 1, 1}, {"c", "m", 1, 1, 1}};
        const auto conforming = need(api::build_layers(p));
        const auto faces = need(api::build_interfaces(conforming));
        const auto solution = need(api::solve_candidate(conforming, faces, {}));
        check(need(api::audit(conforming, faces, {}, solution)).coarse_W.empty(),
              "conforming middle cell misclassified as coarse");
    });
    add("audit/global_excludes_internal_jump", [] {
        auto f = reference::balanced();
        const double shift = 2e-9;
        f.thermal.source_W[0] += shift;
        auto& p = f.solution.powers[0];
        const double delta = -shift / (p.g_lower + p.g_upper);
        p.face_K += delta;
        p.lower_W -= p.g_lower * delta;
        p.upper_W -= p.g_upper * delta;
        const auto a = need(api::audit(f.mesh, f.interfaces, f.thermal, f.solution));
        near(a.global_W, -shift, 1e-14, "external imbalance hidden by internal jump");
        check(evidence(a, "global", "all").status == "FAIL", "global gate concealed");
    });

    add("audit/independent_two_sides_six_boundaries", [] {
        const auto f = reference::balanced();
        const auto a = need(api::audit(f.mesh, f.interfaces, f.thermal, f.solution));
        check(a.synthetic_ok, "valid five-cell balance rejected");
        check(a.cell_W.size() == 5 && a.coarse_W.size() == 1,
              "cell/coarse-face account incomplete");
        for (double v : a.cell_W)
            check(std::isfinite(v) && std::abs(v) < 1e-8, "per-cell strict balance");
        check(std::isfinite(a.max_jump_W) && a.max_jump_W < 1e-8, "subface jump");
        check(std::isfinite(a.global_W) && std::abs(a.global_W) < 1e-9, "global strict balance");
        for (std::size_t side = 0; side < 4; ++side)
            check(std::isfinite(a.side_W[side]) && std::abs(a.side_W[side]) < 1e-9,
                  "adiabatic side");
        near(a.side_W[4], 2, 1e-9, "bottom outward independent power");
        near(a.side_W[5], -2, 1e-9, "top outward independent power");
        unverified(evidence(a, "coarse_face", "0/zmax"));
        no_eligibility(a);
        powers(f.mesh, f.interfaces, f.solution);
    });
    add("audit/reported_jump", [] {
        auto f = reference::balanced();
        f.solution.powers[0].lower_W += 6e-9;
        f.solution.powers[0].upper_W += 6e-9;
        const auto a = need(api::audit(f.mesh, f.interfaces, f.thermal, f.solution));
        check(evidence(a, "reported_jump", "0").status == "FAIL" && !a.synthetic_ok,
              "reported pair bypassed strict jump gate");
        check(a.max_jump_W >= 1e-8, "reported jump absent from maximum");
    });
    add("audit/thin_layer_conductance_roundoff", [] {
        api::Input p;
        p.width = .3;
        p.layers = {{"a", "m", 1e-9, .3, 1}, {"b", "m", 1, .3, 1}};
        const auto m = need(api::build_layers(p));
        const auto f = need(api::build_interfaces(m));
        auto s = need(api::solve_candidate(m, f, {}));
        check(need(api::audit(m, f, {}, s)).synthetic_ok, "valid thin-layer arithmetic rejected");
        s.powers[0].g_lower *= 1.000001;
        check(std::holds_alternative<api::Error>(api::audit(m, f, {}, s)),
              "incorrect conductance accepted");
    });
    for (std::size_t side = 0; side < 4; ++side)
        add("audit/adiabatic_gate/" + std::to_string(side), [side] {
            auto f = reference::balanced();
            f.solution.lateral_face_K[0][side] += 2e-9;
            const auto a = need(api::audit(f.mesh, f.interfaces, f.thermal, f.solution));
            const std::array<std::string, 4> names{"xmin", "xmax", "ymin", "ymax"};
            check(evidence(a, "adiabatic", names[side]).status == "FAIL",
                  "adiabatic side gate bypassed");
        });
    mutation("missing_lateral_record", [](auto& f) { f.solution.lateral_face_K.pop_back(); });
    mutation("nan_lateral_record", [](auto& f) {
        f.solution.lateral_face_K[0][0].increment = std::numeric_limits<double>::quiet_NaN();
    });
    const std::vector<std::function<void(api::Mesh&)>> malformed{
        [](auto& m) { m.layers[0].nx = 0; },
        [](auto& m) { m.layers[0].ny = std::numeric_limits<std::size_t>::max(); },
        [](auto& m) { m.layers[0].offset = 1; },
        [](auto& m) { m.layers[1].offset = 0; },
        [](auto& m) { m.layers[0].x_edges.pop_back(); },
        [](auto& m) { m.layers[0].y_edges.push_back(2); },
        [](auto& m) { m.layers[0].x_edges[1] = 0; },
        [](auto& m) { m.layers[0].y_edges[1] = std::numeric_limits<double>::infinity(); },
        [](auto& m) { m.layers[0].z_hi = m.layers[0].z_lo; },
        [](auto& m) { m.cells = 1; },
        [](auto& m) { m.layers.clear(); }};
    for (std::size_t n = 0; n < malformed.size(); ++n)
        add("mesh/malformed/" + std::to_string(n), [mutate = malformed[n]] {
            auto f = reference::balanced();
            mutate(f.mesh);
            check(std::holds_alternative<api::Error>(
                      api::solve_candidate(f.mesh, f.interfaces, f.thermal)),
                  "assembly accepted malformed mesh");
            check(std::holds_alternative<api::Error>(
                      api::audit(f.mesh, f.interfaces, f.thermal, f.solution)),
                  "audit accepted malformed mesh");
            check(std::holds_alternative<api::Error>(api::build_interfaces(f.mesh)),
                  "interface builder accepted malformed mesh");
        });
    mutation("missing_subface", [](auto& f) { f.interfaces.faces.pop_back(); });
    mutation("duplicate_subface",
             [](auto& f) { f.interfaces.faces.push_back(f.interfaces.faces[0]); });
    mutation("wrong_cell", [](auto& f) { f.interfaces.faces[0].upper = 999; });
    mutation("wrong_half_conductivity", [](auto& f) { f.solution.powers[0].g_upper = 4; });
    mutation("wrong_material_k", [](auto& f) { f.mesh.input.materials[0].k[2] = 4; });
    mutation("mirrored_power", [](auto& f) {
        f.solution.powers[0].lower_W = 1;
        f.solution.powers[0].upper_W = -1;
    });
    mutation("side_temperature_mismatch", [](auto& f) { f.solution.temperature_K[1] += .125; });
    mutation("cell_sources_cancel_globally", [](auto& f) {
        f.thermal.source_W[1] = 1e-7;
        f.thermal.source_W[2] = -1e-7;
    });
    mutation("wrong_common_face", [](auto& f) { f.solution.powers[0].face_K += .125; });
    mutation("missing_power_record", [](auto& f) { f.solution.powers.pop_back(); });
    mutation("nan_power", [](auto& f) {
        f.solution.powers[0].lower_W = std::numeric_limits<double>::quiet_NaN();
    });
    mutation("coarse_parent_missing", [](auto& f) { f.interfaces.by_parent[0].pop_back(); });
    mutation("wrong_source_global", [](auto& f) { f.thermal.source_W[0] = 1e-7; });
    add("audit/opposite_adiabatic_sides_do_not_cancel", [] {
        auto f = reference::balanced();
        // Opposite boundary face errors cancel in the cell and global sums,
        // but must fail the actual adiabatic gates without enabling Dirichlet mode.
        f.solution.lateral_face_K[0][0] += 2e-9;
        f.solution.lateral_face_K[0][1] += -2e-9;
        const auto a = need(api::audit(f.mesh, f.interfaces, f.thermal, f.solution));
        check(!a.synthetic_ok, "opposite adiabatic side violations cancelled");
        check(evidence(a, "adiabatic", "xmin").status == "FAIL" &&
                  evidence(a, "adiabatic", "xmax").status == "FAIL",
              "actual adiabatic gates did not reject side powers");
        check(evidence(a, "global", "all").status == "SYNTHETIC_OK" &&
                  evidence(a, "cell", "0").status == "SYNTHETIC_OK",
              "opposite side powers must cancel outside the separate side gates");
    });
    add("evidence/empty_method_lock_blocks", [] {
        const auto result = api::authorize({});
        const auto* e = std::get_if<api::Error>(&result);
        check(e && e->reason.find("UNSUPPORTED") != std::string::npos,
              "missing lock must reject dispatch as UNSUPPORTED");
    });
    add("evidence/unsigned_local_criteria_block", [] {
        std::vector<api::Evidence> lock{
            {"coarse_face", "0", "UNVERIFIED", "checker-lock §2", "unsigned threshold"}};
        const auto r = api::authorize(lock);
        const auto* e = std::get_if<api::Error>(&r);
        check(e && e->reason.find("UNSUPPORTED") != std::string::npos, "unsigned lock accepted");
    });
    add("serialization/f8_roundtrip", [] {
        const std::vector<double> values{0.,
                                         -0.,
                                         0x1p-1022,
                                         0x0.0000000000001p-1022,
                                         1.,
                                         -1.,
                                         std::nextafter(1., 2.),
                                         std::numeric_limits<double>::max()};
        const auto r = need(api::f8_roundtrip(values));
        check(r.size() == values.size(), "f8 roundtrip length");
        for (std::size_t n = 0; n < values.size(); ++n)
            check(bits(r[n], values[n]), "nonphysical f8 bit pattern changed");
    });
    add("evidence/deterministic_order", [] {
        const auto f = reference::balanced();
        const auto a = need(api::audit(f.mesh, f.interfaces, f.thermal, f.solution));
        const auto b = need(api::audit(f.mesh, f.interfaces, f.thermal, f.solution));
        check(!a.items.empty() && a.items.size() == b.items.size(), "empty or unstable evidence");
        std::set<std::pair<std::string, std::string>> keys;
        for (std::size_t n = 0; n < a.items.size(); ++n) {
            const auto& x = a.items[n];
            const auto& y = b.items[n];
            check(keys.insert({x.check, x.object}).second, "duplicate evidence identity");
            check(x.check == y.check && x.object == y.object && x.status == y.status &&
                      x.source == y.source && x.reason == y.reason,
                  "unstable evidence order/metadata");
            check(bits(x.value, y.value) && bits(x.reference, y.reference) &&
                      bits(x.absolute_difference, y.absolute_difference),
                  "unstable diagnostic f8");
        }
    });
}
} // namespace

int main(int argc, char** argv) {
    Kokkos::ScopeGuard runtime(argc, argv);
    const auto start = std::chrono::steady_clock::now();
    geometry_cases();
    rejection_cases();
    gate_cases();
    thermal_cases();
    audit_cases();
    std::size_t failed = 0, executed = 0;
    std::set<std::string> names;
    std::ofstream report("screen_mesh_layer.results.txt");
    check(report.good(), "cannot write evidence output");
    std::cout << std::setprecision(17);
    for (const auto& test : cases) {
        ++executed;
        try {
            check(names.insert(test.name).second, "duplicate case name");
            test.body();
            report << "PASS " << test.name << '\n';
        } catch (const std::exception& e) {
            ++failed;
            std::cout << "FAIL " << test.name << ": " << e.what() << '\n';
            report << "FAIL " << test.name << ": " << e.what() << '\n';
        }
    }
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::string platform = "unsupported", unit = "unknown";
    std::uint64_t raw = 0, rss_B = 0;
#if defined(__linux__) || defined(__APPLE__)
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0)
        ++failed;
    raw = static_cast<std::uint64_t>(usage.ru_maxrss);
#if defined(__APPLE__)
    platform = "APPLE";
    unit = "B";
    rss_B = raw;
#else
    platform = "linux";
    unit = "KiB";
    rss_B = raw * 1024;
#endif
#else
    ++failed;
#endif
    std::cout << "registered=" << cases.size() << " executed=" << executed << " failed=" << failed
              << " skipped=0 timeout=0 wall_s=" << seconds << " platform=" << platform
              << " ru_maxrss_raw=" << raw << " raw_unit=" << unit << " rss_B=" << rss_B
              << " synthetic_fixture_cells=5 subfaces=4 fixture_exchange_B="
              << 5 * sizeof(double) + 4 * sizeof(api::FacePower)
              << " measured_candidate_counts=UNVERIFIED measured_candidate_exchange_B=UNVERIFIED"
              << " eligible=false full_chain_RSS=UNVERIFIED\n";
    report << "registered=" << cases.size() << " executed=" << executed << " failed=" << failed
           << " skipped=0 wall_s=" << seconds << " platform=" << platform << " raw=" << raw
           << " raw_unit=" << unit << " rss_B=" << rss_B << " eligible=false\n";
    if (cases.size() != 172 || executed != 172) {
        std::cerr << "FAIL coverage: expected all 172 acceptance vectors to execute\n";
        return 2;
    }
    return failed == 0 ? 0 : 1;
}
