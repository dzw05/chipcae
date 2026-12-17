#include "chipcae/core/parse_floating.hpp"
#include "chipcae/geometry/ecad/odbpp.hpp"
#include "map.hpp"
#include "parser.hpp"

#include <algorithm>
#include <charconv>
#include <clipper2/clipper.h>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace chipcae::geometry::ecad {
namespace odbpp_detail {
// Reader-only extension. The internal mapper retains its circle-only contract.
void augment_drills(const OdbJob&, const ImportReport& parser_report, EcadModel&);
} // namespace odbpp_detail

namespace {
// In this KiCad encoding each hundredth of a millimetre accounts for ten
// micrometres. Compare the tens and higher digits exactly, since a decimal
// just below 40 can already have rounded to 40 in floating point.
std::string refined_copper_mm(const std::string& mm, std::string_view weight) {
    if (mm.size() < 4 || mm[mm.size() - 3] != '.')
        return {};
    auto hundredths = mm;
    hundredths.erase(mm.size() - 3, 1);
    hundredths.erase(0, hundredths.find_first_not_of('0'));
    if (hundredths.empty() || hundredths.find_first_not_of("0123456789") != std::string::npos)
        return {};

    double microns = 0;
    if (!parse_floating(weight, microns) || !std::isfinite(microns) || microns <= 0)
        return {};
    int exponent = 0;
    if (const auto e = weight.find_first_of("eE"); e != std::string_view::npos) {
        auto scale = weight.substr(e + 1);
        if (scale.starts_with('+'))
            scale.remove_prefix(1);
        const auto end = scale.data() + scale.size();
        const auto [ptr, error] = std::from_chars(scale.data(), end, exponent);
        if (error != std::errc{} || ptr != end)
            return {};
        weight = weight.substr(0, e);
    }
    std::string digits(weight);
    auto point = digits.find('.');
    if (point == std::string::npos)
        point = digits.size();
    else
        digits.erase(point, 1);
    const auto first = digits.find_first_not_of('0');
    // Archive lines are bounded to 1 MiB. Widen before applying the signed exponent.
    const auto integer_digits =
        static_cast<std::int64_t>(point) + exponent - static_cast<std::int64_t>(first);
    digits.erase(0, first);
    if (integer_digits != static_cast<std::int64_t>(hundredths.size()) + 1 ||
        !digits.starts_with(hundredths) ||
        digits.find_first_not_of('0', hundredths.size()) == std::string::npos)
        return {};
    // The remaining micrometre digits go immediately after the two decimal places.
    return mm + digits.substr(hundredths.size());
}

// Match map_stackup's conversion, including its whole-token check.
double mapped_thickness_m(const std::string& mm) {
    char* end = nullptr;
    const auto metres = std::strtold(mm.c_str(), &end) * 0.001L;
    return end == mm.data() + mm.size() ? static_cast<double>(metres) : 0;
}

std::map<std::string, double> recover_copper_precision(detail::OdbJob& job) {
    std::map<std::string, double> rounding_corrections;
    if (job.units != detail::OdbUnits::mm)
        return rounding_corrections;
    for (const auto& layer : job.layers) {
        const auto type = odbpp_detail::fold_ascii(layer.type);
        if (type != "signal" && type != "power_ground")
            continue;
        auto attrs = job.attrs.layer.find(layer.name);
        if (attrs == job.attrs.layer.end())
            continue;
        auto& fields = attrs->second;
        auto thickness = fields.find(".layer_dielectric");
        const auto weight = fields.find(".copper_weight");
        if (thickness == fields.end() || weight == fields.end())
            continue;
        auto mm = refined_copper_mm(thickness->second, weight->second);
        if (mm.empty())
            continue;
        const auto original = mapped_thickness_m(thickness->second);
        const auto mapped = mapped_thickness_m(mm);
        double metres = 0;
        if (!(original > 0 && mapped > original && std::isfinite(mapped)) ||
            !parse_floating(mm + "e-3", metres) || !std::isfinite(metres) || metres <= original)
            continue;
        thickness->second = std::move(mm);
        // The mapper rounds first to long double in mm, then to double in m.
        // Preserve a single rounding for exact public override comparisons,
        // especially on platforms where long double is binary64.
        if (std::abs(mapped - metres) > 0)
            rounding_corrections.emplace(layer.name, metres);
    }
    return rounding_corrections;
}
} // namespace

