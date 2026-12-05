#include "result_mesh_convergence.hpp"

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <jsoncons/json.hpp>
#include <limits>
#include <random>
#include <regex>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace chipcae::adapt;
using namespace chipcae::solve;
using Json = jsoncons::ojson; // Order assertions must observe the original input order.
namespace fs = std::filesystem;
static_assert(std::is_same_v<decltype(upsert_mesh_convergence_result_json(
                                 std::declval<const fs::path&>(),
                                 std::declval<const MeshConvergenceReport&>())),
                             UpsertResult>);

void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}
void near(double actual, double expected, double tolerance, const std::string& message) {
    require(std::isfinite(actual) && std::abs(actual - expected) <= tolerance, message);
}
struct TempDir {
    fs::path path;
    TempDir() {
        std::random_device random;
        for (int attempt = 0; attempt < 100; ++attempt) {
            path = fs::temp_directory_path() /
                   ("chipcae-mesh-convergence-" + std::to_string(random()));
            if (fs::create_directory(path))
                return;
        }
        throw std::runtime_error("cannot create unique temporary test directory");
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
std::string bytes(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    require(stream.is_open(), "read fixture/output");
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}
void write_bytes(const fs::path& path, const std::string& content) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream << content;
    stream.close();
    require(!stream.fail(), "write test fixture");
}
Json read_json(const fs::path& path) {
    return Json::parse(bytes(path));
}
fs::path source(const fs::path& relative) {
    return fs::path(CHIPCAE_SOURCE_DIR) / relative;
}
Json fixture() {
    return read_json(source("tests/contract/fixtures/i6-result-subset-1.0/vv_result_nightly/"
                            "nightly.vv_result.json"));
}
Json schema() {
    return read_json(source("tools/vv/schema/vv-result-0.2.schema.json"));
}
void write_json(const fs::path& path, const Json& value) {
    jsoncons::json_options options;
    options.float_format(jsoncons::float_chars_format::general).precision(17);
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    value.dump(stream, options);
    stream.close();
    require(!stream.fail(), "write JSON fixture");
}
std::vector<std::string> keys(const Json& value, bool omit_mesh = false) {
    std::vector<std::string> result;
    for (const auto& member : value.object_range()) {
        if (!omit_mesh || member.key() != "mesh_convergence")
            result.emplace_back(member.key());
    }
    return result;
}
void preserved(const Json& before, const Json& after) {
    for (const auto& member : before.object_range()) {
        if (member.key() != "verdict" && member.key() != "mesh_convergence") {
            require(after.contains(member.key()),
                    "retain original key " + std::string(member.key()));
            require(after.at(member.key()) == member.value(),
                    "retain original value " + std::string(member.key()));
        }
    }
    require(keys(before, true) == keys(after, true), "preserve relative order of original keys");
}
StopInput quadratic() {
    StopInput input;
    const std::array q{11.0 / 4.0, 35.0 / 16.0, 131.0 / 64.0};
    const std::array<std::size_t, 3> counts{8, 64, 512};
    for (std::size_t j = 0; j < kStopWindowLevels; ++j) {
        LevelRecord level;
        level.qoi.fill(q[j]);
        level.counts.fill(counts[j]);
        input.history.push_back(level);
    }
    input.dwr_eta.fill(3.0 / 256.0);
    input.gci_policy.fill(GciPolicy{2.0, 0.1, 1e-12, 8.0});
    input.tol_rel = {0.01, 0.02, 0.05};
    return input;
}
MeshConvergenceReport calculated(const StopInput& input) {
    const auto result = mesh_convergence_from_history(input);
    require(static_cast<bool>(result), "report must be available: " + result.error);
    return *result.value;
}
// A supplied report isolates the persistence contract from the calculator.
// The fractions come from Q(h)=2+3h^2 and eta=3/256, not from program output.
MeshConvergenceReport supplied_report() {
    MeshConvergenceReport r;
    r.reason = "at least one dimensionless QoI door failed";
    for (std::size_t i = 0; i < kQoiCount; ++i) {
        auto& door = r.doors[i];
        door.q[0] = 11.0 / 4.0;
        door.q[1] = 35.0 / 16.0;
        door.q[2] = 131.0 / 64.0;
        door.counts[0] = 8;
        door.counts[1] = 64;
        door.counts[2] = 512;
        door.observed_order = 2.0;
        door.gci_fine = 15.0 / 524.0;
        door.eta = 3.0 / 256.0;
        door.rho = 3.0 / 524.0;
        door.passed = (i == static_cast<std::size_t>(Qoi::TractionL2));
    }
    return r;
}
void upsert(const fs::path& path, const MeshConvergenceReport& report) {
    const auto result = upsert_mesh_convergence_result_json(path, report);
    require(static_cast<bool>(result), "upsert must succeed: " + result.error);
}
void required_fields(const Json& output) {
    const auto spec = schema();
    require(spec.at("additionalProperties").as<bool>(), "schema allows optional mesh key");
    for (const auto& key : spec.at("required").array_range())
        require(output.contains(key.as<std::string>()), "output contains every I6 required field");
}
void valid_synthetic_i6(const Json& output) {
    required_fields(output);
    const auto spec = schema();
    const auto& properties = spec.at("properties");
    require(output.at("schema") == properties.at("schema").at("const"), "I6 schema version");
    require(output.at("data_class").as<std::string>() == "synthetic", "synthetic data only");
    require(output.at("qoi").is_object(), "qoi is an object");
    for (const auto* key : {"case_id", "date", "commit"}) {
        require(output.at(key).is_string(), std::string(key) + " must be a string");
        const auto pattern = properties.at(key).at("pattern").as<std::string>();
        require(std::regex_match(output.at(key).as<std::string>(), std::regex(pattern)),
                std::string(key) + " must match schema pattern");
    }
    for (const auto* key : {"label", "data_class", "verdict"}) {
        bool found = false;
        for (const auto& value : properties.at(key).at("enum").array_range())
            found = found || output.at(key) == value;
        require(found, std::string(key) + " must use a schema enum value");
    }
}
void mesh_header(const Json& mesh, const MeshConvergenceReport& report) {
    require(mesh.at("procedure").as<std::string>() == "celik_2008_jfe_gci + stern_2001_oscillatory",
            "exact procedure");
    require(mesh.at("denominator").as<std::string>() == "abs_q_fine", "exact denominator");
    require(mesh.at("reason").as<std::string>() == report.reason, "copy report reason");
    require(mesh.at("stop_verdict").as<bool>() == report.stop_verdict, "copy stop verdict");
    require(mesh.at("terminal_failure").as<bool>() == report.terminal_failure,
            "copy terminal failure");
    const auto& doors = mesh.at("doors");
    require(doors.is_array() && doors.size() == kQoiCount, "always serialize three doors");
    const std::array names{"temperature_rise", "warpage_pv", "traction_l2"};
    for (std::size_t i = 0; i < kQoiCount; ++i) {
        const auto& door = doors.at(i);
        require(door.at("qoi").as<std::string>() == names[i], "fixed lowercase QoI order");
        require(door.at("q").size() == kStopWindowLevels &&
                    door.at("counts").size() == kStopWindowLevels,
                "three window entries");
        require(door.at("passed").as<bool>() == report.doors[i].passed, "copy passed flag");
        require(door.at("oscillatory").as<bool>() == report.doors[i].oscillatory,
                "copy oscillatory flag");
        for (const auto* key : {"observed_order", "gci_fine", "eta", "rho"})
            require(door.contains(key), "optional key must be emitted even when null");
    }
}
void quadratic_numbers(const Json& mesh) {
    const std::array q{11.0 / 4.0, 35.0 / 16.0, 131.0 / 64.0};
    const std::array<std::uint64_t, 3> counts{8, 64, 512};
    for (const auto& door : mesh.at("doors").array_range()) {
        for (std::size_t j = 0; j < kStopWindowLevels; ++j) {
            near(door.at("q").at(j).as<double>(), q[j], 0.0, "serialized Q");
            require(door.at("counts").at(j).as<std::uint64_t>() == counts[j], "integer counts");
        }
        const double order = door.at("observed_order").as<double>();
        near(order, 2.0, 1e-9, "serialized order");
        const double rp = std::pow(2.0, order);
        const double extrapolated =
            (rp * door.at("q").at(2).as<double>() - door.at("q").at(1).as<double>()) / (rp - 1.0);
        near(extrapolated, 2.0, 2e-12, "serialized Richardson reconstruction");
        near(door.at("gci_fine").as<double>(),
             15.0 / 524.0,
             1e-12 * (15.0 / 524.0),
             "serialized GCI");
        near(door.at("rho").as<double>(), 3.0 / 524.0, 1e-14 * (3.0 / 524.0), "serialized rho");
        near(door.at("eta").as<double>(), 3.0 / 256.0, 0.0, "serialized eta");
    }
}
void writes_i6_required_and_mesh_convergence() {
    TempDir temp;
    const auto path = temp.path / "result.json";
    const auto fixture_path = source("tests/contract/fixtures/i6-result-subset-1.0/"
                                     "vv_result_nightly/nightly.vv_result.json");
    fs::copy_file(fixture_path, path);
    const auto original = read_json(path);
    valid_synthetic_i6(original);
    const auto r = calculated(quadratic());
    upsert(path, r);
    const auto output = read_json(path);
    preserved(original, output);
    valid_synthetic_i6(output);
    require(output.at("verdict").as<std::string>() == "fail", "unpassed report verdict");
    mesh_header(output.at("mesh_convergence"), r);
    quadratic_numbers(output.at("mesh_convergence"));
    require(keys(output).back() == "mesh_convergence", "append new mesh key at end");
    const auto& doors = output.at("mesh_convergence").at("doors");
    require(!doors.at(0).at("passed").as<bool>() && !doors.at(1).at("passed").as<bool>() &&
                doors.at(2).at("passed").as<bool>(),
            "default threshold flags false,false,true");
}
void upsert_preserves_foreign_keys() {
    TempDir temp;
    const auto path = temp.path / "result.json";
    auto original = Json::parse(R"({"z_foreign":{"fraction":0.125},"a_foreign":7,
                                  "notes":["keep"],"m_foreign":true})");
    const auto base = fixture();
    for (const auto& member : base.object_range())
        original.try_emplace(member.key(), member.value());
    write_json(path, original);
    const auto r = supplied_report();
    upsert(path, r);
    const auto output = read_json(path);
    preserved(original, output);
    require(output.at("notes") == Json::parse(R"(["keep"])"), "preserve notes elements");
    require(keys(output).back() == "mesh_convergence", "append without reordering foreign keys");
    mesh_header(output.at("mesh_convergence"), r);
    quadratic_numbers(output.at("mesh_convergence"));
}
void repeated_upsert_replaces_in_place() {
    TempDir temp;
    const auto path = temp.path / "result.json";
    auto original = Json::parse(R"({"z_foreign":3,"mesh_convergence":{"stale":42},
                                  "notes":["keep"],"a_foreign":8})");
    const auto base = fixture();
    for (const auto& member : base.object_range())
        original.try_emplace(member.key(), member.value());
    write_json(path, original);
    upsert(path, supplied_report());
    const auto first = read_json(path);
    require(keys(first) == keys(original), "existing mesh key keeps its position");
    auto second_report = supplied_report();
    second_report.stop_verdict = true;
    second_report.reason = "all three QoIs passed DWR rho and GCI/Stern";
    for (auto& door : second_report.doors) {
        door.passed = true;
        door.eta = 131.0 / 6400.0;
        door.rho = 0.01;
    }
    upsert(path, second_report);
    const auto output = read_json(path);
    preserved(original, output);
    require(keys(output) == keys(original), "replacement preserves mesh position");
    mesh_header(output.at("mesh_convergence"), second_report);
    require(!output.at("mesh_convergence").contains("stale"), "discard previous mesh content");
    require(output.at("verdict").as<std::string>() == "pass", "second verdict updated");
    for (const auto& door : output.at("mesh_convergence").at("doors").array_range()) {
        near(door.at("rho").as<double>(), 0.01, 1e-16, "replacement rho");
        near(door.at("eta").as<double>(), 131.0 / 6400.0, 0.0, "replacement eta");
    }
    // Ordered parsing may coalesce duplicate keys: inspect parser events as well.
    struct KeyVisitor : jsoncons::default_json_visitor {
        std::size_t depth{}, mesh_keys{};
        bool visit_begin_object(jsoncons::semantic_tag,
                                const jsoncons::ser_context&,
                                std::error_code&) override {
            ++depth;
            return true;
        }
        bool visit_end_object(const jsoncons::ser_context&, std::error_code&) override {
            --depth;
            return true;
        }
        bool visit_key(const jsoncons::string_view& key,
                       const jsoncons::ser_context&,
                       std::error_code&) override {
            if (depth == 1 && key == "mesh_convergence")
                ++mesh_keys;
            return true;
        }
    } visitor;
    std::ifstream stream(path);
    jsoncons::json_stream_reader reader(stream, visitor);
    reader.read();
    require(visitor.mesh_keys == 1, "exactly one top-level mesh key after repeated upsert");
}
void verdict_boolean_mapping() {
    TempDir temp;
    const auto path = temp.path / "result.json";
    for (bool stop : {false, true}) {
        for (bool terminal : {false, true}) {
            write_json(path, fixture());
            auto r = supplied_report();
            r.stop_verdict = stop;
            r.terminal_failure = terminal;
            upsert(path, r);
            const auto output = read_json(path);
            require(output.at("verdict").as<std::string>() == (stop && !terminal ? "pass" : "fail"),
                    "verdict must be pass iff stop && !terminal");
            mesh_header(output.at("mesh_convergence"), r);
        }
    }
}
void supplied_optionals_are_preserved_or_rejected() {
    TempDir temp;
    const auto path = temp.path / "result.json";
    write_json(path, fixture());
    auto r = supplied_report();
    r.doors[0].q[2] = 0.0;
    r.doors[0].eta.reset();
    r.doors[0].rho = 0.125;
    r.doors[1].observed_order.reset();
    r.doors[1].gci_fine.reset();
    upsert(path, r);
    const auto output = read_json(path);
    mesh_header(output.at("mesh_convergence"), r);
    const auto& doors = output.at("mesh_convergence").at("doors");
    require(doors.at(0).at("eta").is_null(), "supplied null eta stays null");
    near(doors.at(0).at("rho").as<double>(),
         0.125,
         0.0,
         "upsert cannot recompute rho or nullability from raw Q or eta");
    require(doors.at(1).at("observed_order").is_null() && doors.at(1).at("gci_fine").is_null(),
            "upsert cannot recompute null order or GCI");
    const auto before = bytes(path);
    const std::array fields{&MeshConvergenceQoiBlock::observed_order,
                            &MeshConvergenceQoiBlock::gci_fine,
                            &MeshConvergenceQoiBlock::eta,
                            &MeshConvergenceQoiBlock::rho};
    for (auto field : fields) {
        for (double value :
             {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
            auto invalid = r;
            invalid.doors[2].*field = value;
            const auto result = upsert_mesh_convergence_result_json(path, invalid);
            require(!result && !result.error.empty(),
                    "nonfinite supplied optional must be rejected, never changed to null");
            require(bytes(path) == before, "invalid supplied report cannot alter result file");
        }
    }
}
void rejection_unchanged(const fs::path& path, const std::string& expected) {
    const auto before = bytes(path);
    const auto result = upsert_mesh_convergence_result_json(path, supplied_report());
    require(!result, "invalid existing document must be rejected");
    require(result.error == expected, "expected " + expected + ", got " + result.error);
    require(bytes(path) == before, "rejection must leave bytes unchanged");
}
void upsert_rejects_empty_path() {
    const auto result = upsert_mesh_convergence_result_json({}, supplied_report());
    require(!result && result.error == "empty_path", "empty path error has first priority");
}
void upsert_rejects_wrong_case_keys() {
    TempDir temp;
    const auto path = temp.path / "result.json";
    for (const auto* key : {"Mesh_Convergence", "mesh_Convergence"}) {
        auto input = fixture();
        input[key] = Json::object();
        write_json(path, input);
        rejection_unchanged(path, "case_variant_key");
    }
}
void upsert_rejects_missing_required_fields() {
    TempDir temp;
    const auto path = temp.path / "result.json";
    const auto spec = schema();
    for (const auto& key : spec.at("required").array_range()) {
        auto input = fixture();
        input.erase(key.as<std::string>());
        write_json(path, input);
        rejection_unchanged(path, "missing_required_i6_fields");
        input["Mesh_Convergence"] = Json::object();
        write_json(path, input);
        rejection_unchanged(path, "missing_required_i6_fields");
    }
}
void zero_q_serializes_explicit_nulls() {
    TempDir temp;
    const auto path = temp.path / "result.json";
    write_json(path, fixture());
    auto input = quadratic();
    input.history.back().qoi.fill(0.0);
    const auto r = calculated(input);
    require(r.reason == "zero_q_fine" && r.terminal_failure, "zero Q report");
    upsert(path, r);
    const auto output = read_json(path);
    mesh_header(output.at("mesh_convergence"), r);
    require(output.at("verdict").as<std::string>() == "fail", "zero Q verdict fail");
    for (const auto& door : output.at("mesh_convergence").at("doors").array_range()) {
        near(door.at("q").at(2).as<double>(), 0.0, 0.0, "raw zero is retained");
        require(!door.at("passed").as<bool>() && !door.at("oscillatory").as<bool>(),
                "zero Q flags false");
        for (const auto* key : {"observed_order", "gci_fine", "eta", "rho"})
            require(door.contains(key) && door.at(key).is_null(), "explicit null, never omitted/0");
    }
}
void absent_and_empty_files_create_synthetic_i6() {
    TempDir temp;
    for (const auto* name : {"absent.json", "empty.json"}) {
        const auto path = temp.path / name;
        if (std::string(name) == "empty.json")
            write_bytes(path, "");
        const auto r = supplied_report();
        upsert(path, r);
        const auto output = read_json(path);
        valid_synthetic_i6(output);
        require(output.at("case_id").as<std::string>() == "mesh_convergence_synthetic",
                "new I6 uses the frozen synthetic case ID");
        require(output.at("date").as<std::string>() == "19700101",
                "new I6 uses the frozen synthetic date");
        require(output.at("commit").as<std::string>() == "0000000",
                "new I6 uses the frozen synthetic commit");
        require(output.at("label").as<std::string>() == "计划值", "new I6 planned label");
        require(output.at("qoi") == Json::object(), "new I6 has no archived QoI metadata");
        require(output.size() == schema().at("required").size() + 1,
                "new I6 adds only mesh_convergence to the frozen required fields");
        require(output.at("verdict").as<std::string>() == "fail", "new I6 verdict mapping");
        mesh_header(output.at("mesh_convergence"), r);
        quadratic_numbers(output.at("mesh_convergence"));
    }
}
void parse_and_filesystem_failures_return_result() {
    TempDir temp;
    const auto path = temp.path / "malformed.json";
    write_bytes(path, "{\"schema\":");
    const auto before = bytes(path);
    const auto malformed = upsert_mesh_convergence_result_json(path, supplied_report());
    require(!malformed && !malformed.error.empty(), "parse failure returns an error");
    require(bytes(path) == before, "parse failure leaves bytes unchanged");
    const auto directory = upsert_mesh_convergence_result_json(temp.path, supplied_report());
    require(!directory && !directory.error.empty(), "directory target returns filesystem error");
    const auto bad_parent = path / "result.json"; // A regular file cannot be a parent directory.
    const auto io_error = upsert_mesh_convergence_result_json(bad_parent, supplied_report());
    require(!io_error && !io_error.error.empty(), "invalid parent returns filesystem error");
    require(bytes(path) == before, "filesystem rejection cannot alter the parent file");
}
void nonfinite_raw_q_serializes_as_null() {
    TempDir temp;
    const auto path = temp.path / "result.json";
    auto input = quadratic();
    input.history[0].qoi[0] = std::numeric_limits<double>::quiet_NaN();
    input.history[1].qoi[1] = std::numeric_limits<double>::infinity();
    const auto r = calculated(input);
    upsert(path, r);
    const auto output = read_json(path);
    const auto& doors = output.at("mesh_convergence").at("doors");
    require(doors.at(0).at("q").at(0).is_null(), "NaN Q must be explicit JSON null");
    require(doors.at(1).at("q").at(1).is_null(), "infinite Q must be explicit JSON null");
    near(doors.at(2).at("q").at(2).as<double>(), 131.0 / 64.0, 0.0, "finite Q preserved");
    require(output.at("verdict").as<std::string>() == "fail", "nonfinite Q fails closed");
}
} // namespace

