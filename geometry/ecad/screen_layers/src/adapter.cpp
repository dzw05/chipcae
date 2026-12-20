#include "internal.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <set>

namespace chipcae::geometry::ecad::screen_layers {
AdaptResultV1 adapt_v1(const EcadModel& input, const AdaptContextV1& c) {
    using detail::reject;
    try {
        if (input.layers.size() < 2 || input.layers.size() > 10)
            reject(input.id, "layers", "Require 2–10 reviewed layers; no physical layer discarded");
        if (!std::isfinite(input.dbu_m) || input.dbu_m <= 0 ||
            !std::isfinite(input.dbu_m * input.dbu_m))
            reject(input.id, "dbu_m", "DBU must have finite positive representable area");
        if (c.method != "cc_struct_tpfa/1" && c.method != "fvm_hmm_face/1")
            reject(input.id, "method", "Unsupported method spelling", "UNSUPPORTED");
        std::map<std::string, const LayerSourceV1*> sources;
        std::set<int> numbers;
        for (const auto& s : c.sources) {
            if (s.name.empty() || s.location.empty() || !sources.emplace(s.name, &s).second)
                reject(s.location, "sources", "Missing or duplicate source identity/location");
            if (!numbers.insert(s.number).second)
                reject(s.location, "number", "Duplicate physical layer number");
            detail::seal(s.input, s.location, "sha256");
        }
        auto location = [&](const std::string& name) {
            const auto it = sources.find(name);
            return it == sources.end() ? name : it->second->location;
        };
        std::map<std::string, std::size_t> original;
        for (std::size_t i = 0; i < input.layers.size(); ++i) {
            const auto& l = input.layers[i];
            if (l.name.empty() || !original.emplace(l.name, i).second) {
                const auto loc = i < c.sources.size() ? c.sources[i].location : l.name;
                reject(loc, "name", "Duplicate or empty layer identity");
            }
            if (!sources.contains(l.name))
                reject(l.name, "sources", "No sealed source association");
            if (l.material.empty())
                reject(location(l.name), "material", "Missing source material reference");
            // Exact reader representations, not a numerical tolerance gate.
            const auto t = std::bit_cast<std::uint64_t>(l.thickness_m);
            if (t != std::bit_cast<std::uint64_t>(40.0 * 1e-6) &&
                t != std::bit_cast<std::uint64_t>(80.0 * 1e-6))
                reject(location(l.name),
                       "thickness_m",
                       "Only exact reader 40/80 micrometre values supported");
            if (l.copper && !sources.at(l.name)->openings)
                reject(location(l.name),
                       "openings",
                       "Missing explicit opening evidence from import/material owner");
        }
        std::set<std::string> inventory;
        for (const auto& n : c.expected_layers)
            if (!inventory.insert(n).second || !original.contains(n))
                reject(
                    location(n), "expected_layers", "Duplicate or missing expected physical layer");
        for (const auto& [n, i] : original) {
            (void)i;
            if (!inventory.contains(n))
                reject(location(n), "expected_layers", "Unexpected physical layer");
        }
        for (const auto& [n, s] : sources)
            if (!original.contains(n))
                reject(s->location, "expected_layers", "Source layer absent from model");
        std::set<std::string> ordered;
        for (std::size_t i = 0; i < c.physical_order.size(); ++i) {
            const auto& n = c.physical_order[i];
            if (!original.contains(n) || !ordered.insert(n).second)
                reject(i < c.sources.size() ? c.sources[i].location : n,
                       "physical_order",
                       "Unknown or duplicate physical order entry");
        }
        for (const auto& n : c.expected_layers)
            if (!ordered.contains(n))
                reject(location(n), "physical_order", "Layer missing from physical order");
        std::set<std::string> materials;
        for (const auto& m : c.materials) {
            if (m.id.empty() || !materials.insert(m.id).second)
                reject("materials", "material_id", "Empty or duplicate material identity");
            if (m.kind != "scalar" && m.kind != "diag3")
                reject("materials", "kind", "Unsupported tensor kind", "UNSUPPORTED");
            for (double k : m.conductivity)
                if (!std::isfinite(k) || k <= 0)
                    reject("materials", "conductivity", "Conductivity must be finite positive");
            if (m.kind == "scalar" &&
                (m.conductivity[0] != m.conductivity[1] || m.conductivity[1] != m.conductivity[2]))
                reject("materials", "conductivity", "Scalar requires three equal components");
        }
        std::map<std::string, std::size_t> rank;
        for (std::size_t i = 0; i < c.physical_order.size(); ++i)
            rank.emplace(c.physical_order[i], i);
        std::set<std::string> via_ids;
        for (const auto& v : input.vias) {
            if (v.id.empty() || !via_ids.insert(v.id).second)
                reject(v.id, "id", "Duplicate/empty via identity");
            if (!rank.contains(v.start_layer))
                reject(v.id, "start_layer", "Unknown case-sensitive endpoint");
            if (!rank.contains(v.end_layer))
                reject(v.id, "end_layer", "Unknown case-sensitive endpoint");
            auto a = rank.at(v.start_layer), b = rank.at(v.end_layer);
            if (a > b)
                std::swap(a, b);
            if (a == b || !input.layers[original.at(c.physical_order[a])].copper ||
                !input.layers[original.at(c.physical_order[b])].copper)
                reject(v.id, "end_layer", "Via requires distinct copper endpoints");
            std::set<std::size_t> expected, actual;
            for (std::size_t j = a + 1; j < b; ++j) {
                const auto index = original.at(c.physical_order[j]);
                if (!input.layers[index].copper)
                    expected.insert(index);
            }
            for (auto j : v.dielectric_layers)
                if (j >= input.layers.size() || !actual.insert(j).second)
                    reject(v.id, "dielectric_layers", "Duplicate or invalid original layer index");
            if (actual != expected)
                reject(v.id,
                       "dielectric_layers",
                       "Crossed dielectric membership disagrees with physical span");
            if (!std::isfinite(v.outer_radius_dbu) || !std::isfinite(v.inner_radius_dbu) ||
                v.outer_radius_dbu <= 0 || v.inner_radius_dbu < 0 ||
                v.inner_radius_dbu >= v.outer_radius_dbu || !std::isfinite(v.plating_thickness_m) ||
                v.plating_thickness_m <= 0 || v.plating_source.empty() ||
                v.plating_reference.empty() || !std::isfinite(v.slot_length_dbu) ||
                v.slot_length_dbu < 0 || !std::isfinite(v.slot_angle_rad))
                reject(v.id, "plating", "Invalid via geometry or missing plating provenance");
        }
        if (!input.vias_missing_plating.empty() || !input.omitted_masks.empty() ||
            !input.report.unsupported.empty() || !input.components.empty())
            reject(input.id,
                   "model",
                   "Unreviewed omitted or unsupported source objects",
                   "UNSUPPORTED");
        // Exactly one model copy. Order before mapping: copper-base neighbour selection is
        // physical.
        EcadModel model = input;
        for (std::size_t i = 0; i < c.physical_order.size(); ++i)
            model.layers[i] = input.layers[original.at(c.physical_order[i])];
        for (auto& v : model.vias)
            for (auto& j : v.dielectric_layers)
                j = rank.at(input.layers[j].name);
        std::string error;
        if (!apply_material_map(model, c.material_map.file, &error))
            reject(c.material_map.file.string(), "material_map", error);
        detail::seal(c.material_map, c.material_map.file.string(), "sha256");
        const bool copper = std::any_of(
            model.layers.begin(), model.layers.end(), [](const auto& l) { return l.copper; });
        detail::evidence(c, copper);
        ProjectionV1 p;
        p.dbu_m = input.dbu_m;
        p.refinement = c.refinement;
        p.material_map = c.material_map;
        p.expected_layers = c.expected_layers;
        std::sort(p.expected_layers.begin(), p.expected_layers.end());
        p.materials = c.materials;
        std::sort(p.materials.begin(), p.materials.end(), [](const auto& a, const auto& b) {
            return a.id < b.id;
        });
        p.z_m.push_back(0);
        for (const auto& l : model.layers) {
            if (!materials.contains(l.material) || (l.copper && !materials.contains(l.metal)))
                reject(location(l.name), "material", "Mapped material lacks explicit definition");
            p.layers.push_back({l.name, l.material, l.metal, l.thickness_m});
            p.sources.push_back(*sources.at(l.name));
            const auto z = p.z_m.back() + l.thickness_m;
            if (!std::isfinite(z) || z <= p.z_m.back())
                reject(location(l.name), "thickness_m", "z accumulation overflow");
            p.z_m.push_back(z);
        }
        p.material_blocks = c.material_blocks;
        p.dies = c.dies;
        std::sort(
            p.dies.begin(), p.dies.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
        p.material_evidence = *c.material_evidence;
        p.vias = model.vias;
        detail::project(model, c, p);
        detail::requirements(p);
        p.numerical_status = "UNVERIFIED";
        for (const auto& violation : c.known_violations)
            reject(input.id, "known_violations", violation);
        detail::validate_projection(p);
        return {std::move(p), {}};
    } catch (const detail::Rejection& r) {
        return {std::nullopt, {r.diagnostic}};
    } catch (const std::exception& e) {
        return {std::nullopt, {{"INPUT_INVALID", input.id, "input", e.what()}}};
    }
}
} // namespace chipcae::geometry::ecad::screen_layers
