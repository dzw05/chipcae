#include "chipcae/geometry/ecad/ipc2581.hpp"
#include "chipcae/geometry/import_report.hpp"
#include "soldermask_opening_internal.hpp"
#include "via_rings.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <locale.h>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#ifdef __APPLE__
#include <xlocale.h>
#endif

namespace chipcae::geometry::ecad {
namespace {
constexpr std::string_view id_rule = "must match ^[a-z0-9_-]+$ (lowercase letters, digits, '_' "
                                     "or '-'; no dots, e.g. cu, fr4_eq)";
// Matches material/src/schema.cpp:295-302.
bool valid_material_id(std::string_view id) {
    if (id.empty())
        return false;
    for (const char c : id) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return false;
    }
    return true;
}
// Matches schema/src/stack.cpp:149-150 for Homogenized materials.
bool missing_homogenized_suffix(std::string_view material) {
    return !material.ends_with("_eq");
}
bool parse_string(const std::string& s, std::size_t& p, std::string& out) {
    if (p >= s.size() || s[p++] != '"')
        return false;
    out.clear();
    while (p < s.size()) {
        const char c = s[p++];
        if (c == '"')
            return true;
        if (c == '\\') {
            if (p == s.size())
                return false;
            const char escaped = s[p++];
            if (escaped == 'u') {
                auto hex4 = [&](unsigned& value) {
                    value = 0;
                    for (int i = 0; i < 4; ++i) {
                        if (p == s.size())
                            return false;
                        const char h = s[p++];
                        const int d = h >= '0' && h <= '9'   ? h - '0'
                                      : h >= 'a' && h <= 'f' ? h - 'a' + 10
                                      : h >= 'A' && h <= 'F' ? h - 'A' + 10
                                                             : -1;
                        if (d < 0)
                            return false;
                        value = 16 * value + static_cast<unsigned>(d);
                    }
                    return true;
                };
                unsigned value;
                if (!hex4(value))
                    return false;
                if (value >= 0xd800 && value <= 0xdbff) {
                    if (p + 2 > s.size() || s[p++] != '\\' || s[p++] != 'u')
                        return false;
                    unsigned low;
                    if (!hex4(low) || low < 0xdc00 || low > 0xdfff)
                        return false;
                    value = 0x10000 + (value - 0xd800) * 1024 + low - 0xdc00;
                } else if (value >= 0xdc00 && value <= 0xdfff)
                    return false;
                if (value < 0x80)
                    out.push_back(static_cast<char>(value));
                else {
                    if (value >= 0x10000)
                        out.push_back(static_cast<char>(0xf0 | (value >> 18)));
                    if (value >= 0x800)
                        out.push_back(static_cast<char>((value >= 0x10000 ? 0x80 : 0xe0) |
                                                        ((value >> 12) & 0x3f)));
                    out.push_back(
                        static_cast<char>((value >= 0x800 ? 0x80 : 0xc0) | ((value >> 6) & 0x3f)));
                    out.push_back(static_cast<char>(0x80 | (value & 0x3f)));
                }
                continue;
            }
            const std::string escapes = "\"\\/bfnrt";
            const std::string decoded = "\"\\/\b\f\n\r\t";
            const auto index = escapes.find(escaped);
            if (index != std::string::npos) {
                out.push_back(decoded[index]);
                continue;
            }
            if (escaped != '"' && escaped != '\\' && escaped != '/')
                return false;
            out.push_back(escaped);
        } else if (static_cast<unsigned char>(c) < 0x20) {
            return false;
        } else {
            out.push_back(c);
        }
    }
    return false;
}
void whitespace(const std::string& s, std::size_t& p) {
    while (p < s.size() && std::isspace(static_cast<unsigned char>(s[p])))
        ++p;
}
struct ViaMapEntry {
    std::string key, start, end;
    std::optional<double> diameter;
    double thickness = 0;
};
struct MaterialMap {
    std::map<std::string, std::string> mapping, bases;
    std::map<std::string, ViaMapEntry> via;
    std::string via_source;
};
// ASCII JSON-number grammar and locale-independent binary64 conversion, with full consumption.
bool positive_number(std::string_view text, double& value) {
    static const std::regex grammar(R"(-?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?)",
                                    std::regex::ECMAScript);
    if (!std::regex_match(text.begin(), text.end(), grammar))
        return false;
    // Older Apple libc++ lacks floating-point from_chars. Bound strtod_l to this token.
    const std::string token(text);
    char* end = nullptr;
#ifdef _WIN32
    const auto locale = _create_locale(LC_NUMERIC, "C");
    if (!locale)
        return false;
    value = _strtod_l(token.c_str(), &end, locale);
    _free_locale(locale);
#else
    const auto locale = newlocale(LC_NUMERIC_MASK, "C", nullptr);
    if (!locale)
        return false;
    value = strtod_l(token.c_str(), &end, locale);
    freelocale(locale);
#endif
    // ERANGE can also indicate a representable subnormal.
    return end == token.c_str() + token.size() && std::isfinite(value) && value > 0;
}

bool read_material_map(const std::filesystem::path& file, MaterialMap& map, std::string* error) {
    auto fail = [&](std::string message) {
        if (error)
            *error = std::move(message);
        return false;
    };
    std::ifstream input(file);
    if (!input)
        return fail("MATERIAL_MAPPING_MISSING: cannot open material map");
    const std::string text((std::istreambuf_iterator<char>(input)), {});
    std::size_t p = 0;
    whitespace(text, p);
    if (p == text.size() || text[p++] != '{')
        return fail("invalid material map: expected JSON object");
    auto& mapping = map.mapping;
    auto& bases = map.bases;
    whitespace(text, p);
    while (p < text.size() && text[p] != '}') {
        std::string name, id;
        if (!parse_string(text, p, name))
            return fail("invalid material map: expected string key");
        whitespace(text, p);
        if (p == text.size() || text[p++] != ':')
            return fail("invalid material map: expected ':'");
        whitespace(text, p);
        if (name == "via_plating_standard" || name.starts_with("via_plating_standard@"))
            return fail("invalid material map: via_plating_standard is not supported: " + name);
        if (name == "via_plating_thickness_m" || name.starts_with("via_plating_thickness_m@")) {
            ViaMapEntry entry;
            entry.key = name;
            const auto start = p;
            while (p < text.size() && text[p] != ',' && text[p] != '}' &&
                   !std::isspace(static_cast<unsigned char>(text[p])))
                ++p;
            if (!positive_number(std::string_view(text).substr(start, p - start), entry.thickness))
                return fail("invalid material map: invalid via plating thickness: " + name);
            if (name != "via_plating_thickness_m") {
                const auto pair = name.substr(std::string("via_plating_thickness_m@").size());
                const auto pipe = pair.find('|'), hash = pair.find('#');
                if (pipe == std::string::npos || pipe == 0 || pipe + 1 >= pair.size() ||
                    pair.find('|', pipe + 1) != std::string::npos ||
                    (hash != std::string::npos && hash <= pipe + 1))
                    return fail("invalid material map: invalid via layer pair: " + name);
                entry.start = pair.substr(0, pipe);
                entry.end =
                    pair.substr(pipe + 1, hash == std::string::npos ? hash : hash - pipe - 1);
                if (hash != std::string::npos) {
                    double diameter;
                    if (!positive_number(std::string_view(pair).substr(hash + 1), diameter))
                        return fail("invalid material map: invalid via diameter: " + name);
                    entry.diameter = diameter;
                }
            }
            map.via.insert_or_assign(name, std::move(entry));
        } else if (name == "via_plating_thickness_source") {
            if (!parse_string(text, p, map.via_source) || map.via_source.empty())
                return fail("invalid material map: via plating source must be a nonempty string");
        } else {
            if (!parse_string(text, p, id) || name.empty() || id.empty())
                return fail(
                    "invalid material map: material names and IDs must be nonempty strings");
            // Reserved base keys never participate in source-material lookup. Repeated
            // reserved keys use the last value; ordinary duplicate keys remain errors.
            if (name == "copper_base" || name.starts_with("copper_base@") ||
                name == "soldermask_opening")
                bases.insert_or_assign(std::move(name), std::move(id));
            else if (!mapping.emplace(std::move(name), std::move(id)).second)
                return fail("invalid material map: duplicate material name");
        }
        whitespace(text, p);
        if (p < text.size() && text[p] == ',') {
            ++p;
            whitespace(text, p);
        } else {
            break;
        }
    }
    if (p == text.size() || text[p++] != '}')
        return fail("invalid material map: expected '}'");
    whitespace(text, p);
    if (p != text.size())
        return fail("invalid material map: trailing data");

    if (!map.via.empty() && map.via_source.empty())
        return fail("invalid material map: missing via_plating_thickness_source");
    return true;
}
std::string folded(std::string s) {
    for (char& c : s)
        if (c >= 'a' && c <= 'z')
            c -= 'a' - 'A';
    return s;
}
std::string quoted(const std::vector<std::string>& keys) {
    std::string result;
    for (const auto& key : keys) {
        if (!result.empty())
            result += ", ";
        result += "\"" + key + "\"";
    }
    return result;
}
struct MaterialLookup {
    const std::string* id = nullptr;
    std::vector<std::string> tried, conflicts;
};
MaterialLookup
lookup_material(const EcadLayer& layer, const MaterialMap& map, bool copper_fallback) {
    MaterialLookup result;
    const auto& mapping = map.mapping;
    auto found = mapping.end();
    if (!layer.material.empty()) {
        result.tried.push_back(layer.material);
        found = mapping.find(layer.material);
        if (found == mapping.end()) {
            const auto source = folded(layer.material);
            for (auto it = mapping.begin(); it != mapping.end(); ++it)
                if (folded(it->first) == source) {
                    result.conflicts.push_back(it->first);
                    found = it;
                }
            if (result.conflicts.size() != 1)
                found = mapping.end();
        }
    }
    if (found == mapping.end()) {
        result.tried.push_back("layer:" + layer.name);
        found = mapping.find(result.tried.back());
    }
    if (found == mapping.end() && copper_fallback) {
        result.tried.push_back("copper");
        found = mapping.find(result.tried.back());
    }
    if (found != mapping.end())
        result.id = &found->second;
    return result;
}
bool apply_via_map(EcadModel& model,
                   const MaterialMap& map,
                   std::string* error,
                   detail::ViaFractionPolicy policy) {
    auto fail = [&](std::string message) {
        if (error)
            *error = "invalid material map: " + message;
        return false;
    };
    if (map.via.empty())
        return true;
    struct Hole {
        std::string id, start, end;
        double diameter;
        std::size_t index;
        bool file, slot;
        const ViaMapEntry* selected = nullptr;
    };
    std::vector<Hole> holes;
    for (const auto& via : model.vias)
        holes.push_back({via.id,
                         via.start_layer,
                         via.end_layer,
                         2 * via.outer_radius_dbu * model.dbu_m,
                         via.parse_index,
                         via.plating_source == "file",
                         via.slot_length_dbu > 0});
    for (const auto& via : model.vias_missing_plating)
        holes.push_back({via.id,
                         via.start_layer,
                         via.end_layer,
                         via.diameter_dbu * model.dbu_m,
                         via.parse_index,
                         false,
                         via.slot_length_dbu > 0});
    std::stable_sort(
        holes.begin(), holes.end(), [](const auto& a, const auto& b) { return a.index < b.index; });
    std::set<std::string> accounted_for;
    for (auto& hole : holes) {
        std::vector<const ViaMapEntry*> specific;
        for (const auto& [key, entry] : map.via) {
            if (!entry.start.empty() && (entry.start != hole.start || entry.end != hole.end))
                continue;
            if (entry.diameter) {
                // Compare against closed endpoints, avoiding cancellation at half-DBU boundaries.
                if (*entry.diameter < hole.diameter - .5 * model.dbu_m ||
                    *entry.diameter > hole.diameter + .5 * model.dbu_m)
                    continue;
                if (hole.slot) {
                    // A pair override may be accompanied by a round-hole key at the
                    // slot width. Tolerate that key but never select it for the slot.
                    if (map.via.contains(key.substr(0, key.find('#'))))
                        accounted_for.insert(key);
                    continue;
                }
                specific.push_back(&entry);
                accounted_for.insert(key);
            } else if (!hole.selected || !entry.start.empty())
                hole.selected = &entry;
        }
        if (specific.size() > 1) {
            std::string message =
                "multiple via_plating_thickness_m keys match via " + hole.id + ": ";
            for (std::size_t i = 0; i < specific.size(); ++i)
                message += (i ? ", " : "") + specific[i]->key;
            return fail(message);
        }
        if (!specific.empty())
            hole.selected = specific[0];
    }
    for (const auto& hole : holes)
        if (!hole.file && hole.selected &&
            hole.selected->thickness >= hole.diameter / 2 - .5 * model.dbu_m)
            return fail("via plating thickness >= hole radius: via " + hole.id + " key " +
                        hole.selected->key);
    // Unused keys must not mask a multiple match or an invalid effective thickness.
    for (const auto& [key, entry] : map.via)
        if (entry.diameter && !accounted_for.contains(key))
            return fail("via diameter key matches no hole: " + key);
    std::vector<PendingVia> remaining;
    for (const auto& pending : model.vias_missing_plating) {
        const auto hole = std::find_if(holes.begin(), holes.end(), [&](const auto& h) {
            return h.index == pending.parse_index;
        });
        if (hole == holes.end() || !hole->selected) {
            remaining.push_back(pending);
            continue;
        }
        Via via;
        via.id = pending.id;
        via.start_layer = pending.start_layer;
        via.end_layer = pending.end_layer;
        via.position = pending.position;
        via.parse_index = pending.parse_index;
        via.slot_length_dbu = pending.slot_length_dbu;
        via.slot_angle_rad = pending.slot_angle_rad;
        via.outer_radius_dbu = pending.diameter_dbu / 2;
        via.inner_radius_dbu = (hole->diameter / 2 - hole->selected->thickness) / model.dbu_m;
        via.plating_thickness_m = hole->selected->thickness;
        via.plating_source = "map";
        via.plating_reference = "map:" + map.via_source;
        auto find_layer = [&](const auto& name) {
            return std::find_if(model.layers.begin(),
                                model.layers.end(),
                                [&](const auto& layer) { return layer.name == name; }) -
                   model.layers.begin();
        };
        const auto a = find_layer(via.start_layer), b = find_layer(via.end_layer);
        for (auto i = std::min(a, b) + 1; i < std::max(a, b); ++i)
            if (!model.layers[static_cast<std::size_t>(i)].copper)
                via.dielectric_layers.push_back(static_cast<std::size_t>(i));
        model.vias.push_back(std::move(via));
    }
    const bool restored = remaining.size() != model.vias_missing_plating.size();
    model.vias_missing_plating = std::move(remaining);
    // Preserve source order when previously pending holes precede file-sourced holes.
    std::stable_sort(model.vias.begin(), model.vias.end(), [](const auto& a, const auto& b) {
        return a.parse_index < b.parse_index;
    });
    if (restored && !detail::rebuild_via_fractions(model, error, policy))
        return false;
    std::map<std::pair<std::size_t, std::size_t>, std::size_t> counts;
    for (const auto& pending : model.vias_missing_plating) {
        auto index = [&](const auto& name) {
            return static_cast<std::size_t>(
                std::find_if(model.layers.begin(),
                             model.layers.end(),
                             [&](const auto& layer) { return layer.name == name; }) -
                model.layers.begin());
        };
        ++counts[{index(pending.start_layer), index(pending.end_layer)}];
    }
    std::vector<UnsupportedElement> replacements;
    for (const auto& [pair, count] : counts) {
        UnsupportedElement item{};
        item.element = "ViaPlatingMissing:" + model.layers[pair.first].name + ":" +
                       model.layers[pair.second].name + ":" + std::to_string(count);
        replacements.push_back(std::move(item));
    }
    auto& report = model.report.unsupported;
    auto missing = [](const auto& item) {
        return item.code == "IMPORT_UNSUPPORTED_ELEMENT" &&
               item.element.starts_with("ViaPlatingMissing:");
    };
    const auto first = std::find_if(report.begin(), report.end(), missing);
    const auto position = static_cast<std::size_t>(first - report.begin());
    std::erase_if(report, missing);
    report.insert(report.begin() + static_cast<std::ptrdiff_t>(std::min(position, report.size())),
                  replacements.begin(),
                  replacements.end());
    return true;
}
bool restore_solder_masks_impl(EcadModel& model, const MaterialMap& map) {
    // Duplicate capture names share diagnostics, so neither capture can be restored safely.
    std::unordered_map<std::string, std::size_t> capture_counts;
    for (const auto& mask : model.omitted_masks)
        ++capture_counts[mask.layer.name];
    std::unordered_map<std::string, std::size_t> existing;
    for (std::size_t i = 0; i < model.layers.size(); ++i)
        existing.emplace(model.layers[i].name, i);
    std::unordered_set<std::string> restored;
    for (const auto& mask : model.omitted_masks)
        if (capture_counts.at(mask.layer.name) == 1 && !existing.contains(mask.layer.name) &&
            std::isfinite(mask.layer.thickness_m) && mask.layer.thickness_m > 0 &&
            lookup_material(mask.layer, map, false).id)
            restored.insert("SolderMask:" + mask.layer.name);
    if (restored.empty())
        return true;

    // The reader emits an omission record for every captured mask. Callers must not remove it
    // before restoration, including when a preexisting layer has the same name. Only unique
    // capture names can use its absence to identify a mask restored by an earlier call.
    std::unordered_set<std::string> pending;
    for (const auto& entry : model.report.unsupported)
        pending.insert(entry.element);
    // Include masks restored by earlier calls so original capture positions remain
    // meaningful when a later map selects additional masks, including equal slots.
    struct Placement {
        const OmittedMask* mask;
        std::size_t existing;
    };
    std::vector<Placement> placements;
    std::vector<bool> placed(model.layers.size(), false);
    std::unordered_set<std::string> seen;
    for (const auto& mask : model.omitted_masks) {
        if (capture_counts.at(mask.layer.name) != 1)
            continue;
        const auto found = existing.find(mask.layer.name);
        const auto element = "SolderMask:" + mask.layer.name;
        const bool previously_restored =
            found != existing.end() && !pending.contains(element) &&
            !model.layers[found->second].copper &&
            folded(model.layers[found->second].function) == "SOLDERMASK";
        if ((previously_restored || restored.contains(element)) &&
            seen.insert(mask.layer.name).second) {
            const auto index = found == existing.end() ? model.layers.size() : found->second;
            placements.push_back({&mask, index});
            if (index < placed.size())
                placed[index] = true;
        }
    }
    // Merge in insertion-slot order, retaining capture order for equal slots.
    std::stable_sort(placements.begin(), placements.end(), [](const auto& a, const auto& b) {
        return a.mask->position < b.mask->position;
    });
    std::vector<EcadLayer> layers;
    layers.reserve(model.layers.size() + restored.size());
    std::vector<std::size_t> remap(model.layers.size());
    auto append_mask = [&](const Placement& entry) {
        if (entry.existing < model.layers.size()) {
            remap[entry.existing] = layers.size();
            layers.push_back(std::move(model.layers[entry.existing]));
        } else {
            layers.push_back(entry.mask->layer);
            layers.back().copper = false;
            layers.back().polygons.clear();
        }
    };
    std::size_t position = 0, next = 0;
    for (std::size_t i = 0; i < model.layers.size(); ++i) {
        if (placed[i])
            continue;
        while (next < placements.size() && placements[next].mask->position <= position)
            append_mask(placements[next++]);
        remap[i] = layers.size();
        layers.push_back(std::move(model.layers[i]));
        ++position;
    }
    while (next < placements.size())
        append_mask(placements[next++]);
    model.layers = std::move(layers);
    // Insertion changes only indices of existing via data, never its geometry,
    // fractions, crossed layers or diagnostics.
    for (auto& via : model.vias)
        for (auto& index : via.dielectric_layers)
            if (index < remap.size())
                index = remap[index];
    for (auto& cell : model.via_fractions)
        if (cell.layer < remap.size())
            cell.layer = remap[cell.layer];
    std::erase_if(model.report.unsupported,
                  [&](const auto& entry) { return restored.contains(entry.element); });
    return true;
}
} // namespace

