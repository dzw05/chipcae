#include "chipcae/io/file_sha256.hpp"
#include "detail.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <jsoncons/json_cursor.hpp>
#include <limits>
#include <set>

namespace chipcae::mesh::screen_real_trace {
namespace detail {
std::string digest(std::string_view bytes) {
    io::file_sha256_detail::Sha256 hash;
    hash.update(bytes.data(), bytes.size());
    return hash.hex_final();
}

std::string read_file(const fs::path& path, const std::string& field) {
    if (!fs::is_regular_file(path))
        integrity(field, "regular file required");
    auto size = fs::file_size(path);
    if (size > std::string{}.max_size() || size > std::numeric_limits<std::streamsize>::max())
        invalid(field, "length overflow");
    std::ifstream stream(path, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!stream.read(bytes.data(), static_cast<std::streamsize>(size)) ||
        stream.peek() != std::char_traits<char>::eof() || stream.bad())
        integrity(field, "incomplete or changing file");
    return bytes;
}

void write_file(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
}

// Consume keys before constructing a DOM. The DOM's duplicate-key policy would
// otherwise hide conflicting authorization, references and geometry.
static Json value(jsoncons::json_string_cursor& cursor, const std::string& path) try {
    using Event = jsoncons::staj_event_type;
    const auto& e = cursor.current();
    switch (e.event_type()) {
    case Event::begin_object: {
        Json result;
        cursor.next();
        while (!cursor.done() && cursor.current().event_type() == Event::key) {
            auto key = cursor.current().get<std::string>();
            const auto child = path + "/" + key;
            if (result.contains(key))
                invalid(child, "duplicate key");
            try {
                cursor.next();
            } catch (const std::exception& error) {
                invalid(child, error.what());
            }
            result[key] = value(cursor, child);
            cursor.next();
        }
        if (cursor.done() || cursor.current().event_type() != Event::end_object)
            invalid(path, "unterminated object");
        return result;
    }
    case Event::begin_array: {
        Json result = array();
        cursor.next();
        while (!cursor.done() && cursor.current().event_type() != Event::end_array) {
            result.push_back(value(cursor, path + "/" + std::to_string(result.size())));
            cursor.next();
        }
        if (cursor.done())
            invalid(path, "unterminated array");
        return result;
    }
    case Event::int64_value:
        return e.get<std::int64_t>();
    case Event::uint64_value:
        return e.get<std::uint64_t>();
    case Event::bool_value:
        return e.get<bool>();
    case Event::null_value:
        return Json::null();
    case Event::string_value: {
        auto s = e.get<std::string>();
        if (e.tag() == jsoncons::semantic_tag::none)
            return s;
        if (e.tag() != jsoncons::semantic_tag::bigdec)
            invalid(path, "integer overflow");
        double number;
        auto end = s.data() + s.size();
        auto parsed = std::from_chars(s.data(), end, number);
        if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(number))
            invalid(path, "binary64 required");
        return number;
    }
    default:
        invalid(path, "invalid JSON value");
    }
} catch (const std::exception& error) {
    invalid(path, error.what());
}

Json parse_json(const std::string& bytes, const std::string& field) try {
    if (bytes.starts_with("\xef\xbb\xbf"))
        invalid(field, "UTF-8 without BOM required");
    jsoncons::json_options options;
    options.lossless_number(true).allow_comments(false).max_nesting_depth(64);
    jsoncons::json_string_cursor cursor(bytes, options, jsoncons::strict_json_parsing{});
    if (cursor.done())
        invalid(field, "empty file");
    Json result = value(cursor, field);
    cursor.check_done();
    return result;
} catch (const std::exception& error) {
    invalid(field, error.what());
}
} // namespace detail

