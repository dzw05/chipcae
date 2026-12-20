#include "driver.hpp"

#include <algorithm>
#include <cmath>
#include <jsoncons/json.hpp>
#include <jsoncons/json_cursor.hpp>
#include <set>
#include <stdexcept>

namespace chipcae::screen_compare::v1 {
namespace {
using Json = jsoncons::ojson;
using Names = std::set<std::string>;
using Rect = std::array<int, 4>;
void check(bool ok) {
    if (!ok)
        throw std::invalid_argument("invalid synthetic screen case");
}
Json parse(std::string_view raw) {
    check(raw.size() <= 1024 * 1024);
    jsoncons::json_options options;
    options.allow_comments(false).max_nesting_depth(32);
    // A DOM alone would coalesce duplicate keys, including escaped ones.
    std::vector<Names> stack;
    using Event = jsoncons::staj_event_type;
    for (jsoncons::json_string_cursor cur(raw, options, jsoncons::strict_json_parsing{});
         !cur.done();
         cur.next()) {
        const auto& e = cur.current();
        if (e.event_type() == Event::begin_object)
            stack.emplace_back();
        if (e.event_type() == Event::key)
            check(stack.back().insert(e.get<std::string>()).second);
        if (e.event_type() == Event::end_object)
            stack.pop_back();
    }
    return Json::parse(raw, options);
}

void keys(const Json& j, Names expected) {
    check(j.is_object() && j.size() == expected.size());
    for (const auto& key : expected)
        check(j.contains(key));
}
auto entries(const Json& j, std::size_t low = 0, std::size_t high = SIZE_MAX) {
    check(j.is_array() && j.size() >= low && j.size() <= high);
    return j.array_range();
}
std::string text(const Json& j) {
    check(j.is_string() && !j.as_string_view().empty());
    return j.as<std::string>();
}
double number(const Json& j) {
    check(j.is_number() && !j.is_string());
    double v = j.as<double>();
    check(std::isfinite(v));
    return v;
}
int coordinate(const Json& j) {
    check(j.is_uint64() && j.as<std::uint64_t>() <= 1600);
    return j.as<int>();
}
Rect rect(const Json& obj, const Rect& bounds, int step = 1) {
    const auto& values = obj.at("rect_um");
    Rect r{};
    int i = 0;
    for (const auto& v : entries(values, 4, 4)) {
        auto x = coordinate(v);
        check(x % step == 0);
        r[i++] = x;
    }
    for (i = 0; i < 2; ++i)
        check(bounds[i] <= r[i] && r[i] < r[i + 2] && r[i + 2] <= bounds[i + 2]);
    return r;
}
std::string digest(const Json& j) {
    auto h = text(j);
    check(h.size() == 64 && h.find_first_not_of("0123456789abcdef") == std::string::npos);
    return h;
}
void material_evidence(const Json& j) {
    const auto& e = j.at("material_evidence");
    keys(e, {"layout", "equivalent", "projection", "recovery", "applicability", "risks"});
    text(e.at("applicability"));
    for (const auto& risk : entries(e.at("risks"), e.at("layout").is_null() ? 1 : 0))
        text(risk);
    Names previous;
    for (std::string name : {"layout", "equivalent", "projection", "recovery"}) {
        const auto& item = e.at(name);
        if (name == "layout" && item.is_null())
            continue;
        keys(item, {"version", "source", "sha256", "depends_on"});
        auto version = text(item.at("version"));
        auto source = text(item.at("source"));
        if (version == "synthetic/1") {
            // generate.py binds these three compact JSON values in input key order.
            check(source == name && name != "layout");
            std::string compact;
            if (name == "recovery")
                compact = R"("cv-cell/1")";
            else
                j.at(name == "equivalent" ? "materials" : "material_blocks").dump(compact);
            check(sha256(compact) == digest(item.at("sha256")));
        }
        Names deps;
        for (const auto& d : entries(item.at("depends_on"))) {
            auto h = digest(d);
            check(previous.contains(h) && deps.insert(h).second);
        }
        previous.insert(digest(item.at("sha256")));
    }
}

std::string validate(const Json& j) {
    Names root{"schema", "footprint_um", "materials", "layers", "dies", "boundary", "metrics"};
    if (j.contains("material_blocks"))
        root.insert("material_blocks");
    if (j.contains("material_evidence"))
        root.insert("material_evidence");
    keys(j, root);
    check(text(j.at("schema")) == "chipcae.screen-case/1");
    Rect bounds{};
    int d = 2;
    for (const auto& length : entries(j.at("footprint_um"), 2, 2)) {
        auto x = coordinate(length);
        check(x >= 160 && x % 80 == 0);
        bounds[d++] = x;
    }
    const auto& b = j.at("boundary");
    keys(b, {"bottom_C", "ambient_C", "stress_free_C", "top_W_m2K", "sides", "contact"});
    auto ambient = number(b.at("ambient_C"));
    check(text(b.at("sides")) == "adiabatic" && text(b.at("contact")) == "none" &&
          number(b.at("stress_free_C")) > -273.15 && number(b.at("top_W_m2K")) > 0 &&
          ambient > -273.15 && std::is_eq(ambient <=> number(b.at("bottom_C"))));
    Names metrics, materials, layers, dies, spots;
    for (const auto& m : entries(j.at("metrics"), 1)) {
        auto name = text(m);
        check(Names{"die_peak", "hotspot", "ranking"}.contains(name) &&
              metrics.insert(name).second);
    }
    bool need_evidence = false;
    for (const auto& m : entries(j.at("materials"), 1)) {
        check(materials.insert(text(m.at("material_id"))).second);
        if (m.contains("tensor")) {
            need_evidence = true;
            keys(m, {"material_id", "tensor"});
            const auto& t = m.at("tensor");
            keys(t, {"kind", "values_W_mK"});
            auto kind = text(t.at("kind"));
            if (kind == "inplane2_kz")
                return "UNSUPPORTED";
            check(kind == "scalar" || kind == "diag3");
            auto count = kind == "scalar" ? 1 : 3;
            for (const auto& k : entries(t.at("values_W_mK"), count, count))
                check(number(k) > 0);
        } else {
            keys(m, {"material_id", "k_W_mK"});
            check(number(m.at("k_W_mK")) > 0);
        }
    }
    for (const auto& layer : entries(j.at("layers"), 2, 10)) {
        keys(layer, {"layer_id", "material_id", "thickness_um"});
        check(layers.insert(text(layer.at("layer_id"))).second &&
              materials.contains(text(layer.at("material_id"))));
        auto h = coordinate(layer.at("thickness_um"));
        check(h == 40 || h == 80);
    }
    std::map<std::string, std::vector<Rect>> occupied;
    auto region = [&](const Json& obj, int step) {
        auto layer = text(obj.at("layer_id"));
        check(layers.contains(layer) && materials.contains(text(obj.at("material_id"))));
        auto r = rect(obj, bounds, step);
        auto& boxes = occupied[layer];
        for (const auto& other : boxes)
            check(r[2] <= other[0] || r[0] >= other[2] || r[3] <= other[1] || r[1] >= other[3]);
        boxes.push_back(r);
        return r;
    };
    double sum = 0;
    for (const auto& die : entries(j.at("dies"), 1, 16)) {
        keys(die,
             {"die_id", "display_name", "layer_id", "material_id", "rect_um", "power_W", "spots"});
        check(dies.insert(text(die.at("die_id"))).second && die.at("display_name").is_string());
        auto r = region(die, 80);
        double power = number(die.at("power_W"));
        check(power >= 0);
        sum += power;
        double load = 0;
        for (const auto& spot : entries(die.at("spots"))) {
            keys(spot, {"spot_id", "rect_um", "power_W"});
            check(spots.insert(text(spot.at("spot_id"))).second && spots.size() <= 24);
            rect(spot, r);
            double p = number(spot.at("power_W"));
            check(p >= 0);
            load += p;
        }
        check(load <= power);
    }
    check(sum > 0 && std::isfinite(sum));
    if (j.contains("material_blocks")) {
        std::uint64_t last = 0;
        for (const auto& block : entries(j.at("material_blocks"))) {
            need_evidence = true;
            keys(block, {"block_id", "layer_id", "material_id", "rect_um"});
            auto& id = block.at("block_id");
            check(id.is_uint64() && id.as<std::uint64_t>() > last &&
                  id.as<std::uint64_t>() <= 9007199254740991ULL);
            last = id.as<std::uint64_t>();
            region(block, 1);
        }
    }
    if (j.contains("material_evidence"))
        material_evidence(j);
    else
        check(!need_evidence);
    return "OK";
}
} // namespace

std::string validate_case(std::string_view raw) {
    try {
        return validate(parse(raw));
    } catch (const std::exception&) {
        return "INPUT_INVALID";
    }
}

namespace {
// Keep every material interface. Split the longest remaining interval
// with a fixed off-center cut. Spot edges remain partial-cell loads.
Field axis(std::set<int> cuts, std::size_t cells) {
    if (cuts.size() > cells + 1)
        throw std::invalid_argument("too many mandatory interfaces for this benchmark size");
    Field a;
    for (int cut : cuts)
        a.push_back(cut * 1e-6);
    while (a.size() <= cells) {
        std::size_t best = 1;
        for (std::size_t i = 2; i < a.size(); ++i)
            if (a[i] - a[i - 1] > a[best] - a[best - 1])
                best = i;
        auto x = std::lerp(a[best - 1], a[best], .5625);
        a.insert(a.begin() + best, x);
    }
    return a;
}

std::map<std::string, const Json*> sorted(const Json& array, std::string_view key) {
    std::map<std::string, const Json*> result;
    for (const auto& item : array.array_range())
        result.emplace(text(item.at(key)), &item);
    return result;
}

void project_case(const Json& j, ComparisonInputV1& g, std::size_t nx, std::size_t ny) {
    auto& bc = j.at("boundary");
    g.bottom_K = g.ambient_K = g.reference_K = number(bc.at("ambient_C")) + 273.15;
    g.h_W_m2K = number(bc.at("top_W_m2K"));
    std::map<std::string, Triple> materials;
    for (const auto& [id, m] : sorted(j.at("materials"), "material_id")) {
        auto& k = materials[id];
        if (m->contains("tensor")) {
            const auto& v = m->at("tensor").at("values_W_mK");
            for (int d = 0; d < 3; ++d)
                k[d] = number(v.at(v.size() == 1 ? 0 : d));
        } else
            k.fill(number(m->at("k_W_mK")));
    }
    std::set<int> x{0, coordinate(j.at("footprint_um").at(0))};
    std::set<int> y{0, coordinate(j.at("footprint_um").at(1))};
    std::set<int> z{0};
    struct Box {
        Triple lo, hi, k;
    };
    std::vector<Box> boxes;
    std::map<std::string, std::pair<int, int>> heights;
    for (const auto& layer : j.at("layers").array_range()) {
        int lo = *z.rbegin(), hi = lo + coordinate(layer.at("thickness_um"));
        z.insert(hi);
        heights[text(layer.at("layer_id"))] = {lo, hi};
        boxes.push_back({{0, 0, lo * 1e-6},
                         {*x.rbegin() * 1e-6, *y.rbegin() * 1e-6, hi * 1e-6},
                         materials.at(text(layer.at("material_id")))});
    }
    auto region = [&](const Json& item) {
        auto& r = item.at("rect_um");
        int l = coordinate(r.at(0)), b = coordinate(r.at(1)), u = coordinate(r.at(2)),
            t = coordinate(r.at(3));
        x.insert({l, u});
        y.insert({b, t});
        auto [lo, hi] = heights.at(text(item.at("layer_id")));
        Box box{{l * 1e-6, b * 1e-6, lo * 1e-6},
                {u * 1e-6, t * 1e-6, hi * 1e-6},
                materials.at(text(item.at("material_id")))};
        boxes.push_back(box);
        return box;
    };
    if (j.contains("material_blocks"))
        for (auto& block : j.at("material_blocks").array_range())
            region(block);
    for (auto& [id, die] : sorted(j.at("dies"), "die_id")) {
        auto box = region(*die);
        auto background = g.sources.size();
        g.sources.push_back({box.lo, box.hi, number(die->at("power_W"))});
        double power = 0;
        for (auto& [spot_id, spot] : sorted(die->at("spots"), "spot_id")) {
            auto& r = spot->at("rect_um");
            double watts = number(spot->at("power_W"));
            power += watts;
            g.sources.push_back(
                {{coordinate(r.at(0)) * 1e-6, coordinate(r.at(1)) * 1e-6, box.lo[2]},
                 {coordinate(r.at(2)) * 1e-6, coordinate(r.at(3)) * 1e-6, box.hi[2]},
                 watts});
        }
        g.sources[background].watts -= power;
    }
    g.axes_m = {axis(x, nx), axis(y, ny), axis(z, 10)};
    g.k_W_mK.resize(nx * ny * 10);
    for (auto& box : boxes) {
        auto index = [&](int d, double v) {
            auto& a = g.axes_m[d];
            return std::size_t(std::lower_bound(a.begin(), a.end(), v) - a.begin());
        };
        auto i1 = index(0, box.hi[0]), j1 = index(1, box.hi[1]), k1 = index(2, box.hi[2]);
        for (auto j0 = index(1, box.lo[1]); j0 < j1; ++j0)
            for (auto i = index(0, box.lo[0]); i < i1; ++i)
                for (auto k = index(2, box.lo[2]); k < k1; ++k)
                    g.k_W_mK[(j0 * nx + i) * 10 + k] = box.k;
    }
}
} // namespace

RunPlanV1 synthetic_plan(std::string_view raw, std::string_view cells, std::string_view scenario) {
    auto j = parse(raw);
    auto status = validate(j);
    if (status != "OK")
        throw std::invalid_argument(status);
    check(std::ranges::find(scenarios, scenario) != scenarios.end());
    check(cells == "5000" || cells == "50000" || cells == "100000");
    RunPlanV1 plan{};
    project_case(j,
                 plan.grid,
                 cells == "5000"    ? 20
                 : cells == "50000" ? 50
                                    : 100,
                 cells == "5000" ? 25 : 100);
    plan.scenario = scenario;
    plan.power_scales = {1};
    if (scenario != "cold")
        plan.power_scales.push_back(scenario == "multi_rhs" ? .5 : 1.);
    auto n = plan.grid.k_W_mK.size();
    plan.probes = {Field(n), Field(n, 1.), Field(n), Field(n, 1.)};
    plan.probes[0][n / 2 + 1] = 1;
    for (std::size_t c = 0; c < n; ++c) {
        plan.probes[2][c] = c % 2 ? -1. : 1.;
        if (c % 3 == 1)
            plan.probes[3][c] = std::nextafter(1., 2.);
    }
    return plan;
}
} // namespace chipcae::screen_compare::v1