bool detail::validate_material_map_file(const std::filesystem::path& file, std::string* error) {
    MaterialMap map;
    return read_material_map(file, map, error);
}

bool restore_solder_masks(EcadModel& model,
                          const std::filesystem::path& material_map,
                          std::string* error) {
    MaterialMap map;
    if (!read_material_map(material_map, map, error))
        return false;
    return restore_solder_masks_impl(model, map);
}

bool detail::restore_solder_masks_openings(EcadModel& model,
                                           const std::filesystem::path& material_map,
                                           SoldermaskOpeningContext& context,
                                           std::string* error) {
    MaterialMap map;
    if (!read_material_map(material_map, map, error))
        return false;
    if (!restore_solder_masks_impl(model, map))
        return false;
    const auto fill = map.bases.find("soldermask_opening");
    std::map<std::string, std::size_t> captures;
    for (const auto& mask : model.omitted_masks)
        ++captures[mask.layer.name];
    // Run even when public restoration had no new layers: a repeated call may enable
    // masks restored by an earlier mapping, without changing their insertion order.
    for (auto& [name, opening] : context.layers) {
        opening.enabled = false;
        opening.fill_material.clear();
        if (fill == map.bases.end() || opening.openings.empty() || captures[name] != 1)
            continue;
        const auto found =
            std::find_if(model.layers.begin(), model.layers.end(), [&](const auto& layer) {
                return layer.name == name && !layer.copper &&
                       folded(layer.function) == "SOLDERMASK";
            });
        const bool omitted =
            std::any_of(model.report.unsupported.begin(),
                        model.report.unsupported.end(),
                        [&](const auto& entry) { return entry.element == "SolderMask:" + name; });
        if (found == model.layers.end() || omitted)
            continue;
        opening.enabled = true;
        opening.fill_material = fill->second;
    }
    std::map<std::uint64_t, std::size_t> next_reference;
    std::erase_if(model.report.unsupported, [&](const auto& entry) {
        if (entry.element != "StandardPrimitiveRef")
            return false;
        const auto found = context.spr_references.find(entry.line);
        if (found == context.spr_references.end())
            return false;
        auto& references = found->second;
        auto& next = next_reference[entry.line];
        while (next < references.size() && references[next].consumed)
            ++next;
        if (next == references.size())
            return false;
        auto& reference = references[next++];
        reference.consumed = detail::enabled_opening(&context, reference.layer) != nullptr;
        return reference.consumed;
    });
    context.spr_defect_ids.clear();
    for (const auto& [line, references] : context.spr_references) {
        const auto base_id = "board/StandardPrimitiveRef/" + std::to_string(line);
        const auto id = [&](std::size_t occurrence) {
            return base_id + (occurrence ? "/" + std::to_string(occurrence) : "");
        };
        std::size_t remaining = 0;
        for (std::size_t original = 0; original < references.size(); ++original) {
            if (references[original].consumed)
                continue;
            if (remaining != original)
                context.spr_defect_ids.emplace(id(remaining), id(original));
            ++remaining;
        }
    }
    return true;
}