using namespace detail;
namespace {
using Keys = std::initializer_list<std::string_view>;
bool includes(Keys keys, std::string_view key) {
    return std::find(keys.begin(), keys.end(), key) != keys.end();
}

void fields(const Json& j, const std::string& path, Keys required, Keys optional = {}) {
    if (!j.is_object())
        invalid(path, "object required");
    for (const auto& item : j.object_range())
        if (!includes(required, item.key()) && !includes(optional, item.key()))
            invalid(path + "/" + item.key(), "unexpected key");
    for (auto key : required)
        if (!j.contains(key))
            invalid(path + "/" + std::string(key), "missing key");
}

std::string string(const Json& j, const std::string& path, Keys values = {}) {
    if (!j.is_string())
        invalid(path, "string required");
    auto s = j.as<std::string>();
    if (s.find_first_not_of(" \t\r\n") == std::string::npos || s.find('\0') != std::string::npos ||
        (values.size() && !includes(values, s)))
        invalid(path, "empty or unknown value");
    return s;
}

void list(const Json& j, const std::string& path, std::size_t minimum = 1) {
    if (!j.is_array() || j.size() < minimum)
        invalid(path, "missing or short array");
}

double number(const Json& j, const std::string& path, bool positive = false) {
    if (!j.is_number() || !std::isfinite(j.as<double>()) || (positive && !(j.as<double>() > 0)))
        invalid(path, positive ? "finite positive scalar required" : "finite number required");
    return j.as<double>();
}

std::array<double, 2> point(const Json& j, const std::string& path) {
    if (!j.is_array() || j.size() != 2)
        invalid(path, "coordinate pair required");
    return {number(j.at(0), path), number(j.at(1), path)};
}

FileRef reference(const Json& j,
                  const fs::path& root,
                  const std::string& field,
                  std::set<std::string>& names) {
    fields(j, field, {"logical_name", "path", "length", "sha256"});
    auto name = string(j.at("logical_name"), field);
    if (!names.insert(name).second)
        integrity(field, "duplicate logical name " + name);
    const auto& length = j.at("length");
    if (!length.is_uint64() || length.as<std::uint64_t>() > 9007199254740991ULL)
        invalid(field, "length must be a safe unsigned integer");
    auto hash = string(j.at("sha256"), field);
    if (hash.size() != 64 || hash.find_first_not_of("0123456789abcdef") != std::string::npos)
        invalid(field, "invalid SHA-256");
    return {root / string(j.at("path"), field), name, hash, length.as<std::uint64_t>()};
}

void files(ManifestV1& m, const fs::path& root) {
    const auto& j = m.inventory;
    std::set<std::string> names;
    std::map<std::string, FileRef> refs;
    for (std::string key : {"authorization", "originals", "material_map", "recovery"}) {
        if (!j.contains(key)) {
            if (key != "recovery")
                m.missing.push_back(key);
            continue;
        }
        const auto& entry = j.at(key);
        if (key == "originals") {
            list(entry, key, 0);
            if (entry.empty()) {
                m.missing.push_back(key);
                continue;
            }
            for (const auto& item : entry.array_range())
                refs.emplace(key, reference(item, root, key, names));
            if (entry.size() != 1)
                throw Error{key, "UNSUPPORTED use one IPC XML or ODB++ archive"};
        } else {
            refs.emplace(key, reference(entry, root, key, names));
        }
    }

    // Check authorization first, before even probing the artwork. Keep the
    // verified bytes for the reader so reopening an external path cannot
    // silently substitute a different ECAD input.
    std::vector<fs::path> checked;
    for (std::string key : {"authorization", "originals", "material_map", "recovery"}) {
        if (!refs.contains(key)) {
            if (key == "authorization")
                return;
            continue;
        }
        const auto& ref = refs.at(key);
        if (!fs::exists(ref.path) && (key == "authorization" || key == "originals")) {
            m.missing.push_back(key);
            if (key == "authorization")
                return;
            continue;
        }
        if (!fs::is_regular_file(ref.path) || fs::file_size(ref.path) != ref.length)
            integrity(key, "reference length or file type mismatch");
        for (const auto& previous : checked)
            if (fs::equivalent(previous, ref.path))
                integrity(key, "file reused for different roles");
        checked.push_back(ref.path);
        auto bytes = read_file(ref.path, key);
        if (bytes.size() != ref.length || digest(bytes) != ref.sha256)
            integrity(key, "length or SHA-256 mismatch");
        m.input_bytes += ref.length;
        if (bytes.empty() ||
            (key == "authorization" && bytes.find_first_not_of(" \t\r\n") == std::string::npos)) {
            if (key == "authorization" || key == "originals") {
                m.missing.push_back(key);
                if (key == "authorization")
                    return;
                continue;
            }
            invalid(key, "empty evidence");
        }
        if (key == "originals")
            m.raw_layout = std::move(bytes);
        if (key == "material_map") {
            if (!parse_json(bytes, key).is_object())
                invalid(key, "expected a material map");
            m.material_map = std::move(bytes);
        }
    }
}

void grid(ManifestV1& m, const Json& axes) {
    fields(axes, "grid_m", {"x", "y", "z"});
    m.cells = 1;
    // On a Cartesian grid the extrema occur at combinations of axis extrema.
    long double smallest = 1, largest = 1;
    for (std::size_t d = 0; d < 3; ++d) {
        const std::string key(1, "xyz"[d]);
        const auto& values = axes.at(key);
        auto path = "grid_m/" + key;
        list(values, path, 2);
        if (values.size() - 1 > std::numeric_limits<std::uint32_t>::max() / m.cells)
            invalid(path, "cell count overflow");
        m.cells *= values.size() - 1;
        auto& axis = m.axes_m[d];
        double narrowest = std::numeric_limits<double>::max(), widest = 0;
        for (const auto& v : values.array_range()) {
            double x = number(v, path);
            if (!axis.empty()) {
                const double width = x - axis.back();
                if (!(width > 0) || !std::isfinite(width))
                    invalid(path, "strictly increasing finite intervals required");
                narrowest = std::min(narrowest, width);
                widest = std::max(widest, width);
            }
            axis.push_back(x);
        }
        smallest *= narrowest;
        largest *= widest;
    }
    if (largest > std::numeric_limits<double>::max() || !(static_cast<double>(smallest) > 0))
        invalid("grid_m", "cell volume outside positive binary64 range");
    if (m.cells > 1000000)
        throw Error{"grid_m", "BUDGET_EXCEEDED I25 structured cell limit"};
    const auto& z = m.axes_m[2];
    if (z.front() != 0)
        invalid("grid_m/z", "stack must start at zero");
    auto next = std::next(z.begin());
    double total_um = 0;
    for (const auto& l : m.layers) {
        total_um += l.thickness_um;
        next = std::find_if(next, z.end(), [&](double value) {
            return value == total_um / 1e6 || value == total_um * 1e-6;
        });
        if (next == z.end())
            invalid("grid_m/z", "missing interface after " + l.id);
        ++next;
    }
    if (next != z.end())
        invalid("grid_m/z", "outside stack");
}

void materials(ManifestV1& m) {
    auto& items = m.inventory.at("materials");
    list(items, "materials");
    std::map<std::string, Json> sorted;
    for (const auto& item : items.array_range()) {
        const auto path = "materials/" + std::to_string(sorted.size());
        fields(item, path, {"material_id", "k_W_mK", "source"});
        auto id = string(item.at("material_id"), path);
        string(item.at("source"), path + "/source");
        double k = number(item.at("k_W_mK"), path + "/k_W_mK", true);
        if (!m.conductivity.emplace(id, k).second)
            invalid(path, "duplicate material_id");
        sorted.emplace(id, item);
    }
    items = array();
    for (auto& [id, item] : sorted)
        items.push_back(std::move(item));
}

void geometry(ManifestV1& m) {
    const auto& j = m.inventory;
    std::set<std::string> layers, ids;
    list(j.at("layers"), "layers");
    for (const auto& l : j.at("layers").array_range()) {
        auto path = "layers/" + std::to_string(layers.size());
        fields(l, path, {"layer_id", "material_id", "thickness_um", "copper_thickness_um"});
        LayerV1 layer{string(l.at("layer_id"), path),
                      string(l.at("material_id"), path),
                      number(l.at("thickness_um"), path, true),
                      number(l.at("copper_thickness_um"), path)};
        if (!layers.insert(layer.id).second || !m.conductivity.contains(layer.material) ||
            layer.copper_thickness_um < 0 || layer.copper_thickness_um > layer.thickness_um)
            invalid(path, "duplicate layer, unknown material or invalid copper thickness");
        m.layers.push_back(layer);
    }
    if (!j.contains("connection_source"))
        m.missing.push_back("connection_source");
    else
        string(j.at("connection_source"), "connection_source");
    if (!j.contains("connections")) {
        m.missing.push_back("connections");
        return;
    }
    list(j.at("connections"), "connections", 0);
    for (const auto& c : j.at("connections").array_range()) {
        auto path = "connections/" + std::to_string(ids.size());
        fields(c,
               path,
               {"connection_id", "feature", "first", "last", "metal", "ownership", "section"});
        ConnectionV1 entry;
        entry.id = string(c.at("connection_id"), path);
        entry.feature = string(c.at("feature"), path + "/feature", {"via", "tsv", "bump", "ball"});
        entry.first = string(c.at("first"), path);
        entry.last = string(c.at("last"), path);
        entry.metal = string(c.at("metal"), path);
        if (!ids.insert(entry.id).second || !layers.contains(entry.first) ||
            !layers.contains(entry.last) || !m.conductivity.contains(entry.metal))
            invalid(path, "duplicate ID or unresolved endpoint/metal");
        const auto& section = c.at("section");
        path += "/section";
        if (string(c.at("ownership"), path, {"imported", "supplemental"}) == "imported") {
            fields(section, path, {"center_um", "diameter_um", "wall_um"});
            if (entry.feature != "via")
                invalid(path, "only drilled vias may be imported");
            entry.section = DrillV1{point(section.at("center_um"), path),
                                    number(section.at("diameter_um"), path, true),
                                    number(section.at("wall_um"), path, true)};
        } else {
            fields(section, path, {"rings_um"});
            const auto& rings = section.at("rings_um");
            list(rings, path);
            ConnectionV1::Rings result;
            for (const auto& ring : rings.array_range()) {
                list(ring, path, 3);
                auto& out = result.emplace_back();
                for (const auto& p : ring.array_range())
                    out.push_back(point(p, path));
            }
            entry.section = std::move(result);
        }
        m.connections.push_back(std::move(entry));
    }
}
} // namespace

