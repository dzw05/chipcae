#include "assembly_test_support.hpp"

#include <map>

namespace {
std::set<std::string> referenced_materials(const StackModel& stack) {
    std::set<std::string> materials;
    for (const auto& layer : stack.layers) {
        if (!layer.material.empty())
            materials.insert(layer.material);
        for (const auto& region : layer.regions)
            materials.insert(region.material);
    }
    return materials;
}

struct ExpectedRegion {
    std::string body;
    std::array<double, 4> box;
};

void check_regions(const Layer& layer,
                   const std::map<std::string, ExpectedRegion>& expected,
                   const std::map<std::string, std::string>& part_materials) {
    std::map<std::string, const Inclusion*> regions;
    std::set<std::string> names, expected_names;
    for (const auto& region : layer.regions) {
        check(!region.material.empty(), "region material is not empty");
        check(part_materials.contains(region.body), "region body identifies an input part");
        check(region.material == part_materials.at(region.body),
              "region material is the placed part's material");
        regions.emplace(region.name, &region);
        names.insert(region.name);
    }
    for (const auto& [name, region] : expected)
        expected_names.insert(name);
    check(names == expected_names, "exact region name set per layer");
    check(layer.regions.size() == expected.size(), "exact region count per layer");
    for (const auto& [name, want] : expected) {
        const auto& region = *regions.at(name);
        check(region.body == want.body, "expected region body");
        check(region.footprint.polygon.empty(), "region footprint has only a box");
        for (size_t i = 0; i < want.box.size(); ++i)
            near(region.footprint.box[i], want.box[i]);
    }
}
} // namespace

int main() {
    return run([] {
        const PlacedPart lid{"lid", "metal", {{1e-3, 2e-3, {rect(.002, .002)}}}};
        const PlacedPart rib{"rib", "other", {{1e-3, 1.5e-3, {rect(.010, .010)}}}};
        const std::map<std::string, std::string> part_materials{{lid.id, lid.material},
                                                                {rib.id, rib.material}};
        const auto result = merge(base(), {lid, rib});
        const auto& layers = result.stack.layers;
        check(layers.size() == 3, "Core and two assembly layers");
        check(layers[0].name == "Core" && layers[0].material == "core" && layers[0].regions.empty(),
              "Core retains its layer material and has no regions");

        size_t region_count = 0;
        for (size_t i = 1; i < layers.size(); ++i) {
            const auto& layer = layers[i];
            check(layer.kind == "Explicit", "assembly layer is Explicit");
            check(layer.material.empty(), "assembly layer has no layer material");
            check(layer.body.empty(), "assembly layer has no layer body");
            check(!layer.regions.empty(), "assembly layer has regions");
            near(layer.thickness, 5e-4);
            region_count += layer.regions.size();
        }
        check(region_count == 3, "exactly three regions in the stack");
        check_regions(layers[1],
                      {{"lid#0#0#0", {"lid", {.002, .002, .006, .006}}},
                       {"rib#0#0", {"rib", {.010, .010, .014, .014}}}},
                      part_materials);
        check_regions(
            layers[2], {{"lid#0#0#1", {"lid", {.002, .002, .006, .006}}}}, part_materials);
        check(referenced_materials(result.stack) == std::set<std::string>{"core", "metal", "other"},
              "referenced materials include Core and both region-only part materials");
    });
}
