#include "recheck.hpp"

#include <fstream>
namespace material_recheck {
namespace ec = chipcae::geometry::ecad;
ec::Polygon rect(std::int64_t x0, std::int64_t y0, std::int64_t x1, std::int64_t y1) {
    return {{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}};
}
struct Input {
    ec::EcadModel model;
    sl::AdaptContextV1 context;
};
Input fixture(const std::filesystem::path& dir, int count = 3) {
    Input f;
    f.model.id = "synthetic";
    f.model.outline = rect(0, 0, 320, 240);
    f.context.material_map = {dir / "material-map.json",
                              "614011b03b97f464f69fbfdee4e98f1d42d93525bdc776a90e98e63805381bb7"};
    f.context.materials = {{"fr4_eq"}, {"cu"}};
    for (int i = 0; i < count; ++i) {
        ec::EcadLayer l;
        l.name = "L" + std::to_string(i + 1);
        l.material = i == 1 && count == 3 ? "CU" : "FR4";
        l.copper = i == 1 && count == 3;
        l.function = l.copper ? "CONDUCTOR" : "DIELECTRIC";
        l.thickness_m = l.copper ? 80.0 * 1e-6 : 40.0 * 1e-6;
        if (l.copper)
            l.polygons = {rect(0, 0, 320, 240)};
        f.model.layers.push_back(l);
        f.context.physical_order.push_back(l.name);
        f.context.expected_layers.push_back(l.name);
        f.context.sources.push_back(
            {l.name,
             i + 1,
             "source.txt:" + std::to_string(i + 1),
             {dir / "source.txt",
              "7906e0ff7a82c8f14568ecfb5c852cf01c8d27442a1796f85309976143f46eb4"},
             std::vector<ec::Polygon>{}});
    }
    sl::EvidenceV1 e;
    const std::vector<std::pair<std::string, std::string>> evidence_files{
        {"layout", "233b89111ec98cc8887059470e236e94ea5294e498745ebd53ebab727e714b0a"},
        {"equivalent", "34b2f65e628c6e7973997913569a97efaccd9b9482435704285816e1fd36db90"},
        {"projection", "e132736d59325c78fbae287b60365548959fadd741ae93d54cb41954da033b89"},
        {"recovery", "f3aa05e1fad379cb44a0f1aa9063ca635c3817a0d3386ba3f19a7d5d111432e6"}};
    std::string prior;
    for (const auto& [field, digest] : evidence_files) {
        sl::EvidenceRecordV1 r{"synthetic/1", field + "-evidence.txt", digest, {}};
        if (!prior.empty())
            r.depends_on.push_back(prior);
        e.records.emplace_back(field, r);
        prior = digest;
    }
    e.applicability = "synthetic rectangular functional test only";
    e.risks = std::vector<std::string>{
        "Numerical acceptance lacks approved evidence and dual signatures"};
    f.context.material_evidence = e;
    // Synthetic marker and model are test fixtures, not supplier authenticity evidence.
    f.context.x_um = {0, 80, 160, 240, 320};
    f.context.y_um = {0, 80, 160, 240};
    f.context.dies = {{"fixture-die", "L1", "cu", {0, 0, 80, 80}, 0, {}}};
    return f;
}

Request fixture_request(const std::filesystem::path& dir) {
    auto f = fixture(dir, 2);
    Request q;
    q.model = f.model;
    q.context = f.context;
    q.after_source = "equivalent-evidence.txt";
    q.after_version = "revision-2";
    const th::Problem defaults;
    q.bottom_K = defaults.bottom_K;
    q.ambient_K = defaults.ambient_K;
    q.h = defaults.h;
    q.poly.dbu_m = 1e-6;
    for (auto x : f.context.x_um)
        q.grid.x.push_back(static_cast<double>(x) * 1e-6);
    for (auto y : f.context.y_um)
        q.grid.y.push_back(static_cast<double>(y) * 1e-6);
    q.grid.z.push_back(0);
    std::ifstream raw(dir / "source.txt");
    q.raw_layout.assign(std::istreambuf_iterator<char>(raw), {});
    for (const auto& m : f.context.materials)
        q.conductivity.emplace(m.id, m.conductivity[0]);
    for (const auto& layer : f.model.layers) {
        auto& l = q.stack.layers.emplace_back();
        l.name = layer.name;
        l.thickness = layer.thickness_m;
        l.material = "fr4_eq";
        q.grid.z.push_back(q.grid.z.back() + layer.thickness_m);
    }
    // Preserve the existing fixture's zero-power die and its physical support.
    for (const auto& die : f.context.dies) {
        th::Source source{{die.rect_um[0] * 1e-6, die.rect_um[1] * 1e-6, 0},
                          {die.rect_um[2] * 1e-6, die.rect_um[3] * 1e-6, q.grid.z[1]},
                          die.power_W};
        q.sources.push_back(source);
    }
    return q;
}
// Count only input coordinates: projection uses the ECAD context and layer boundaries;
// the thermal field uses the independently constructed trace grid in the request.
std::size_t fixture_cells(const Request& q, bool projection) {
    if (!projection)
        return (q.grid.x.size() - 1) * (q.grid.y.size() - 1) * (q.grid.z.size() - 1);
    std::vector<double> z{0};
    for (const auto& layer : q.model.layers)
        z.push_back(z.back() + layer.thickness_m);
    return (q.context.x_um.size() - 1) * (q.context.y_um.size() - 1) * (z.size() - 1);
}

} // namespace material_recheck