ImportResult read_odbpp(const std::filesystem::path& path) {
    return read_odbpp(path, OdbReadOptions{});
}

ImportResult read_odbpp(const std::filesystem::path& path,
                        const OdbReadOptions& options,
                        std::vector<ThicknessRecord>* records) {
    if (records)
        records->clear();
    try {
        detail::OdbJob job;
        auto result = detail::read_odbpp_job(path, job);
        if (!result)
            return result;
        const auto rounding_corrections = recover_copper_precision(job);
        // The parser accepts retraced bridges between boundary loops. Resolve
        // straight-sided surfaces into simple rings before the strict mapper,
        // using its integer grid and winding rule. Curved contours stay intact.
        const double grid = odbpp_detail::unit_m(job) / 1e-6;
        for (auto& [layer, features] : job.features) {
            for (auto& symbol : features.symbols) {
                const auto& name = symbol.name;
                if (name.size() > 1 && name[0] == 'r' && name[1] >= '0' && name[1] <= '9')
                    symbol.name = "round" + name.substr(1);
            }
            for (auto& surface : features.surfaces) {
                std::vector<detail::OdbContour> normalized;
                for (const auto& contour : surface.contours) {
                    if (std::any_of(contour.segs.begin(), contour.segs.end(), [](const auto& seg) {
                            return seg.is_arc;
                        })) {
                        normalized.push_back(contour);
                        continue;
                    }
                    Clipper2Lib::Path64 path;
                    path.push_back({std::llround(contour.start.x * grid),
                                    std::llround(contour.start.y * grid)});
                    for (const auto& seg : contour.segs)
                        path.push_back(
                            {std::llround(seg.end.x * grid), std::llround(seg.end.y * grid)});
                    Clipper2Lib::StripDuplicates(path, true);
                    if ((Clipper2Lib::Area(path) > 0) == contour.is_hole)
                        std::reverse(path.begin(), path.end());
                    const auto rings = Clipper2Lib::Union(Clipper2Lib::Paths64{path},
                                                          Clipper2Lib::FillRule::NonZero);
                    if (rings.empty()) {
                        result.error = "IMPORT_REJECTED: invalid or degenerate contour: " + layer;
                        return result;
                    }
                    for (const auto& ring : rings) {
                        detail::OdbContour simple;
                        simple.is_hole = (Clipper2Lib::Area(ring) < 0) != contour.is_hole;
                        simple.start = {ring.front().x / grid, ring.front().y / grid};
                        for (std::size_t i = 1; i <= ring.size(); ++i) {
                            const auto& point = ring[i % ring.size()];
                            simple.segs.push_back(
                                {{point.x / grid, point.y / grid}, false, {}, false});
                        }
                        normalized.push_back(std::move(simple));
                    }
                }
                surface.contours = std::move(normalized);
            }
        }
        odbpp_detail::ThicknessOverrides overrides;
        std::set<std::string> names;
        for (const auto& [name, value] : options.overrides) {
            if (name.empty() || !std::isfinite(value) || value <= 0 ||
                !names.insert(odbpp_detail::fold_ascii(name)).second) {
                result.error = "IMPORT_REJECTED: invalid or duplicate thickness override: " + name;
                return result;
            }
            overrides.emplace(name, value);
        }
        std::vector<odbpp_detail::ThicknessRecord> mapped_records;
        auto mapped = odbpp_detail::map_odb(job, {&overrides, &mapped_records});
        if (!mapped) {
            result.error = mapped.error().message;
            return result;
        }
        odbpp_detail::augment_drills(job, result.model.report, mapped.value());
        // The frozen mapper uses overrides only for missing thickness. Enforce
        // the public override-wins rule here; via fractions depend on XY area,
        // so replacing a layer thickness does not invalidate mapped geometry.
        for (auto& record : mapped_records) {
            const auto corrected = rounding_corrections.find(record.layer);
            if (corrected != rounding_corrections.end())
                record.thickness_m = corrected->second;
            const auto match = std::find_if(overrides.begin(), overrides.end(), [&](const auto& e) {
                return odbpp_detail::fold_ascii(e.first) == odbpp_detail::fold_ascii(record.layer);
            });
            if (match == overrides.end())
                continue;
            record.odb_value_m.reset();
            if (record.source == "odb" && std::abs(record.thickness_m - match->second) > 0)
                record.odb_value_m = record.thickness_m;
            record.thickness_m = match->second;
            record.source = "override";
        }
        for (auto& layer : mapped.value().layers) {
            const auto corrected = rounding_corrections.find(layer.name);
            if (corrected != rounding_corrections.end())
                layer.thickness_m = corrected->second;
            const auto match = std::find_if(overrides.begin(), overrides.end(), [&](const auto& e) {
                return odbpp_detail::fold_ascii(e.first) == odbpp_detail::fold_ascii(layer.name);
            });
            if (match != overrides.end())
                layer.thickness_m = match->second;
        }
        auto unsupported = std::move(result.model.report.unsupported);
        result.model = std::move(mapped.value());
        result.model.report.unsupported.insert(
            result.model.report.unsupported.begin(), unsupported.begin(), unsupported.end());

        // The frozen parser normalizes TYPE. Recover its source spelling for reports
        // without changing parser or mapper contracts. ArchiveReader owns all access.
        detail::ArchiveReader reader(path);
        std::map<std::string, std::string> functions;
        std::string name, function, report_error;
        bool in_layer = false;
        reader.for_each_line(
            "matrix/matrix",
            [&](std::string_view raw) {
                const auto line = detail::trim(raw);
                if (line.starts_with("LAYER") && line.find('{') != std::string::npos) {
                    in_layer = true;
                    name.clear();
                    function.clear();
                } else if (line == "}") {
                    if (in_layer)
                        functions.emplace(name, function);
                    in_layer = false;
                } else if (in_layer) {
                    const auto eq = line.find('=');
                    if (eq != std::string::npos) {
                        const auto key = detail::trim(std::string_view(line).substr(0, eq));
                        const auto value = detail::trim(std::string_view(line).substr(eq + 1));
                        if (key == "NAME")
                            name = value;
                        else if (key == "TYPE")
                            function = value;
                    }
                }
                return true;
            },
            report_error);
        // Source spelling is best-effort report metadata. A missing entry or
        // failed second read must preserve the function already mapped above.
        for (auto& layer : result.model.layers) {
            const auto found = functions.find(layer.name);
            if (found != functions.end() && !found->second.empty())
                layer.function = found->second;
        }
        for (auto& entry : result.model.report.unsupported) {
            if (!entry.element.starts_with("SkippedLayer:"))
                continue;
            const auto end = entry.element.rfind(':');
            if (end == std::string::npos || end <= 13)
                continue;
            const auto layer = entry.element.substr(13, end - 13);
            const auto found = functions.find(layer);
            if (found != functions.end() && !found->second.empty())
                entry.element = "SkippedLayer:" + layer + ":" + found->second;
        }
        if (records)
            for (const auto& record : mapped_records)
                records->push_back(
                    {record.layer, record.thickness_m, record.source, record.odb_value_m});
        return result;
    } catch (const std::exception& error) {
        if (records)
            records->clear();
        ImportResult result;
        result.error = "IMPORT_REJECTED: " + std::string(error.what());
        return result;
    }
}
} // namespace chipcae::geometry::ecad
