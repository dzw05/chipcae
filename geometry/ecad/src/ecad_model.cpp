#include "../../../schema/src/sha256.hpp"
#include "chipcae/geometry/ecad/ipc2581.hpp"
#include "chipcae/schema/stack.hpp"
#include "soldermask_opening_internal.hpp"
#include "via_rings.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace chipcae::geometry::ecad {
namespace {
template <class U>
void put(std::ostream& out, U x) {
    for (std::size_t i = 0; i < sizeof(U); ++i)
        out.put(static_cast<char>((x >> (8 * i)) & 0xff));
}
void put_i64(std::ostream& out, std::int64_t x) {
    put(out, std::bit_cast<std::uint64_t>(x));
}
bool uniform_layer_counts(const EcadModel& model, std::vector<mesh::Local>& counts) {
    counts.assign(model.layers.size(), 1);
    for (const auto& layer : model.layers)
        if (!(layer.thickness_m > 0) || !std::isfinite(layer.thickness_m))
            return false;

    const auto dz = [&](std::size_t i) { return model.layers[i].thickness_m / counts[i]; };
    bool changed;
    do {
        changed = false;
        for (std::size_t i = 1; i < counts.size(); ++i) {
            auto thick = i - 1;
            auto thin = i;
            if (dz(thick) < dz(thin))
                std::swap(thick, thin);
            const double limit = 2 * dz(thin);
            if (dz(thick) <= limit)
                continue;

            // Find the first admissible count using the actual divided height.
            // This avoids rounding a near-integer quotient across a ceil boundary.
            const double thickness = model.layers[thick].thickness_m;
            auto low = counts[thick];
            auto high = std::numeric_limits<mesh::Local>::max();
            if (thickness / high > limit)
                return false;
            while (high - low > 1) {
                const auto mid = low + (high - low) / 2;
                if (thickness / mid > limit)
                    low = mid;
                else
                    high = mid;
            }
            counts[thick] = high;
            changed = true;
        }
    } while (changed);
    return true;
}
bool to_stack_impl(const EcadModel& model,
                   const detail::SoldermaskOpeningContext* context,
                   const std::filesystem::path& json_file,
                   const std::filesystem::path& polyset_file,
                   std::string* error) {
    auto fail = [&](std::string s) {
        if (error)
            *error = std::move(s);
        return false;
    };
    if (model.layers.empty() || model.outline.points.size() < 3 || !(model.dbu_m > 0))
        return fail("model requires layers and a closed outline");
    for (const auto& layer : model.layers)
        if (layer.copper && (layer.material.empty() || layer.metal.empty()))
            return fail("MATERIAL_MAPPING_MISSING: copper layer requires base and metal: " +
                        layer.name);
    for (const auto& layer : model.layers)
        if (const auto* opening = detail::enabled_opening(context, layer.name);
            opening && (layer.material.empty() || opening->fill_material.empty()))
            return fail(
                "MATERIAL_MAPPING_MISSING: solder mask layer requires base and fill material: " +
                layer.name);
    if (!(context ? detail::validate_mapped_targets_openings(model, *context, error)
                  : validate_mapped_targets(model, error)))
        return false;
    std::vector<mesh::Local> counts;
    if (!uniform_layer_counts(model, counts))
        return fail("invalid layer thickness or required element count exceeds range");
    std::vector<detail::ViaRingLayer> rings;
    try {
        rings = detail::build_via_rings(model);
    } catch (const std::invalid_argument& e) {
        return fail(e.what());
    }
    for (const auto& layer : rings)
        if (layer.mixed_metal)
            return fail("mixed via metals in dielectric layer");
    const bool has_rings =
        std::any_of(rings.begin(), rings.end(), [](const auto& layer) { return layer.count != 0; });
    chipcae::mesh::Polyset ps;
    ps.dbu_m = model.dbu_m;
    if (std::any_of(model.layers.begin(), model.layers.end(), [&](const auto& layer) {
            return detail::enabled_opening(context, layer.name);
        }))
        ps.dbu_m = context->dbu_m;
    if (has_rings)
        ps.dbu_m = 1e-7;
    if (!(ps.dbu_m > 0) || !std::isfinite(ps.dbu_m))
        return fail("polyset DBU must be finite and positive");
    // Enabled openings put the whole polyset on the fine grid. Reject a model DBU
    // that cannot be converted by exact integer scaling before writing any files.
    const long double ratio = static_cast<long double>(model.dbu_m) / ps.dbu_m;
    const long double rounded = std::round(ratio);
    if (!std::isfinite(ratio) || rounded < 1 || rounded >= 0x1p63L ||
        std::abs(ratio - rounded) > 1e-12L * std::max(1.0L, std::abs(ratio)))
        return fail("polyset DBU must divide the model DBU by a positive integer");
    const auto scale = static_cast<std::int64_t>(rounded);
    auto append = [](chipcae::mesh::Polyset& target,
                     const std::string& name,
                     const std::vector<Polygon>& polygons,
                     std::int64_t factor) {
        chipcae::mesh::PolysetLayer pl;
        pl.name = name;
        pl.ring_offsets.push_back(0);
        for (const auto& polygon : polygons) {
            for (const auto& p : polygon.points) {
                for (const auto coordinate : p) {
                    if (coordinate < std::numeric_limits<std::int64_t>::min() / factor ||
                        coordinate > std::numeric_limits<std::int64_t>::max() / factor)
                        return false;
                    pl.coordinates.push_back(coordinate * factor);
                }
            }
            pl.ring_offsets.push_back(static_cast<std::int64_t>(pl.coordinates.size() / 2));
        }
        target.layers.push_back(std::move(pl));
        return true;
    };
    for (std::size_t i = 0; i < model.layers.size(); ++i) {
        const auto& layer = model.layers[i];
        if (!append(ps, layer.name, layer.polygons, scale))
            return fail("polyset coordinate conversion exceeds int64 range");
        if (rings[i].count) {
            auto& target = ps.layers.back();
            for (const auto& polygon : rings[i].polygons) {
                for (const auto& p : polygon.points)
                    target.coordinates.insert(target.coordinates.end(), p.begin(), p.end());
                target.ring_offsets.push_back(
                    static_cast<std::int64_t>(target.coordinates.size() / 2));
            }
        }
        if (const auto* opening = detail::enabled_opening(context, layer.name))
            if (!append(ps, layer.name + "#opening", opening->openings, 1))
                return fail("polyset opening coordinates exceed int64 range");
    }
    auto write_sidecar = [&](const chipcae::mesh::Polyset& data,
                             const std::filesystem::path& file,
                             std::string& digest) {
        std::ofstream po(file, std::ios::binary);
        if (!po)
            return fail("cannot create polyset sidecar");
        po.write("CCPOLY01", 8);
        put(po, std::bit_cast<std::uint64_t>(data.dbu_m));
        put(po, static_cast<std::uint32_t>(data.layers.size()));
        for (const auto& l : data.layers) {
            if (l.name.size() > UINT32_MAX || l.ring_offsets.size() > UINT32_MAX ||
                l.coordinates.size() / 2 > UINT32_MAX)
                return fail("polyset too large");
            put(po, static_cast<std::uint32_t>(l.name.size()));
            po.write(l.name.data(), static_cast<std::streamsize>(l.name.size()));
            put(po, static_cast<std::uint32_t>(l.ring_offsets.size() - 1));
            for (auto x : l.ring_offsets)
                put_i64(po, x);
            for (auto x : l.coordinates)
                put_i64(po, x);
        }
        po.close();
        if (!po)
            return fail("failed writing polyset sidecar");
        std::ifstream pin(file, std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(pin)), {});
        digest = chipcae::mesh::sha256(bytes);
        return true;
    };
    std::string digest;
    if (!write_sidecar(ps, polyset_file, digest))
        return false;
    double xmin = 1e300, ymin = 1e300, xmax = -1e300, ymax = -1e300;
    for (auto p : model.outline.points) {
        xmin = std::min(xmin, p[0] * model.dbu_m);
        xmax = std::max(xmax, p[0] * model.dbu_m);
        ymin = std::min(ymin, p[1] * model.dbu_m);
        ymax = std::max(ymax, p[1] * model.dbu_m);
    }
    std::ofstream out(json_file);
    if (!out)
        return fail("cannot create stack JSON");
    out << std::setprecision(17) << "{\"id\":\"" << model.id
        << "\",\"unit\":\"m\",\"outline\":{\"box\":[" << xmin << ',' << ymin << ',' << xmax << ','
        << ymax << "],\"polygon\":[";
    for (std::size_t i = 0; i < model.outline.points.size(); ++i) {
        if (i)
            out << ',';
        out << '[' << model.outline.points[i][0] * model.dbu_m << ','
            << model.outline.points[i][1] * model.dbu_m << ']';
    }
    out << "]},\"layers\":[";
    for (std::size_t i = 0; i < model.layers.size(); ++i) {
        const auto& l = model.layers[i];
        const auto* opening = detail::enabled_opening(context, l.name);
        if (i)
            out << ',';
        out << "{\"name\":\"" << l.name << "\",\"thickness\":" << l.thickness_m << ",\"kind\":\""
            << (l.copper || opening || rings[i].count ? "Patterned" : "Homogenized")
            << "\",\"n_elem_min\":" << counts[i] << ",\"grading\":1,\"material\":\""
            << (l.material.empty() ? "dielectric" : l.material) << '"';
        if (l.copper || opening || rings[i].count) {
            out << ",\"copper\":{\"metal\":\""
                << (opening          ? opening->fill_material
                    : rings[i].count ? rings[i].metal
                                     : l.metal)
                << '"';
            if (rings[i].count)
                out << ",\"orientation\":\"vertical\"";
            if (opening)
                out << ",\"role\":\"opening\"";
            out << ",\"polygons\":{\"file\":\"" << polyset_file.filename().string()
                << "\",\"layer\":\"" << l.name << (opening ? "#opening" : "") << "\"}}";
        }
        out << '}';
    }
    out << "],\"symmetry\":\"none\",\"package_type\":\"ipc2581\",\"external_refs\":[{\"path\":\""
        << polyset_file.filename().string() << "\",\"sha256\":\"" << digest << "\"}";
    out << "]}\n";
    if (!out)
        return fail("failed writing stack JSON");
    return true;
}
} // namespace
bool to_stack(const EcadModel& model,
              const std::filesystem::path& json_file,
              const std::filesystem::path& polyset_file,
              std::string* error) {
    return to_stack_impl(model, nullptr, json_file, polyset_file, error);
}
bool detail::to_stack_openings(const EcadModel& model,
                               const SoldermaskOpeningContext& context,
                               const std::filesystem::path& json_file,
                               const std::filesystem::path& polyset_file,
                               std::string* error) {
    return to_stack_impl(model, &context, json_file, polyset_file, error);
}

} // namespace chipcae::geometry::ecad
