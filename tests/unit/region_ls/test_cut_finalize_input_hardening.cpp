#include "chipcae/mesh/cut/outline_cut.hpp"
#include "region_cut_support.hpp"

#include <bit>
#include <cstdint>
#include <string>
#include <type_traits>

namespace {
using namespace chipcae;
using namespace chipcae::mesh;
using namespace chipcae::mesh::cut;

void check(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}

// Each case runs independently so a missing empty-array guard cannot hide
// malformed-input failures (or a failure on a different entry path).
struct Cases {
    int passed = 0, failed = 0;
    template <class F>
    void run(const std::string& name, F f) {
        try {
            f();
            ++passed;
        } catch (const std::exception& e) {
            ++failed;
            std::cerr << "FAIL " << name << ": " << e.what() << '\n';
        }
    }
    void report(const char* group) const {
        std::cout << group << ": " << passed << " passed, " << failed << " failed\n";
    }
};

// Recursive value serialization: no padding, addresses, decimal formatting, or
// floating point ==. All Real comparisons preserve signed zero and NaN
// payloads.
struct Bits {
    std::vector<std::uint64_t> words;
    template <class T>
        requires std::is_arithmetic_v<T>
    void add(T v) {
        if constexpr (std::is_floating_point_v<T>)
            words.push_back(std::bit_cast<std::uint64_t>(v));
        else
            words.push_back(static_cast<std::uint64_t>(v));
    }
    void add(const std::string& s) {
        add(s.size());
        for (unsigned char c : s)
            add(c);
    }
    template <class T, std::size_t N>
    void add(const std::array<T, N>& a) {
        for (const auto& v : a)
            add(v);
    }
    template <class T>
    void add(const std::vector<T>& a) {
        add(a.size());
        for (const auto& v : a)
            add(v);
    }
    template <class K, class V>
    void add(const std::map<K, V>& a) {
        add(a.size());
        for (const auto& [k, v] : a) {
            add(k);
            add(v);
        }
    }
    void add(const AttributeRecord& a) {
        add(a.layer);
        add(a.region);
        add(a.material);
        add(a.body);
    }
    void add(const SnapReport& a) {
        add(a.axis);
        add(a.from);
        add(a.to);
        add(a.displacement);
    }
    void add(const HexMeshArrays::InterfaceReport& a) {
        add(a.name);
        add(a.side_a_bodies);
        add(a.side_b_bodies);
        add(a.aligned_faces);
        add(a.cut_faces);
        add(a.aligned_area);
        add(a.cut_area);
    }
    void add(const AttributeTable& a) {
        add(a.layers);
        add(a.entries);
        add(a.references);
        add(a.materials);
        add(a.bodies);
        add(a.boundary_names);
    }
    void add(const HexMeshArrays::GridReport::CopperArea& a) {
        add(a.polygons);
        add(a.raster);
    }
    void add(const HexMeshArrays::GridReport& a) {
        add(a.levels);
        add(a.rule);
        add(a.N_L);
        add(a.auto_selected);
        add(a.padding);
        add(a.max_aspect_ratio);
        add(a.level_axes);
        add(a.column_ranks);
        add(a.warnings);
        add(a.partition_imbalance);
        add(a.void_cells);
        add(a.copper_area_m2);
        add(a.opening_area_m2);
    }
    void add(const HexMeshArrays& a) {
        add(a.vertices);
        add(a.hex);
        add(a.attribute);
        add(a.bdr_quad);
        add(a.bdr_attribute);
        add(a.elem_gid);
        add(a.node_gid);
        add(a.partitioning);
        add(a.node_layer);
        add(a.copper_layer_of_layer);
        add(a.copper_phi);
        add(a.node_column);
        add(a.attr_frame);
        add(a.nodes);
        add(a.internal_interfaces);
        add(a.order);
        add(a.preparation_report);
        add(a.grid_report);
        add(a.attr_table);
        add(a.face_sets);
        add(a.pending_cut);
        add(a.snapped);
        add(a.axes);
    }
};

std::vector<std::uint64_t> snapshot(const HexMeshArrays& mesh) {
    Bits bits;
    bits.add(mesh);
    return bits.words;
}

HexMeshArrays fixture() {
    auto s = sp5::stack();
    s.layers[0].regions = {sp5::box("solid", 0, 0, 8, 8)};
    auto mesh = sp5::grid(s);
    check(mesh.axes[0].size() >= 4 && !mesh.attribute.empty(), "complete synthetic grid");
    // Exercise rollback of nested reports, maps and floating point signed zero,
    // including fields that are normally empty in this rectangular fixture.
    mesh.grid_report.copper_area_m2["copper"] = {-0.0, 0.125};
    mesh.grid_report.opening_area_m2["opening"] = {0.25, -0.0};
    mesh.grid_report.warnings.push_back("rollback sentinel");
    mesh.preparation_report.push_back({"sentinel", {"solid"}, {}, 2, 3, -0.0, 0.5});
    mesh.snapped.push_back({'x', -0.0, 0.0, -0.0});
    mesh.copper_layer_of_layer = {0};
    const auto columns = (mesh.axes[0].size() - 1) * (mesh.axes[1].size() - 1);
    mesh.copper_phi.assign(columns, 0.5);
    mesh.copper_phi.front() = -0.0;
    mesh.nodes = {-0.0, 0.25, 0.5};
    mesh.pending_cut = {0};
    return mesh;
}

enum class Entry { single, union_body, outline };
constexpr std::array entries{Entry::single, Entry::union_body, Entry::outline};
std::string name(Entry entry) {
    switch (entry) {
    case Entry::single:
        return "single";
    case Entry::union_body:
        return "union";
    case Entry::outline:
        return "outline";
    }
    throw std::runtime_error("unknown entry");
}

Real cutoff(const HexMeshArrays& mesh, bool no_delete) {
    const auto& x = mesh.axes[0];
    return no_delete ? x.back() + (x[1] - x[0]) : (x[1] + x[2]) / 2;
}

CutGeometry cut_geometry(const HexMeshArrays& mesh, Entry entry, bool no_delete) {
    const auto body = mesh.attr_table.bodies.at("solid");
    const Real right = cutoff(mesh, no_delete);
    if (entry != Entry::union_body)
        return {{{body, {1, 0, 0}, right}}};
    const Real left = mesh.axes[0].front();
    const Real bottom = mesh.axes[1].front(), top = mesh.axes[1].back();
    const Real middle = (mesh.axes[1][1] + mesh.axes[1][2]) / 2;
    // Two adjacent convex pieces cover the same rectangle. Their shared
    // horizontal edge is internal; all outer edges remain physical boundaries.
    PieceUnion u;
    u.body = body;
    u.ring = {{left, bottom}, {right, bottom}, {right, top}, {left, top}};
    u.pieces = {{{body, {-1, 0, 0}, -left},
                 {body, {1, 0, 0}, right},
                 {body, {0, -1, 0}, -bottom},
                 {body, {0, 1, 0}, middle}},
                {{body, {-1, 0, 0}, -left},
                 {body, {1, 0, 0}, right},
                 {body, {0, -1, 0}, -middle},
                 {body, {0, 1, 0}, top}}};
    u.internal = {{false, false, false, true}, {false, false, true, false}};
    return {{}, {std::move(u)}};
}

Expected<CutLayerArrays>
cut(HexMeshArrays& mesh, Entry entry, bool keep_void = false, bool no_delete = false) {
    CutOptions options;
    options.keep_void = keep_void;
    if (entry != Entry::outline)
        return build_cut_layer(mesh, cut_geometry(mesh, entry, no_delete), options);
    Footprint outline;
    const Real x0 = mesh.axes[0].front(), x1 = mesh.axes[0].back();
    const Real y0 = mesh.axes[1].front(), y1 = mesh.axes[1].back();
    const Real right = std::min(x1, cutoff(mesh, no_delete));
    outline.box = {x0, y0, x1, y1};
    outline.polygon = {{x0, y0}, {right, y0}, {right, y1}, {x0, y1}};
    auto result = apply_outline_cut(mesh, outline, options, {});
    if (!result)
        return result.error();
    check(result.value().has_value(), "nonempty outline must produce a cut layer");
    return std::move(*result.value());
}

template <class T>
void fill(std::vector<T>& values, std::size_t count, bool present, bool zeros) {
    values.resize(count);
    for (std::size_t i = 0; i < count; ++i)
        values[i] = zeros ? T{} : static_cast<T>(100 + 3 * i);
    if (!present)
        values.clear();
}

template <class T>
void retained_metadata(const std::vector<T>& actual,
                       const std::vector<T>& source,
                       const std::vector<Index>& gids,
                       const std::vector<Index>& source_gids,
                       const char* field) {
    if (source.empty()) {
        check(actual.empty(),
              std::string(field) +
                  " must stay empty; actual length=" + std::to_string(actual.size()));
        return;
    }
    check(actual.size() == gids.size(), std::string(field) + " must match retained GID count");
    std::size_t previous = 0;
    for (std::size_t i = 0; i < gids.size(); ++i) {
        const auto found = std::find(source_gids.begin(), source_gids.end(), gids[i]);
        check(found != source_gids.end(), "retained GID must exist in source");
        const auto index = static_cast<std::size_t>(found - source_gids.begin());
        check(i == 0 || index > previous, "compaction must preserve stable source order");
        check(actual[i] == source[index], std::string(field) + " must follow its source GID");
        previous = index;
    }
}

void optional_case(Entry entry, bool keep_void, bool no_delete, unsigned mask, bool zeros) {
    auto mesh = fixture();
    fill(mesh.partitioning, mesh.elem_gid.size(), (mask & 1) != 0, zeros);
    fill(mesh.node_layer, mesh.node_gid.size(), (mask & 2) != 0, zeros);
    fill(mesh.node_column, mesh.node_gid.size(), (mask & 4) != 0, zeros);
    const auto source = mesh;
    auto result = cut(mesh, entry, keep_void, no_delete);
    check(static_cast<bool>(result),
          result ? "" : result.error().path + ": " + result.error().reason);
    if (no_delete || keep_void) {
        check(mesh.elem_gid.size() == source.elem_gid.size(), "all elements must be retained");
    } else {
        check(!mesh.elem_gid.empty() && mesh.elem_gid.size() < source.elem_gid.size(),
              "cut must retain solid elements and delete at least one void element");
        check(mesh.node_gid.size() < source.node_gid.size(), "cut must compact unused nodes");
    }
    if (!no_delete)
        check(!result.value().cut_elem.empty(), "interior plane must partially cut elements");
    retained_metadata(
        mesh.partitioning, source.partitioning, mesh.elem_gid, source.elem_gid, "partitioning");
    retained_metadata(
        mesh.node_layer, source.node_layer, mesh.node_gid, source.node_gid, "node_layer");
    retained_metadata(
        mesh.node_column, source.node_column, mesh.node_gid, source.node_gid, "node_column");
}

void optional_arrays(Cases& cases) {
    for (auto entry : entries)
        for (bool no_delete : {false, true})
            for (bool keep_void : {false, true}) {
                if (entry == Entry::outline && keep_void)
                    continue; // The outline contract always removes void elements.
                for (unsigned variant = 0; variant < 9; ++variant) {
                    const unsigned mask = variant == 8 ? 7 : variant;
                    const bool zeros = variant == 8;
                    const auto context = name(entry) + "/keep_void=" + std::to_string(keep_void) +
                                         "/no_delete=" + std::to_string(no_delete) +
                                         "/mask=" + std::to_string(mask) +
                                         (zeros ? "/zeros" : "/distinct");
                    cases.run(context,
                              [=] { optional_case(entry, keep_void, no_delete, mask, zeros); });
                }
            }
}

// Require whole numeric tokens, so actual=1 cannot accidentally match 100.
bool has_count(const std::string& reason, std::size_t count) {
    const auto token = std::to_string(count);
    for (std::size_t pos = reason.find(token); pos != std::string::npos;
         pos = reason.find(token, pos + 1)) {
        const auto digit = [](char c) { return c >= '0' && c <= '9'; };
        if ((pos == 0 || !digit(reason[pos - 1])) &&
            (pos + token.size() == reason.size() || !digit(reason[pos + token.size()])))
            return true;
    }
    return false;
}

struct BadLength {
    std::string field;
    std::size_t actual, expected;
    bool optional;
};

BadLength corrupt(HexMeshArrays& mesh, unsigned variant) {
    if (variant < 6) {
        const bool short_array = variant % 2 == 0;
        const auto resize = [short_array](auto& a, const char* field) {
            const auto expected = a.size();
            a.resize(short_array ? 1 : expected + 1);
            return BadLength{field, a.size(), expected, true};
        };
        switch (variant / 2) {
        case 0:
            return resize(mesh.partitioning, "partitioning");
        case 1:
            return resize(mesh.node_layer, "node_layer");
        default:
            return resize(mesh.node_column, "node_column");
        }
    }
    if (variant < 8) {
        const auto expected = mesh.vertices.size();
        if (variant == 6)
            mesh.vertices.push_back(0.0); // Incomplete coordinate triple.
        else
            mesh.vertices.insert(mesh.vertices.end(), {0.0, 0.0, 0.0}); // No corresponding GID.
        return {"vertices", mesh.vertices.size(), expected, false};
    }
    if (variant < 10) {
        const auto expected = mesh.attribute.size();
        mesh.elem_gid.resize(variant == 8 ? expected - 1 : expected + 1);
        return {"elem_gid", mesh.elem_gid.size(), expected, false};
    }
    if (variant < 12) {
        const auto expected = mesh.vertices.size();
        // Reject short coordinates before generate reads the final node's triple.
        mesh.vertices.resize(expected - (variant == 10 ? 1 : 3));
        return {"vertices", mesh.vertices.size(), expected, false};
    }
    const auto expected = mesh.hex.size();
    // Cover incomplete octets, missing/extra complete elements, and absent connectivity.
    switch (variant) {
    case 12:
        mesh.hex.resize(expected - 1);
        break;
    case 13:
        mesh.hex.resize(expected + 1);
        break;
    case 14:
        mesh.hex.resize(expected - 8);
        break;
    case 15:
        mesh.hex.resize(expected + 8);
        break;
    default:
        mesh.hex.clear();
        break;
    }
    return {"hex", mesh.hex.size(), expected, false};
}

void invalid_lengths(Cases& cases) {
    for (auto entry : entries)
        for (unsigned variant = 0; variant < 17; ++variant) {
            cases.run(name(entry) + "/bad_length=" + std::to_string(variant), [=] {
                auto mesh = fixture();
                const auto bad = corrupt(mesh, variant);
                const auto before = snapshot(mesh);
                const auto result = cut(mesh, entry);
                const bool unchanged = snapshot(mesh) == before;
                const auto context = bad.field + " actual=" + std::to_string(bad.actual) +
                                     " expected=" + std::to_string(bad.expected);
                // Evaluate rollback even if an unchecked input unexpectedly succeeds.
                check(
                    !result && unchanged,
                    context + ": must return Error and preserve the entire mesh; returned=" +
                        (result ? "success" : result.error().path + ": " + result.error().reason) +
                        ", mesh_unchanged=" + (unchanged ? "true" : "false"));
                const auto& error = result.error();
                check(error.path == (entry == Entry::outline ? "outline" : "cut"),
                      context + ": wrong error path: " + error.path);
                check(error.reason.find(bad.field) != std::string::npos &&
                          has_count(error.reason, bad.actual) &&
                          has_count(error.reason, bad.expected) &&
                          (!bad.optional || has_count(error.reason, 0)),
                      context +
                          ": reason must name array, actual and legal lengths: " + error.reason);
                if (entry == Entry::outline)
                    check(error.reason.find("cut") != std::string::npos,
                          "outline reason must preserve the nested cut error");
            });
        }
}
} // namespace

int main() {
    return sp5::run([] {
        Cases optional, invalid;
        optional_arrays(optional);
        optional.report("optional arrays");
        invalid_lengths(invalid);
        invalid.report("invalid lengths and rollback");
        check(optional.failed + invalid.failed == 0, "cut finalize input hardening acceptance");
    });
}
