#include "region_cut_support.hpp"

#include <bit>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <map>
#include <string>
#include <string_view>
#include <type_traits>

namespace {
using namespace sp5b;
using chipcae::Index;

void check(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}
template <class T>
T value(Expected<T> result) {
    if (!result)
        throw std::runtime_error(result.error().path + ": " + result.error().reason);
    return std::move(result.value());
}

// Copied from cut_scale_sparse: FNV-1a, 64-bit little-endian lengths/integers,
// IEEE Real bits including signed zero, and no native padding or addresses.
struct Hash {
    std::uint64_t digest = 14695981039346656037ULL;
    void byte(std::uint8_t v) {
        digest ^= v;
        digest *= 1099511628211ULL;
    }
    void word(std::uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            byte(static_cast<std::uint8_t>(v & 255));
            v >>= 8;
        }
    }
    template <class T>
        requires std::is_integral_v<T>
    void add(T v) {
        word(static_cast<std::uint64_t>(v));
    }
    void add(Real v) { word(std::bit_cast<std::uint64_t>(v)); }
    void add(const std::string& v) {
        word(v.size());
        for (unsigned char c : v)
            byte(c);
    }
    template <class T>
    void add(const std::vector<T>& v) {
        word(v.size());
        for (const auto& x : v)
            add(x);
    }
    template <class K, class V>
    void add(const std::map<K, V>& v) {
        word(v.size());
        for (const auto& [key, val] : v) {
            add(key);
            add(val);
        }
    }
    void add(const AttributeRecord& r) {
        add(r.layer);
        add(r.region);
        add(r.material);
        add(r.body);
    }
};

void print_digest(const std::string& name, const HexMeshArrays& m, const CutLayerArrays& c) {
    Hash mesh, cut;
    // This order is the brief's comparison protocol, independent of the wider
    // cut_scale_sparse digest. In particular, references keep duplicates/order.
    mesh.add(m.vertices);
    mesh.add(m.hex);
    mesh.add(m.node_gid);
    mesh.add(m.elem_gid);
    mesh.add(m.attribute);
    mesh.add(m.attr_table.entries);
    mesh.add(m.attr_table.references);
    mesh.add(m.partitioning);
    mesh.add(m.node_layer);
    mesh.add(m.node_column);
    cut.add(c.cut_elem);
    cut.add(c.cut_elem_gid);
    cut.add(c.sub_attribute);
    std::cout << "ATTR_LOOKUP_DIGEST " << name << " mesh=0x" << std::hex << std::setfill('0')
              << std::setw(16) << mesh.digest << " cut=0x" << std::setw(16) << cut.digest
              << std::dec << std::setfill(' ') << '\n';
}

std::size_t cell_index(const std::vector<Real>& axis, Real coordinate) {
    const auto end = std::upper_bound(axis.begin(), axis.end(), coordinate);
    check(end != axis.begin() && end != axis.end(), "cell center must be inside its axis");
    return static_cast<std::size_t>(end - axis.begin() - 1);
}

HexMeshArrays fixture(int n = 8, bool single_attribute = false, bool per_column = false) {
    auto s = stack();
    s.layers[0].regions = {box("solid", 0, 0, 8, 8)};
    auto m = grid(s, n, 2);
    check(m.axes[0].size() == static_cast<std::size_t>(n + 1) &&
              m.axes[1].size() == static_cast<std::size_t>(n + 1),
          "synthetic grid must have the requested x/y rows");
    const auto count =
        single_attribute ? std::size_t{1} : static_cast<std::size_t>(per_column ? n * n : n) * 2;
    const auto layer = s.layers[0].name;
    const auto body = m.attr_table.bodies.at("solid");
    m.attr_table.entries.clear();
    m.attr_table.references.clear();
    for (std::size_t a = 1; a <= count; ++a) {
        const auto material = static_cast<chipcae::MaterialId>(a + 10);
        m.attr_table.materials["material-" + std::to_string(a)] = material;
        m.attr_table.entries.push_back({layer, "region-" + std::to_string(a), material, body});
    }
    if (!single_attribute) {
        m.attr_table.references = {{"mixed", {15, 2, 1, 15, 8, 7, 16}},
                                   {"unused", {2, 4, 16}},
                                   {"reverse", {15, 13, 11, 9, 7, 5, 3, 1}}};
    }
    for (std::size_t e = 0; e < m.attribute.size(); ++e) {
        const auto c = center(m, e);
        const auto row = cell_index(m.axes[1], c[1]);
        const auto column = per_column ? cell_index(m.axes[0], c[0]) : 0;
        m.attribute[e] = single_attribute
                             ? 1
                             : static_cast<Local>(2 * (row * (per_column ? n : 1) + column) + 1);
        // Alternating low/high IDs are unique and neither monotonic nor local indices.
        const auto permuted = e % 2 == 0 ? e / 2 : m.attribute.size() - 1 - e / 2;
        m.elem_gid[e] = static_cast<Index>(1000 + 3 * permuted);
    }
    check(m.partitioning.size() == m.elem_gid.size() && m.node_layer.size() == m.node_gid.size() &&
              m.node_column.size() == m.node_gid.size(),
          "fixture must populate all metadata arrays");
    // The fingerprints must retain the sign bit, even though the geometry is unchanged.
    for (auto& coordinate : m.vertices)
        if (coordinate == 0)
            coordinate = -0.0;
    return m;
}

