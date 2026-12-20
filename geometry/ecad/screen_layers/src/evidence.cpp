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
} // namespace
namespace detail {
void seal(const InputRefV1& ref, const std::string& source, const std::string& field) {
    std::ifstream in(ref.file, std::ios::binary);
    if (!in)
        reject(source, field, "Cannot open sealed input");
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> hash(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!hash || EVP_DigestInit_ex(hash.get(), EVP_sha256(), nullptr) != 1)
        reject(source, field, "SHA-256 unavailable");
    std::array<char, 65536> buffer{};
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        if (EVP_DigestUpdate(hash.get(), buffer.data(), static_cast<std::size_t>(in.gcount())) != 1)
            reject(source, field, "SHA-256 update failed");
    }
    unsigned char out[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    if (in.bad() || EVP_DigestFinal_ex(hash.get(), out, &length) != 1)
        reject(source, field, "Sealed input read/hash failed");
    std::ostringstream hex;
    hex << std::hex << std::setfill('0');
    for (unsigned int i = 0; i < length; ++i)
        hex << std::setw(2) << static_cast<unsigned int>(out[i]);
    if (ref.sha256.size() != 64 || hex.str() != ref.sha256)
        reject(source, field, "Raw-byte SHA-256 mismatch");
}
void evidence(const AdaptContextV1& c, bool copper) {
    if (!c.material_evidence)
        reject("material_evidence", "material_evidence", "Complete evidence object required");
    const auto& e = *c.material_evidence;
    // Inventory first: a missing prerequisite must not be masked by a downstream dependency.
    for (const std::string name : {"layout", "equivalent", "projection", "recovery"})
        if (std::none_of(
                e.records.begin(), e.records.end(), [&](const auto& r) { return r.first == name; }))
            reject("material_evidence", name, "Missing required evidence field");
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
    p.requirements.push_back({"cc_struct_tpfa/1",
                              "approved-evidence-and-dual-signature",
                              "UNVERIFIED",
                              "vv-acceptance.md; n0-freeze-unverified-1220-0914.md",
                              "Approved real-data evidence and same-digest signatures absent",
                              "solver and independent verification; Zhiwei adjudicates"});
    p.requirements.push_back({"fvm_hmm_face/1",
                              "approved-evidence-and-dual-signature",
                              "UNVERIFIED",
                              "vv-acceptance.md; n0-freeze-unverified-1220-0914.md",
                              "Approved real-data evidence and same-digest signatures absent",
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
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "binding/lock",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "binding/method",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "binding/operator",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:315-369; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "binding/preview",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "binding/sources",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "capacity/cells",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/limits.hpp:16-26; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "comparison/cost",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "comparison/coverage",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "comparison/increment",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "comparison/interface",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "comparison/joint",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "comparison/local_global",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "comparison/mapping",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "comparison/mesh",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "conductance/x",
         "CONFLICT",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,331-356; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "conductance/y",
         "CONFLICT",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,331-356; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "conductance/z",
         "CONFLICT",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,331-356; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "copper_volume/relative",
         "UNVERIFIED",
         "screen-checks-struct.json; "
         "tests/integration/tracemap/test_tracemap_correctness.cpp:137-145,162-173; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "copper_volume/zero",
         "UNVERIFIED",
         "screen-checks-struct.json; "
         "tests/integration/tracemap/test_tracemap_correctness.cpp:137-145,162-173; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "copper_volume/relative",
         "UNVERIFIED",
         "screen-checks-struct.json; "
         "tests/integration/tracemap/test_tracemap_correctness.cpp:137-145,162-173; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "copper_volume/zero",
         "UNVERIFIED",
         "screen-checks-struct.json; "
         "tests/integration/tracemap/test_tracemap_correctness.cpp:137-145,162-173; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "equivalence/bridge",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "equivalence/diagonal",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/product.cpp:208-217,326-328; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "equivalence/direction",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "equivalence/stability",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "equivalence/drop",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "equivalence/location",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "equivalence/peak",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "equivalence/resistance",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "equivalence/transverse",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "face/adiabatic",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,131-156; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "face/bottom",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,131-156; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "face/hi",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,153-156; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "face/jump",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,153-156; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "face/lo",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,131-156; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "face/top",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:37-53; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "field/candidates",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/product.cpp:127-138,312-318; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "field/fingerprint",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/bench_check.cmake:2-22; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "field/mean",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "field/outside_spot",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "field/peak",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/product.cpp:127-138,312-318; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "field/peak_x",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/product.cpp:127-138,312-318; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "field/peak_y",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/product.cpp:127-138,312-318; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "field/peak_z",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/product.cpp:127-138,312-318; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "field/probe",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/product.cpp:168-172; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "field/support",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/product.cpp:157-184; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "fixture_affine/transverse",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:172-224; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "fixture_balance/external",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,37-54; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "fixture_balance/input",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,37-54; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "fixture_balance/xmax",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,37-54; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "fixture_balance/xmin",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,37-54; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "fixture_balance/ymax",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,37-54; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "fixture_balance/ymin",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,37-54; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "fixture_face/jump",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:37-54; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "fixture_face/robin",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:37-54; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "fixture_stress/growth",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:268-310; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "fixture_stress/iterations",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:268-310; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "global_abs/package",
         "CONFLICT",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:51-59,126-132; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "gmg/smoother",
         "UNVERIFIED",
         "screen-checks-struct.json; "
         "solvers/struct_thermal/src/multigrid.cpp:10-28,107-139,184-262,279-295; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "heat_balance/original",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:51-132; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "iterations/growth",
         "CONFLICT",
         "screen-checks-struct.json; "
         "solvers/struct_thermal/tests/test_thermal.cpp:283-310,410-411; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "iterations/limit",
         "UNVERIFIED",
         "screen-checks-struct.json; "
         "solvers/struct_thermal/tests/test_thermal.cpp:283-310,410-411; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "iterations/growth",
         "CONFLICT",
         "screen-checks-struct.json; "
         "solvers/struct_thermal/tests/test_thermal.cpp:283-310,410-411; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "iterations/limit",
         "UNVERIFIED",
         "screen-checks-struct.json; "
         "solvers/struct_thermal/tests/test_thermal.cpp:283-310,410-411; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "iterations/limit",
         "UNVERIFIED",
         "screen-checks-struct.json; "
         "solvers/struct_thermal/tests/test_thermal.cpp:283-310,410-411; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "kit_equation/kit",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,315-369; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "line_reference/+45",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "line_reference/-45",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "line_reference/gap",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "line_reference/horizontal",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "line_reference/island",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "line_reference/vertical",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "line_reference/via",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "load_moment/x",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "load_moment/y",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "load_moment/z",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "load_moment/x",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "load_moment/y",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "load_moment/z",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "load_moment/x",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "load_moment/y",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "load_moment/z",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "load_moment/x",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,57-84; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "load_moment/y",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,57-84; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "load_moment/z",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,57-84; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "load_moment/x",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "load_moment/y",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "load_moment/z",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "mapping/connectivity",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "mapping/spd",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/thermal.cpp:12-14,35-41,166-191; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "mapping/tensor",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/thermal.cpp:12-14,35-41,166-191; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "mapping/via",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "max_cell_abs/all",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:70-125,130-132; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "mms/levels",
         "UNVERIFIED",
         "screen-checks-struct.json; "
         "solvers/struct_thermal/tests/test_thermal.cpp:229-233,258-265; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "mms/order",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:229-265; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "moment/x",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "moment/y",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "moment/z",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "moment/x",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "moment/y",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "moment/z",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "moment/x",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "moment/y",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "moment/z",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "moment/x",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,57-84; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "moment/y",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,57-84; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "moment/z",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,57-84; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "moment/x",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "moment/y",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "moment/z",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "native_balance/cell",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:70-125,130-132; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "native_balance/external",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:126-132; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "native_balance/injection",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:53-59,130-132; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "native_convergence/nonzero",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/multigrid.cpp:264-275,325-409; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "native_convergence/zero",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/multigrid.cpp:297-362; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "original_relative/nonzero",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/multigrid.cpp:264-275,325-371; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "peak_risk/position",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/product.cpp:321-361; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "peak_risk/temperature",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/product.cpp:321-361; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "performance/rss",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/bench_check.cmake:1-16; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "performance/speed",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "power/W",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "power/W",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "power/W",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:51-59,130-132; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "power/W",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,57-84; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "power/W",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/audit.cpp:10-59; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "recovery/cell",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/product.cpp:306-310; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "recovery/elimination",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:18-20,343-360; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "reference/independent",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_hmm.cpp:25-65; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "reference/layered",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/tests/test_thermal.cpp:131-169; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "remainder/background",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/thermal.cpp:48-61; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "scan_residual/1",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/multigrid.cpp:264-275,325-371; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "scan_residual/10",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/multigrid.cpp:264-275,325-371; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "scan_residual/1e2",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/multigrid.cpp:264-275,325-371; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "scan_residual/1e3",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/multigrid.cpp:264-275,325-371; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "scan_residual/UNVERIFIED",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/multigrid.cpp:264-275,325-371; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "scan_residual/1",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/multigrid.cpp:264-275,325-371; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "scan_residual/1e2",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/multigrid.cpp:264-275,325-371; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "scan_residual/1e3",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/multigrid.cpp:264-275,325-371; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "scan_residual/1e4",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/multigrid.cpp:264-275,325-371; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "temperature/absolute_K",
         "UNVERIFIED",
         "screen-checks-struct.json; solvers/struct_thermal/src/product.cpp:306-310; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "temperature/missing",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "temperature/native",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "temperature/summary",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "vv_cg/solver",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "vv_input/json",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "vv_ledger/heat_in",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "vv_ledger/heat_out",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "vv_ledger/source_power",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "vv_recompute/die",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "vv_tie/die",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "wiener/lower",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "wiener/upper",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "wiener/lower",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "wiener/upper",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "wiener/lower",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"cc_struct_tpfa/1",
         "wiener/upper",
         "UNVERIFIED",
         "screen-checks-struct.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "adiabatic_abs/xmax",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/tests/test_fvm_thermal.cpp:157-160; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "adiabatic_abs/xmin",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/tests/test_fvm_thermal.cpp:157-160; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "adiabatic_abs/ymax",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/tests/test_fvm_thermal.cpp:157-160; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "adiabatic_abs/ymin",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/tests/test_fvm_thermal.cpp:157-160; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "binding/exit",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/src/thermal.cpp:391-398,436-460,485-546,584-611; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "binding/lock",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "binding/method",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "binding/operator",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/src/thermal.cpp:296-350,408-425; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "binding/preview",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "binding/sources",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "capacity/cells",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "cell_balance_max/relative",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/tests/fvm_test_util.hpp:569-580; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "face/adiabatic",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/tests/test_fvm_thermal.cpp:157-160,467-470; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "face/bottom",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/tests/test_fvm_thermal.cpp:9-41; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "face/hi",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/src/thermal.cpp:678-699; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "face/jump",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/tests/test_fvm_thermal.cpp:57-64; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "face/lo",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/tests/test_fvm_thermal.cpp:9-41; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "face/top",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/tests/test_fvm_thermal.cpp:771-801; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "face_jump_max/relative",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/tests/fvm_test_util.hpp:569-580; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "field/candidates",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "field/fingerprint",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/tests/test_fvm_thermal.cpp:277-316; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "field/mean",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "field/outside_spot",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "field/peak",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:1212-1214,1335-1337; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "field/peak_x",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "field/peak_y",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "field/peak_z",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "field/probe",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "field/support",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "global_abs/package",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/src/thermal.cpp:702-738; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "heat_balance/original",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/tests/test_fvm_thermal.cpp:9-72; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "imbalance/relative",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/tests/fvm_test_util.hpp:569-580; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "kit_equation/kit",
         "UNVERIFIED",
         "screen-checks-hmm.json; tests/solve/test_fvm_thermal_floor.cpp:23,333-396; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "ledger/valid",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:1127-1131; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "load_moment/x",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "load_moment/y",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "load_moment/z",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "load_moment/x",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "load_moment/y",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "load_moment/z",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "load_moment/x",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "load_moment/y",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "load_moment/z",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "load_moment/x",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "load_moment/y",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "load_moment/z",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "load_moment/x",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "load_moment/y",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "load_moment/z",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "max_cell_abs/all",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/src/thermal.cpp:707-717; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "moment/x",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "moment/y",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "moment/z",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "moment/x",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "moment/y",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "moment/z",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "moment/x",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "moment/y",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "moment/z",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "moment/x",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "moment/y",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "moment/z",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "moment/x",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "moment/y",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "moment/z",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "native_convergence/nonzero",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/src/thermal.cpp:367-398,407-425,436-546,584-611; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "native_convergence/zero",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/src/thermal.cpp:391-398,612-619; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "original_relative/nonzero",
         "CONFLICT",
         "screen-checks-hmm.json; tests/solve/test_fvm_thermal_floor.cpp:23,333-396; "
         "checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "peak_risk/position",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "peak_risk/temperature",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "power/W",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "power/W",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "power/W",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "power/W",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "power/W",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "recovery/cell",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/tests/test_fvm_thermal.cpp:163-208; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "recovery/elimination",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/src/thermal.cpp:296-350; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "remainder/background",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:195-204; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "temperature/absolute_K",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/src/thermal.cpp:656-677; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "temperature/missing",
         "UNVERIFIED",
         "screen-checks-hmm.json; solvers/fvm/src/thermal.cpp:181-192; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "temperature/native",
         "UNVERIFIED",
         "screen-checks-hmm.json; apps/chipcae-solve/src/fvm_pipeline.cpp:390-395; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "temperature/summary",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "vv_cg/solver",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "vv_input/json",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "vv_ledger/heat_in",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "vv_ledger/heat_out",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "vv_ledger/source_power",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "vv_recompute/die",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
    p.requirements.push_back(
        {"fvm_hmm_face/1",
         "vv_tie/die",
         "UNVERIFIED",
         "screen-checks-hmm.json; ; checker-lock.md",
         "Approved checker evidence, thresholds and dual signatures require independent review",
         "independent verification and solver; unresolved conflicts: Zhiwei"});
}
} // namespace detail
namespace {
// Stable leaf-local binary format: length-prefixed bytes and little-endian 64-bit words.
// Floating values are represented by their binary64 bits, including signed zero.
struct Writer;
struct Reader;
template <class A>
void fields(A&, std::string&);
template <class A, class T>
void fields(A&, std::vector<T>&);
template <class A, class T, std::size_t N>
void fields(A&, std::array<T, N>&);
template <class A, class T>
void fields(A&, std::optional<T>&);
template <class A, class T, class U>
void fields(A&, std::pair<T, U>&);
template <class A>
void fields(A&, std::filesystem::path&);
template <class A>
void fields(A&, std::variant<std::int64_t, std::string>&);
template <class A>
void fields(A&, InputRefV1&);
template <class A>
void fields(A&, Polygon&);
template <class A>
void fields(A&, LayerSourceV1&);
template <class A>
void fields(A&, MaterialV1&);
template <class A>
void fields(A&, EvidenceRecordV1&);
template <class A>
void fields(A&, EvidenceV1&);
template <class A>
void fields(A&, BlockV1&);
template <class A>
void fields(A&, DieV1&);
template <class A>
void fields(A&, LayerV1&);
template <class A>
void fields(A&, PartitionV1&);
template <class A>
void fields(A&, CoverageV1&);
template <class A>
void fields(A&, Via&);
template <class A>
void fields(A&, RequirementV1&);
template <class A>
void fields(A&, ProjectionV1&);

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
            n |= static_cast<std::uint64_t>(static_cast<unsigned char>(bytes[pos++])) << (8 * i);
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
    void fields(A& a, T& v) {                                                                      \
        __VA_ARGS__                                                                                \
    }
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
       a(v.refinement);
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
} // namespace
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
} // namespace chipcae::geometry::ecad::screen_layers
