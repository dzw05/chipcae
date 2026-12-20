#include "internal.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <memory>
#include <openssl/evp.h>
#include <set>
#include <sstream>
#include <type_traits>

namespace chipcae::geometry::ecad::screen_layers {
namespace {
std::string digest(const std::string& bytes) {
    unsigned char out[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    if (EVP_Digest(bytes.data(), bytes.size(), out, &length, EVP_sha256(), nullptr) != 1)
        throw std::runtime_error("SHA-256 unavailable");
    std::ostringstream s;
    s << std::hex << std::setfill('0');
    for (unsigned int i = 0; i < length; ++i)
        s << std::setw(2) << static_cast<unsigned int>(out[i]);
    return s.str();
}
}
namespace detail {
void seal(const InputRefV1& ref, const std::string& source, const std::string& field) {
    std::ifstream in(ref.file, std::ios::binary);
    if (!in)
        reject(source, field, "Cannot open sealed input");
    const std::string bytes((std::istreambuf_iterator<char>(in)), {});
    if (in.bad() || ref.sha256.size() != 64 || digest(bytes) != ref.sha256)
        reject(source, field, "Raw-byte SHA-256 mismatch");
}
void evidence(const AdaptContextV1& c, bool copper) {
    if (!c.material_evidence)
        reject("material_evidence", "material_evidence", "Complete evidence object required");
    const auto& e = *c.material_evidence;
    std::set<std::string> names, prior;
    for (const auto& [name, record] : e.records) {
        if (name != "layout" && name != "equivalent" && name != "projection" && name != "recovery")
            reject("material_evidence", name, "Unknown evidence field");
        if (!names.insert(name).second)
            reject("material_evidence", name, "Duplicate evidence field");
        if (!record) {
            if (name != "layout" || copper || !e.risks ||
                std::none_of(e.risks->begin(), e.risks->end(), [](const auto& s) {
                    return s.find("missing-layout") != std::string::npos;
                }))
                reject("material_evidence",
                       name,
                       "Null evidence is permitted only for layout without copper and explicit "
                       "missing-layout risk");
            continue;
        }
        const auto& r = *record;
        for (const auto& [field, value] : std::vector<std::pair<std::string, std::string>>{
                 {"version", r.version}, {"source", r.source}, {"sha256", r.sha256}})
            if (value.empty())
                reject("material_evidence",
                       name + "." + field,
                       "Required evidence record field missing");
        const std::filesystem::path path(r.source);
        if (path.is_absolute() || path.has_parent_path())
            reject("material_evidence",
                   name + ".source",
                   "Evidence source must be a sibling logical filename");
        seal({c.material_map.file.parent_path() / path, r.sha256},
             "material_evidence",
             name + ".sha256");
        std::set<std::string> dependencies;
        for (const auto& dep : r.depends_on)
            if (!prior.contains(dep) || !dependencies.insert(dep).second)
                reject("material_evidence",
                       name + ".depends_on",
                       "Dependency must reference a distinct earlier sealed record");
        if (!prior.insert(r.sha256).second)
            reject("material_evidence", name + ".sha256", "Ambiguous record digest");
    }
    for (const std::string name : {"layout", "equivalent", "projection", "recovery"})
        if (!names.contains(name))
            reject("material_evidence", name, "Missing required evidence field");
    if (e.applicability.empty())
        reject("material_evidence", "applicability", "Explicit applicability required");
    if (!e.risks)
        reject("material_evidence", "risks", "Risk field required, including when empty");
}
void requirements(ProjectionV1& p) {
    for (const std::string method : {"cc_struct_tpfa/1", "fvm_hmm_face/1"})
        p.requirements.push_back(
            {method,
             "approved-evidence-and-dual-signature",
             "UNVERIFIED",
             "vv-acceptance.md; n0-freeze-unverified-1220-0914.md",
             "Approved real-data evidence and same-digest solver/verification signatures absent",
             "solver and independent verification; Zhiwei adjudicates"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "adiabatic_abs/xmax",
         "CONFLICT",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,47-52; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "adiabatic_abs/xmin",
         "CONFLICT",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,47-52; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "adiabatic_abs/ymax",
         "CONFLICT",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,47-52; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "adiabatic_abs/ymin",
         "CONFLICT",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,47-52; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "affine/diag3",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:172-224; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "affine/general",
         "CONFLICT",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:172-224; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "affine/near_zero",
         "CONFLICT",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:210-224; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "affine/zero",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:210-224; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "binding/exit",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/thermal.cpp:228-239; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    namespace {
    // Stable leaf-local binary format: length-prefixed bytes and little-endian 64-bit words.
    // Floating values are represented by their binary64 bits, including signed zero.
    struct Writer;
    struct Reader;
    template <class A, class T>
    void fields(A&, T&);
    struct Writer {
        std::string bytes;
        void word(std::uint64_t n) {
            for (int i = 0; i < 8; ++i)
                bytes.push_back(static_cast<char>((n >> (8 * i)) & 255));
        }
        template <class T>
        void operator()(T& v) {
            if constexpr (std::is_same_v<T, double>) {
                if (!std::isfinite(v))
                    throw std::runtime_error("Nonfinite binary64");
                word(std::bit_cast<std::uint64_t>(v));
            } else if constexpr (std::is_integral_v<T>)
                word(static_cast<std::uint64_t>(v));
            else
                fields(*this, v);
        }
    };
    struct Reader {
        const std::string& bytes;
        std::size_t pos = 0;
        std::uint64_t word() {
            if (bytes.size() - pos < 8)
                throw std::runtime_error("Truncated word");
            std::uint64_t n = 0;
            for (int i = 0; i < 8; ++i)
                n |= static_cast<std::uint64_t>(static_cast<unsigned char>(bytes[pos++]))
                     << (8 * i);
            return n;
        }
        template <class T>
        void operator()(T& v) {
            if constexpr (std::is_same_v<T, double>) {
                v = std::bit_cast<double>(word());
                if (!std::isfinite(v))
                    throw std::runtime_error("Nonfinite binary64");
            } else if constexpr (std::is_same_v<T, bool>) {
                auto n = word();
                if (n > 1)
                    throw std::runtime_error("Invalid boolean");
                v = n != 0;
            } else if constexpr (std::is_integral_v<T>) {
                const auto n = word();
                if constexpr (std::is_signed_v<T>) {
                    const auto signed_n = std::bit_cast<std::int64_t>(n);
                    if (signed_n < std::numeric_limits<T>::min() ||
                        signed_n > std::numeric_limits<T>::max())
                        throw std::runtime_error("Integer range");
                    v = static_cast<T>(signed_n);
                } else
                    v = static_cast<T>(n);
            } else
                fields(*this, v);
        }
    };
    template <class A>
    void fields(A& a, std::string& s) {
        if constexpr (std::is_same_v<A, Writer>) {
            a.word(s.size());
            a.bytes += s;
        } else {
            const auto n = a.word();
            if (n > a.bytes.size() - a.pos)
                throw std::runtime_error("Truncated string");
            s = a.bytes.substr(a.pos, static_cast<std::size_t>(n));
            a.pos += static_cast<std::size_t>(n);
        }
    }
    template <class A, class T>
    void fields(A& a, std::vector<T>& v) {
        if constexpr (std::is_same_v<A, Writer>)
            a.word(v.size());
        else {
            const auto n = a.word();
            if (n > 1000000 || n > (a.bytes.size() - a.pos) / 8)
                throw std::runtime_error("Invalid vector length");
            v.resize(static_cast<std::size_t>(n));
        }
        for (auto& x : v)
            a(x);
    }
    template <class A, class T, std::size_t N>
    void fields(A& a, std::array<T, N>& v) {
        for (auto& x : v)
            a(x);
    }
    template <class A, class T>
    void fields(A& a, std::optional<T>& v) {
        bool present = v.has_value();
        a(present);
        if constexpr (std::is_same_v<A, Reader>) {
            if (present)
                v.emplace();
            else
                v.reset();
        }
        if (present)
            a(*v);
    }
    template <class A, class T, class U>
    void fields(A& a, std::pair<T, U>& v) {
        a(v.first);
        a(v.second);
    }
    template <class A>
    void fields(A& a, std::filesystem::path& p) {
        std::string s = p.generic_string();
        a(s);
        if constexpr (std::is_same_v<A, Reader>)
            p = s;
    }
    template <class A>
    void fields(A& a, std::variant<std::int64_t, std::string>& v) {
        std::uint64_t index = v.index();
        a(index);
        if (index > 1)
            throw std::runtime_error("Invalid block ID type");
        if constexpr (std::is_same_v<A, Reader>) {
            if (index == 0)
                v = std::int64_t{};
            else
                v = std::string{};
        }
        std::visit([&](auto& x) { a(x); }, v);
    }
#define RECORD(T, ...)                                                                             \
    template <class A>                                                                             \
    void fields(A& a, T& v){__VA_ARGS__}
    RECORD(InputRefV1, a(v.file); a(v.sha256);)
    RECORD(Polygon, a(v.points);)
    RECORD(LayerSourceV1, a(v.name); a(v.number); a(v.location); a(v.input); a(v.openings);)
    RECORD(MaterialV1, a(v.id); a(v.kind); a(v.conductivity);)
    RECORD(EvidenceRecordV1, a(v.version); a(v.source); a(v.sha256); a(v.depends_on);)
    RECORD(EvidenceV1, a(v.records); a(v.applicability); a(v.risks);)
    RECORD(BlockV1, a(v.id); a(v.layer); a(v.material); a(v.rect_um);)
    RECORD(DieV1, a(v.id); a(v.layer); a(v.material); a(v.rect_um); a(v.power_W); a(v.spots);)
    RECORD(LayerV1, a(v.source); a(v.material); a(v.metal); a(v.thickness_m);)
    RECORD(PartitionV1, a(v.block_id); a(v.source_id); a(v.bounds); a(v.layer); a(v.material);
           a(v.die_id);)
    RECORD(CoverageV1, a(v.layer); a(v.copper_area_dbu2); a(v.copper_volume_m3);
           a(v.copper_rectangles_dbu);)
    RECORD(Via, a(v.id); a(v.padstack); a(v.start_layer); a(v.end_layer); a(v.position);
           a(v.outer_radius_dbu);
           a(v.inner_radius_dbu);
           a(v.dielectric_layers);
           a(v.plating_source);
           a(v.plating_reference);
           a(v.parse_index);
           a(v.plating_thickness_m);
           a(v.slot_length_dbu);
           a(v.slot_angle_rad);)
    RECORD(RequirementV1, a(v.method); a(v.item); a(v.status); a(v.source); a(v.missing);
           a(v.responsible_role);)
    RECORD(ProjectionV1, a(v.material_map); a(v.sources); a(v.materials); a(v.expected_layers);
           a(v.x_m);
           a(v.y_m);
           a(v.dbu_m);
           a(v.layers);
           a(v.z_m);
           a(v.material_blocks);
           a(v.dies);
           a(v.material_evidence);
           a(v.partitions);
           a(v.coverage);
           a(v.vias);
           a(v.requirements);
           a(v.numerical_status);
           a(v.eligible);)
#undef RECORD
    }
    std::string serialize_v1(const ProjectionV1& projection) {
        // Writer never mutates values; reuse visitation with a private snapshot for const
        // correctness.
        auto p = projection;
        Writer a;
        a(p);
        return "chipcae.ecad.screen-layers/1\n" + digest(a.bytes) + "\n" + a.bytes;
    }
    AdaptResultV1 deserialize_v1(const std::string& bytes) {
        try {
            const std::string magic = "chipcae.ecad.screen-layers/1\n";
            if (!bytes.starts_with(magic) || bytes.size() < magic.size() + 65 ||
                bytes[magic.size() + 64] != '\n')
                throw std::runtime_error("Invalid schema/header");
            const auto payload = bytes.substr(magic.size() + 65);
            if (digest(payload) != bytes.substr(magic.size(), 64))
                throw std::runtime_error("Payload checksum mismatch");
            Reader a{payload};
            ProjectionV1 p;
            a(p);
            if (a.pos != payload.size() || p.eligible || p.numerical_status != "UNVERIFIED" ||
                p.layers.size() < 2 || p.layers.size() > 10 || p.z_m.size() != p.layers.size() + 1)
                throw std::runtime_error("Invalid projection envelope");
            if (serialize_v1(p) != bytes)
                throw std::runtime_error("Noncanonical projection");
            return {std::move(p), {}};
        } catch (const std::exception& e) {
            return {std::nullopt, {{"INPUT_INVALID", "serialization", "bytes", e.what()}}};
        }
    }
}