Expected<ManifestV1> load_manifest(const fs::path& path) try {
    ManifestV1 m;
    auto bytes = read_file(path, "manifest");
    m.input_bytes = bytes.size();
    m.manifest_sha256 = digest(bytes);
    auto& j = m.inventory;
    j = parse_json(bytes, "manifest");
    fields(j,
           "manifest",
           {"schema",
            "source",
            "layers",
            "materials",
            "material_map",
            "import_products",
            "grid_m",
            "representation"},
           {"originals", "authorization", "connection_source", "connections", "recovery"});
    string(j.at("schema"), "schema", {"chipcae.screen-trace-real/1"});
    const auto& source = j.at("source");
    fields(source, "source", {"id", "kind", "format"});
    string(source.at("id"), "source/id");
    string(source.at("kind"), "source/kind", {"synthetic", "board"});
    m.format = string(source.at("format"), "source/format", {"ipc2581", "odb++"});
    m.representation =
        string(j.at("representation"), "representation", {"diag3", "scalar", "inplane2_kz"});
    if (m.representation == "inplane2_kz")
        return Error{"representation", "UNSUPPORTED inplane2_kz"};
    const auto& products = j.at("import_products");
    fields(products, "import_products", {"stack", "polyset"});
    std::set<std::string> used{"arrays", "evidence.json", "evidence.sha256", "inputs"};
    auto filename = [&](const std::string& key) {
        auto name = string(products.at(key), "import_products/" + key);
        if (name.front() == '.' ||
            name.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") !=
                std::string::npos ||
            !used.insert(name).second)
            invalid("import_products/" + key, "unsafe or conflicting filename");
        return name;
    };
    m.stack_name = filename("stack");
    m.polyset_name = filename("polyset");
    materials(m);
    geometry(m);
    grid(m, j.at("grid_m"));
    j.erase("grid_m");
    files(m, path.parent_path());
    return m;
} catch (const Error& e) {
    return e;
} catch (const std::exception& e) {
    return Error{"manifest", std::string("INPUT_INVALID ") + e.what()};
}
} // namespace chipcae::mesh::screen_real_trace