int main() {
    int failures = 0;
    const auto run = [&](const char* name, auto test) {
        try {
            test();
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        }
    };
    run("writes_i6_required_and_mesh_convergence", writes_i6_required_and_mesh_convergence);
    run("upsert_preserves_foreign_keys", upsert_preserves_foreign_keys);
    run("repeated_upsert_replaces_in_place", repeated_upsert_replaces_in_place);
    run("verdict_boolean_mapping", verdict_boolean_mapping);
    run("supplied_optionals_are_preserved_or_rejected",
        supplied_optionals_are_preserved_or_rejected);
    run("upsert_rejects_empty_path", upsert_rejects_empty_path);
    run("upsert_rejects_wrong_case_keys", upsert_rejects_wrong_case_keys);
    run("upsert_rejects_missing_required_fields", upsert_rejects_missing_required_fields);
    run("zero_q_serializes_explicit_nulls", zero_q_serializes_explicit_nulls);
    run("absent_and_empty_files_create_synthetic_i6", absent_and_empty_files_create_synthetic_i6);
    run("parse_and_filesystem_failures_return_result", parse_and_filesystem_failures_return_result);
    run("nonfinite_raw_q_serializes_as_null", nonfinite_raw_q_serializes_as_null);
    return failures == 0 ? 0 : 1;
}