void detail::restore_soldermask_opening_defect_ids(std::vector<Defect>& defects,
                                                   const SoldermaskOpeningContext& context) {
    for (auto& defect : defects) {
        const auto found = context.spr_defect_ids.find(defect.defect_id);
        if (found != context.spr_defect_ids.end())
            defect.defect_id = found->second;
    }
}

namespace {
bool apply_material_map_impl(EcadModel& model,
                             const std::filesystem::path& file,
                             std::string* error,
                             detail::ViaFractionPolicy policy) {
    auto fail = [&](std::string message) {
        if (error)
            *error = std::move(message);
        return false;
    };
    MaterialMap map;
    if (!read_material_map(file, map, error))
        return false;
    const auto& bases = map.bases;
    std::vector<std::string> layer_errors(model.layers.size());
    std::vector<bool> mapped(model.layers.size(), false);
    for (std::size_t i = 0; i < model.layers.size(); ++i) {
        auto& layer = model.layers[i];
        const auto lookup = lookup_material(layer, map, layer.copper);
        if (lookup.id) {
            (layer.copper ? layer.metal : layer.material) = *lookup.id;
            mapped[i] = true;
            continue;
        }
        std::string entry = layer.name + " (tried: " + quoted(lookup.tried);
        if (lookup.conflicts.size() > 1)
            entry += "; case-conflict: " + quoted(lookup.conflicts);
        layer_errors[i] = entry + ")";
    }
    // Resolve bases only after every dielectric has its mapped ID. Scan original
    // indices, including failed dielectrics. Source order never breaks a tie
    // (ruling 12-30 20:45): equidistant neighbours with the same mapped ID agree;
    // otherwise the neighbour on the board-interior side (the only side holding
    // other copper) wins, so mirrored or reversed stacks keep the same physical
    // base. An undecidable tie between different IDs needs copper_base@<layer>;
    // the global copper_base never masks it (ruling 12-30, option B).
    for (std::size_t i = 0; i < model.layers.size(); ++i) {
        auto& layer = model.layers[i];
        if (!layer.copper)
            continue;
        layer.material.clear();
        std::vector<std::string> tried{"copper_base@" + layer.name};
        auto base = bases.find(tried.back());
        if (base != bases.end()) {
            layer.material = base->second;
            continue;
        }
        const std::size_t none = model.layers.size();
        std::size_t above = none, below = none;
        for (std::size_t d = 1; d < model.layers.size() && above == none && below == none; ++d) {
            if (i >= d && !model.layers[i - d].copper)
                above = i - d;
            if (i + d < model.layers.size() && !model.layers[i + d].copper)
                below = i + d;
        }
        std::size_t nearest = above != none ? above : below;
        std::vector<std::string> conflict;
        if (above != none && below != none) {
            tried.push_back("layer:" + model.layers[above].name);
            tried.push_back("layer:" + model.layers[below].name);
            const bool both = mapped[above] && mapped[below];
            if (both && model.layers[above].material == model.layers[below].material) {
                layer.material = model.layers[above].material;
                continue;
            }
            bool copper_above = false, copper_below = false;
            for (std::size_t j = 0; j < model.layers.size(); ++j)
                if (j != i && model.layers[j].copper)
                    (j < i ? copper_above : copper_below) = true;
            if (copper_above != copper_below) {
                nearest = copper_above ? above : below;
            } else {
                nearest = none;
                if (both)
                    conflict = {model.layers[above].material, model.layers[below].material};
            }
        } else if (nearest != none) {
            tried.push_back("layer:" + model.layers[nearest].name);
        }
        if (nearest != none && mapped[nearest]) {
            layer.material = model.layers[nearest].material;
            continue;
        }
        if (!conflict.empty()) {
            if (layer_errors[i].empty())
                layer_errors[i] = layer.name + " (tried: " + quoted(tried) +
                                  "; equidistant-base-conflict: " + quoted(conflict) + ")";
            continue;
        }
        // A failed neighbour never supplies its source name. Global fallback can
        // supply the base, but that neighbour still makes the entire map fail.
        tried.push_back("copper_base");
        base = bases.find(tried.back());
        if (base != bases.end())
            layer.material = base->second;
        else if (layer_errors[i].empty())
            layer_errors[i] = layer.name + " (tried: " + quoted(tried) + ")";
    }
    std::vector<std::string> missing;
    for (auto& entry : layer_errors)
        if (!entry.empty())
            missing.push_back(std::move(entry));
    if (!missing.empty()) {
        std::string message =
            "MATERIAL_MAPPING_MISSING: " + std::to_string(missing.size()) + " layer(s) unmapped: ";
        for (std::size_t i = 0; i < missing.size(); ++i)
            message += (i ? "; " : "") + missing[i];
        return fail(message);
    }
    return apply_via_map(model, map, error, policy);
}
} // namespace
bool apply_material_map(EcadModel& model, const std::filesystem::path& file, std::string* error) {
    return apply_material_map_impl(model, file, error, detail::ViaFractionPolicy::FullModel);
}
bool detail::apply_material_map_ipc_export(EcadModel& model,
                                           const std::filesystem::path& file,
                                           std::string* error) {
    return apply_material_map_impl(model, file, error, ViaFractionPolicy::IpcFileExport);
}
bool validate_mapped_targets(const EcadModel& model, std::string* error) {
    auto fail = [&](const EcadLayer& layer,
                    std::string_view field,
                    const std::string& id,
                    std::string_view reason) {
        if (error)
            *error = "layer '" + layer.name + "' " + std::string(field) + " '" + id +
                     "': " + std::string(reason);
        return false;
    };
    for (const auto& layer : model.layers) {
        if ((!layer.copper || !layer.material.empty()) && !valid_material_id(layer.material))
            return fail(layer, "material", layer.material, id_rule);
        if (layer.copper && !layer.metal.empty() && !valid_material_id(layer.metal))
            return fail(layer, "metal", layer.metal, id_rule);
    }
    for (const auto& layer : model.layers)
        if (!layer.copper && missing_homogenized_suffix(layer.material))
            return fail(
                layer, "material", layer.material, "homogenized material must end with _eq");
    return true;
}
bool detail::validate_mapped_targets_openings(const EcadModel& model,
                                              const SoldermaskOpeningContext& context,
                                              std::string* error) {
    if (!validate_mapped_targets(model, error))
        return false;
    for (const auto& layer : model.layers) {
        const auto* opening = enabled_opening(&context, layer.name);
        if (opening && !valid_material_id(opening->fill_material)) {
            if (error)
                *error = "layer '" + layer.name + "' fill material '" + opening->fill_material +
                         "': " + std::string(id_rule);
            return false;
        }
    }
    return true;
}

} // namespace chipcae::geometry::ecad