enum class Path { single, union_body };
std::string path_name(Path path) {
    return path == Path::single ? "single" : "union";
}
Real cutoff(const HexMeshArrays& m) {
    return (m.axes[0][1] + m.axes[0][2]) / 2;
}
CutGeometry geometry(const HexMeshArrays& m, Path path) {
    const auto body = m.attr_table.bodies.at("solid");
    const Real right = cutoff(m);
    if (path == Path::single)
        return {{{body, {1, 0, 0}, right}}};
    const Real left = m.axes[0].front(), bottom = m.axes[1].front(), top = m.axes[1].back();
    const Real middle = (m.axes[1][1] + m.axes[1][2]) / 2;
    // Two pieces and internal caps force the union path rather than its convex shortcut.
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

void same_record(const AttributeRecord& actual, const AttributeRecord& expected) {
    check(actual.layer == expected.layer && actual.region == expected.region &&
              actual.material == expected.material && actual.body == expected.body,
          "compressed entry fields/order must match the original odd-numbered records");
}

// A wrong membership or GID ordering can silently remove/reorder ghost faces.
// Compare the observable output against the existing independent public cache.
void check_activation(const HexMeshArrays& m, const CutLayerArrays& c) {
    ActivationMask active;
    for (std::size_t a = 1; a <= m.attr_table.entries.size(); ++a)
        if (static_cast<Local>(a) != c.void_attribute)
            active.push_back(static_cast<Local>(a));
    const auto reference = value(GhostPenaltyCache::prepare(m, c, {active}));
    const auto& faces = reference.faces;
    check(!faces.face_gid.empty(), "activation comparison must include shared cut faces");
    check(c.gp_elem_gid == faces.elem_gid && c.gp_face == faces.face &&
              c.gp_face_gid == faces.face_gid && c.gp_face_minus == faces.face_minus &&
              c.gp_face_plus == faces.face_plus && c.gp_owner_rank == faces.owner_rank,
          "nonvoid activation and sorted GIDs must preserve all ghost face fields/order");
}

void retained_arrays(const HexMeshArrays& m, const HexMeshArrays& source) {
    check(m.partitioning.size() == m.elem_gid.size() && m.node_layer.size() == m.node_gid.size() &&
              m.node_column.size() == m.node_gid.size(),
          "compacted metadata lengths must match retained elements/nodes");
    std::size_t previous = 0;
    for (std::size_t e = 0; e < m.elem_gid.size(); ++e) {
        const auto found = std::find(source.elem_gid.begin(), source.elem_gid.end(), m.elem_gid[e]);
        check(found != source.elem_gid.end(), "retained element GID must exist in source");
        const auto old = static_cast<std::size_t>(found - source.elem_gid.begin());
        check(e == 0 || old > previous, "element compaction must preserve source order");
        check(m.partitioning[e] == source.partitioning[old], "partition follows source GID");
        previous = old;
    }
    previous = 0;
    for (std::size_t v = 0; v < m.node_gid.size(); ++v) {
        const auto found = std::find(source.node_gid.begin(), source.node_gid.end(), m.node_gid[v]);
        check(found != source.node_gid.end(), "retained node GID must exist in source");
        const auto old = static_cast<std::size_t>(found - source.node_gid.begin());
        check(v == 0 || old > previous, "node compaction must preserve source order");
        check(m.node_layer[v] == source.node_layer[old] &&
                  m.node_column[v] == source.node_column[old],
              "node metadata follows source GID");
        for (std::size_t d = 0; d < 3; ++d)
            check(std::bit_cast<std::uint64_t>(m.vertices[3 * v + d]) ==
                      std::bit_cast<std::uint64_t>(source.vertices[3 * old + d]),
                  "node coordinates retain their IEEE bits, including signed zero");
        previous = old;
    }
    compact(m);
}

void equivalence_case(Path path, bool keep_void, bool single_attribute) {
    const auto name = path_name(path) + (single_attribute ? "_one" : "_eight") +
                      (keep_void ? "_keep" : "_remove");
    try {
        auto m = fixture(8, single_attribute);
        const auto source = m;
        CutOptions options;
        options.keep_void = keep_void;
        const auto c = value(build_cut_layer(m, geometry(m, path), options));
        const std::size_t solids = single_attribute ? 1 : 8;
        check(m.attr_table.entries.size() == solids + (keep_void ? 1 : 0),
              "only used solid records and the optional void record must survive");
        for (std::size_t a = 0; a < solids; ++a)
            same_record(m.attr_table.entries[a], source.attr_table.entries[2 * a]);
        if (keep_void) {
            same_record(m.attr_table.entries.back(), {"void", "", 0, 0});
            check(c.void_attribute == static_cast<Local>(solids + 1),
                  "appended void ID must fit the lookup and compress after solid IDs");
        } else
            check(c.void_attribute == -1, "removal must not introduce a void attribute");
        if (!single_attribute) {
            const std::map<std::string, std::vector<Local>> expected{
                {"mixed", {8, 1, 8, 4}}, {"unused", {}}, {"reverse", {8, 7, 6, 5, 4, 3, 2, 1}}};
            check(m.attr_table.references == expected,
                  "reference filtering must preserve keys, duplicates and list order");
        }
        check(m.attr_table.layers == source.attr_table.layers &&
                  m.attr_table.materials == source.attr_table.materials &&
                  m.attr_table.bodies == source.attr_table.bodies,
              "attribute registries must survive finalization");
        const auto nx = source.axes[0].size() - 1, ny = source.axes[1].size() - 1;
        const auto nz = source.axes[2].size() - 1;
        check(m.attribute.size() == (keep_void ? nx : 2) * ny * nz,
              "each row must keep its full and partial cells plus optional void cells");
        check(keep_void ? m.node_gid.size() == source.node_gid.size()
                        : m.node_gid.size() < source.node_gid.size(),
              "removing void cells must compact unused nodes");
        std::set<Local> used;
        std::vector<Index> expected_cut_gids;
        for (std::size_t e = 0; e < source.attribute.size(); ++e)
            if (cell_index(source.axes[0], center(source, e)[0]) == 1)
                expected_cut_gids.push_back(source.elem_gid[e]);
        std::vector<Local> expected_void;
        for (std::size_t e = 0; e < m.attribute.size(); ++e) {
            const auto position = center(m, e);
            const auto column = cell_index(source.axes[0], position[0]);
            const auto row = cell_index(source.axes[1], position[1]);
            const bool is_void = column >= 2;
            check(!is_void || keep_void, "removed columns must only survive as retained void");
            const auto expected = is_void ? static_cast<Local>(solids + 1)
                                          : static_cast<Local>(single_attribute ? 1 : row + 1);
            check(m.attribute[e] == expected, "row attribute must map to its ascending new ID");
            if (is_void)
                expected_void.push_back(static_cast<Local>(e));
            else
                used.insert(m.attribute[e]);
        }
        check(used.size() == solids, "every expected nonvoid attribute must survive");
        check(c.void_elem == expected_void, "retained void local indices must match removed cells");
        check(!expected_cut_gids.empty() && c.cut_elem_gid == expected_cut_gids,
              "partial-cell GIDs and traversal order must match original cells");
        check(c.cut_elem.size() == expected_cut_gids.size() &&
                  c.sub_off.size() == c.cut_elem.size() + 1,
              "cut local indices and subcell offsets must cover every partial cell");
        for (std::size_t r = 0; r < c.cut_elem.size(); ++r) {
            const auto local = c.cut_elem[r];
            check(local >= 0 && static_cast<std::size_t>(local) < m.elem_gid.size(),
                  "cut local index must be in the retained mesh");
            check(m.elem_gid[local] == expected_cut_gids[r],
                  "cut local index follows original GID");
            check(c.sub_off[r + 1] == c.sub_off[r] + 1, "one solid subcell per cut parent");
            const auto sub = c.sub_off[r];
            check(sub >= 0 && static_cast<std::size_t>(sub) < c.sub_attribute.size(),
                  "subcell offset must be in range");
            check(c.sub_attribute[sub] == m.attribute[local],
                  "sub-attribute must match its parent's compressed attribute");
        }
        retained_arrays(m, source);
        check_activation(m, c);
        print_digest(name, m, c);
    } catch (const std::exception& error) {
        throw std::runtime_error(name + ": " + error.what());
    }
}

void all_removed_case(bool keep_void) {
    auto m = fixture();
    const auto source = m;
    const auto body = m.attr_table.bodies.at("solid");
    const auto right = m.axes[0].front() - (m.axes[0][1] - m.axes[0][0]);
    CutOptions options;
    options.keep_void = keep_void;
    // The mutable plane API succeeds on an empty cut domain at ef55b40e;
    // outline's separate empty-domain error is not this API's contract.
    const auto c = value(build_cut_layer(m, {{{body, {1, 0, 0}, right}}}, options));
    check(c.cut_elem.empty() && c.cut_elem_gid.empty() && c.sub_attribute.empty(),
          "all-removed domain must have no partial solid cells");
    if (keep_void) {
        check(m.attribute == std::vector<Local>(source.attribute.size(), 1) &&
                  m.attr_table.entries.size() == 1 && c.void_attribute == 1,
              "all-void retention must compress only the appended void record to ID 1");
        same_record(m.attr_table.entries.front(), {"void", "", 0, 0});
        std::vector<Local> expected(source.attribute.size());
        std::iota(expected.begin(), expected.end(), Local{0});
        check(c.void_elem == expected, "all original cells must be retained as void");
    } else {
        check(m.attribute.empty() && m.attr_table.entries.empty() && m.hex.empty() &&
                  m.vertices.empty() && m.elem_gid.empty() && m.node_gid.empty() &&
                  c.void_elem.empty() && c.void_attribute == -1,
              "all-removed success must compact mesh, attributes and void indices to empty");
    }
    const std::map<std::string, std::vector<Local>> expected{
        {"mixed", {}}, {"unused", {}}, {"reverse", {}}};
    check(m.attr_table.references == expected, "all unused reference keys remain with empty lists");
    retained_arrays(m, source);
    print_digest(keep_void ? "all_removed_keep" : "all_removed_remove", m, c);
}

void measure() {
    // Opt-in fixed input: 8192 records, 4096 used odd IDs and 8192 elements.
    // Rebuild the fixture before each call; fixture construction/hash are not timed.
    std::vector<double> seconds;
    for (int sample = 0; sample < 3; ++sample) {
        auto m = fixture(64, false, true);
        const auto body = m.attr_table.bodies.at("solid");
        const CutGeometry g{{{body, {1, 0, 0}, (m.axes[0][31] + m.axes[0][32]) / 2}}};
        const CutOptions options;
        const auto start = std::chrono::steady_clock::now();
        auto result = build_cut_layer(m, g, options);
        const auto stop = std::chrono::steady_clock::now();
        check(static_cast<bool>(result), result ? "" : result.error().reason);
        seconds.push_back(std::chrono::duration<double>(stop - start).count());
        std::cout << "ATTR_LOOKUP_MEASURE sample=" << sample + 1 << " seconds=" << std::fixed
                  << std::setprecision(9) << seconds.back() << '\n';
    }
    std::sort(seconds.begin(), seconds.end());
    std::cout << "ATTR_LOOKUP_MEASURE median_seconds=" << std::fixed << std::setprecision(9)
              << seconds[1] << '\n';
}
} // namespace

int main(int argc, char** argv) {
    return sp5::run([&] {
        if (argc == 2 && std::string_view(argv[1]) == "--measure") {
            measure();
            return;
        }
        check(argc == 1, "usage: cut_finalize_attr_lookup [--measure]");
        for (auto path : {Path::single, Path::union_body})
            for (bool keep_void : {false, true})
                for (bool single_attribute : {false, true})
                    equivalence_case(path, keep_void, single_attribute);
        all_removed_case(false);
        all_removed_case(true);
    });
}
