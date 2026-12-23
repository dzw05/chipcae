#include "check.hpp"

#include <jsoncons/json_cursor.hpp>
#include <limits>
#include <set>

namespace chipcae::mesh::screen_patch_check::v1 {
Json parse(std::string_view text) {
    using E = jsoncons::staj_event_type;
    std::vector<std::set<std::string>> keys;
    for (jsoncons::json_string_cursor cursor{text}; !cursor.done(); cursor.next()) {
        const auto& e = cursor.current();
        if (e.event_type() == E::begin_object)
            keys.emplace_back();
        if (e.event_type() == E::end_object)
            keys.pop_back();
        if (e.event_type() == E::key)
            require(keys.back().insert(e.get<std::string>()).second, "duplicate JSON key");
    }
    return Json::parse(text);
}
double number(const Json& value) {
    require(value.is_double() || value.is_int64() || value.is_uint64(), "number required");
    return finite(value.as<double>());
}
Index integer(const Json& value) {
    require(value.is_int64(), "integer required");
    return value.as<Index>();
}
std::string key(const Json& value) {
    require(value.is_string() && !value.as_string_view().empty(), "empty or invalid identifier");
    return value.as<std::string>();
}
namespace {
const Json& list(const Json& value, const char* name) {
    const auto& a = value.at(name);
    require(a.is_array(), "array required");
    return a;
}
Index id(const Json& value) {
    auto x = integer(value);
    require(x >= 0, "negative identifier");
    return x;
}
template <class T, std::size_t N, class Read>
std::array<T, N> read(const Json& values, Read get) {
    require(values.is_array() && values.size() == N, "wrong tuple size");
    std::array<T, N> out{};
    for (std::size_t i = 0; i < N; ++i)
        out[i] = get(values[i]);
    return out;
}
Index coordinate(const Json& value) {
    auto x = integer(value);
    // All endpoint sums and differences must remain exact in f8.
    constexpr Index limit = Index{1} << 51;
    require(x >= -limit && x <= limit, "coordinate overflow");
    return x;
}
template <std::size_t N>
auto bounds(const Json& value) {
    auto box = read<Index, N>(value, coordinate);
    Index volume = 1;
    for (std::size_t d = 0; d < N / 2; ++d) {
        auto width = box[d + N / 2] - box[d];
        require(width > 0 && volume <= std::numeric_limits<Index>::max() / width,
                "nonpositive span or overflow");
        volume *= width;
    }
    return box;
}
Block block(const Json& value) {
    return {id(value.at("block_id")),
            bounds<6>(value.at("box")),
            key(value.at("layer")),
            key(value.at("material"))};
}
} // namespace
InputV1 decode(const Json& x) {
    require(x.is_object() && key(x.at("schema")) == "patch-check/1", "unsupported schema");
    InputV1 v(x);
    v.domain = bounds<6>(x.at("domain"));
    v.shape = x.contains("shape") ? read<Index, 3>(x.at("shape"), integer)
                                  : std::array<Index, 3>{1, 1, 1};
    v.scale = number(x.at("length_scale_si"));
    require(v.scale > 0, "invalid scale");
    v.a = number(x.at("a"));
    v.k = read<double, 3>(x.at("K"), number);
    v.b = read<double, 3>(x.at("b"), number);
    double volume = 1;
    for (int d = 0; d < 3; ++d) {
        auto span = v.domain[d + 3] - v.domain[d];
        require(v.shape[d] > 0 && span % v.shape[d] == 0 && v.k[d] > 0,
                "invalid shape or conductivity");
        volume = finite(volume * finite(span * v.scale));
        finite(v.b[d] * v.k[d]);
    }
    require(volume > 0, "volume underflow");
    for (const auto& b : list(x, "blocks").array_range())
        v.blocks.push_back(block(b));
    for (const auto& p : list(x, "patches").array_range())
        v.patches.push_back(bounds<6>(p));
    for (const auto& c : list(x, "cells").array_range()) {
        v.cells.push_back(
            {block(c), id(c.at("cell_id")), id(c.at("original")), number(c.at("temperature"))});
    }
    for (const auto& f : list(x, "faces").array_range()) {
        Index axis = integer(f.at("axis"));
        require(axis >= 0 && axis < 3, "invalid axis");
        auto normal = read<int, 3>(f.at("normal"), [](const Json& a) {
            auto n = integer(a);
            require(n >= -1 && n <= 1, "invalid normal");
            return static_cast<int>(n);
        });
        v.faces.push_back({id(f.at("face_id")),
                           coordinate(f.at("plane")),
                           id(f.at("left")),
                           f.at("right").is_null() ? -1 : id(f.at("right")),
                           static_cast<int>(axis),
                           bounds<4>(f.at("rectangle")),
                           normal,
                           number(f.at("flux"))});
    }
    const auto& ref = x.at("reference");
    require(ref.is_object() && bits(number(ref.at("cell_balance")), 0), "invalid source reference");
    require(!ref.contains("center_temperature") ||
                (!ref.contains("temperatures") && !ref.contains("fluxes")),
            "ambiguous reference");
    if (ref.contains("center_temperature")) {
        require(!x.contains("shape") && v.shape == std::array<Index, 3>{1, 1, 1},
                "single-cell reference only");
        number(ref.at("center_temperature"));
    } else {
        for (auto name : {"temperatures", "fluxes"}) {
            const auto& a = list(ref, name);
            require(!a.empty(), "missing reference");
            for (const auto& z : a.array_range())
                number(z);
        }
    }
    if (x.contains("coarse_face") || x.contains("fine_faces")) {
        const auto& parent = x.at("coarse_face");
        number(parent.at("area"));
        number(ref.at("child_area"));
        auto rectangle = [](const Json& r) {
            auto p = read<double, 4>(r.at("rectangle"), number);
            require(p[0] < p[2] && p[1] < p[3], "invalid rectangle");
        };
        rectangle(parent);
        for (const auto& f : list(x, "fine_faces").array_range()) {
            id(f.at("face_id"));
            rectangle(f);
        }
    }
    return v;
}
ValidationReport validate_input(const InputV1& v) {
    if (v.blocks.empty() || v.cells.empty() || v.faces.empty())
        return {false, "empty mesh"};
    std::set<Index> blocks, cells, faces;
    Index last = -1;
    for (const auto& b : v.blocks) {
        if (b.source <= last)
            return {false, "unordered or duplicate block_id"};
        blocks.insert(b.source);
        last = b.source;
    }
    const auto& ref = v.document.at("reference");
    for (const auto& c : v.cells) {
        if (!cells.insert(c.id).second || !blocks.contains(c.region.source) ||
            c.original >= v.shape[0] * v.shape[1] * v.shape[2])
            return {false, "invalid cell reference"};
        if (ref.contains("temperatures") &&
            static_cast<std::size_t>(c.id) >= ref.at("temperatures").size())
            return {false, "missing cell reference"};
    }
    for (const auto& f : v.faces) {
        if (!faces.insert(f.id).second || !cells.contains(f.left) ||
            (f.right != -1 && !cells.contains(f.right)))
            return {false, "invalid face reference"};
        if (ref.contains("fluxes") && static_cast<std::size_t>(f.id) >= ref.at("fluxes").size())
            return {false, "missing flux reference"};
    }
    return {true, ""};
}
ValidationReport validate_input(std::string_view text) {
    try {
        auto x = parse(text);
        return validate_input(decode(x));
    } catch (const std::exception& e) {
        return {false, e.what()};
    }
}
} // namespace chipcae::mesh::screen_patch_check::v1
