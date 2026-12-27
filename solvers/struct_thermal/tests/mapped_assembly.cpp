// Exercise the production parser, assembly and solver with self-generated geometry only.
#define main mapped_cli_main
#include "../src/mapped_product.cpp"
#undef main

#include <chrono>
#include <fstream>
#include <unistd.h>

namespace {
void check(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
}
J fixture() {
    return J::parse(R"({
      "placement_m":[0,0,0],
      "bodies":[
        {"id":"die","role":"silicon","lo_m":[0.002,0.002,0.002],"hi_m":[0.008,0.008,0.003],"volume_m3":3.6e-8,"k_W_mK":148},
        {"id":"tim","role":"tim","lo_m":[0,0,0.003],"hi_m":[0.01,0.01,0.004],"volume_m3":1e-7,"k_W_mK":0.5},
        {"id":"lid","role":"lid","lo_m":[0,0,0.004],"hi_m":[0.01,0.01,0.005],"volume_m3":1e-7,"k_W_mK":394},
        {"id":"glue","role":"adhesive","lo_m":[0,0,0.001],"hi_m":[0.001,0.001,0.0011],"volume_m3":1e-10,"k_W_mK":0.5}
      ],
      "contacts":[
        {"a":"die","b":"tim","axis":2,"coordinate_m":0.003,"lo_m":[0.002,0.002,0.003],"hi_m":[0.008,0.008,0.003],"area_m2":3.6e-5,"distance_m":0},
        {"a":"tim","b":"lid","axis":2,"coordinate_m":0.004,"lo_m":[0,0,0.004],"hi_m":[0.01,0.01,0.004],"area_m2":1e-4,"distance_m":0}
      ],
      "lower_path":{"kind":"air_gap","material_ref":"air_opening_reg","k_W_mK":0.02551,"gap_m":0.001}
    })");
}
Problem board() {
    Problem p;
    p.x = {0, .005, .01};
    p.y = {0, .01};
    p.z = {0, .001};
    p.materials = {{Tensor::diag3, {2, 3, 4}}, {Tensor::diag3, {5, 6, 7}}};
    p.material = {0, 1};
    p.direction = {1, 0};
    return p;
}
void reject(const J& a) {
    auto p = board();
    const auto original = p.material;
    bool rejected = false;
    try {
        assemble_geometry(a, p);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    check(rejected && p.material == original && p.z == board().z,
          "invalid geometry accepted or partially changed input");
}
// The production reader rejects a correctly hashed assembly whose board and
// material files are not the RB1 originals, before reading native evidence.
void reject_foreign_identity() {
    const auto dir =
        std::filesystem::temp_directory_path() / ("rb1-identity-" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    auto write = [&](const std::string& name, const std::string& text) {
        std::ofstream(dir / name) << text;
        J ref;
        ref["path"] = name;
        ref["sha256"] = chipcae::io::file_sha256(dir / name)->hex;
        return ref;
    };
    J a = fixture();
    a["schema"] = "chipcae.rb1-assembly/1";
    a["units"] = "m";
    a["mapped_sha256"] = "synthetic-mapped";
    a["source_step"] = write("step.stp", "synthetic step");
    a["source_board"] = write("board.xml", "synthetic board");
    a["source_materials"] = write("materials.json", "{}");
    a["native_evidence"] = write("native.json", "{}");
    std::string text;
    a.dump(text);
    const auto ref = write("assembly.json", text);
    auto p = board();
    std::string why;
    try {
        real_assembly(ref, dir / "condition.json", "synthetic-mapped", p);
    } catch (const std::invalid_argument& error) {
        why = error.what();
    }
    std::filesystem::remove_all(dir);
    check(why == "RB1 original board/material identity mismatch" &&
              p.material == board().material && p.z == board().z,
          "foreign board/material identity accepted or input changed");
}
} // namespace
int main() try {
    Kokkos::ScopeGuard runtime;
    reject_foreign_identity();
    auto a = fixture();
    auto p = board();
    assemble_geometry(a, p);
    check(p.surface_sources.size() == 1 && near(p.surface_sources[0].watts, 30),
          "source count/power");
    check(p.boundaries.size() == 6 && p.boundaries[5].kind == BoundaryKind::convective &&
              near(p.boundaries[5].h, 1000) && near(p.boundaries[5].temperature_K, 298.15),
          "lid condition");
    std::size_t cell = 0;
    double original_volume[2]{};
    for (std::size_t i = 0; i + 1 < p.x.size(); ++i)
        for (std::size_t j = 0; j + 1 < p.y.size(); ++j)
            for (std::size_t k = 0; k + 1 < p.z.size(); ++k, ++cell)
                if (p.z[k + 1] <= .001) {
                    const auto id = p.x[i] < .005 ? 0U : 1U;
                    check(p.material[cell] == id && p.direction[cell] == (id == 0 ? 1 : 0),
                          "PCB material or direction changed during refinement");
                    original_volume[id] +=
                        (p.x[i + 1] - p.x[i]) * (p.y[j + 1] - p.y[j]) * (p.z[k + 1] - p.z[k]);
                }
    check(near(original_volume[0], 5e-8) && near(original_volume[1], 5e-8), "PCB volume changed");
    auto r = solve(p);
    check(bool(r), "assembled solve rejected");
    check(r.value().true_relative_residual <= 1e-12 && near(r.value().balance.input_W, 30) &&
              near(r.value().balance.injected_W, 30) && near(r.value().balance.external_W, 30),
          "assembled residual/power balance");
    for (std::size_t side = 0; side < 5; ++side)
        check(std::abs(r.value().balance.side_W[side]) <= 1e-12, "adiabatic side leaked");
    std::ostringstream audit;
    write_audit_json(audit, p, r.value());
    const auto receipt = J::parse(audit.str());
    check(receipt.at("receipt").at("xyz_m").size() == 3 &&
              receipt.at("receipt").at("temperature_K").as<double>() > 298.15,
          "hotspot receipt");
    auto bad = a;
    bad["bodies"][3]["lo_m"] = J::parse("[0.001,0.002,0.002]");
    bad["bodies"][3]["hi_m"] = J::parse("[0.002,0.003,0.0021]");
    reject(bad); // An undeclared lateral STEP contact must not become a conductive grid face.
    bad = a;
    bad["bodies"][1]["lo_m"][2] = .003 + 1e-15;
    reject(bad); // Even a sub-tolerance gap is not a proven shared face.
    bad = a;
    bad["contacts"] = J::array();
    reject(bad);
    bad = a;
    bad["contacts"][0]["area_m2"] = 1e-4;
    reject(bad);
    bad = a;
    bad["contacts"][0]["distance_m"] = 1e-9;
    reject(bad);
    bad = a;
    bad["contacts"][0]["a"] = "missing";
    reject(bad);
    bad = a;
    bad["contacts"].push_back(bad["contacts"][0]);
    reject(bad);
    bad = a;
    bad["bodies"][0]["volume_m3"] = 1e-7;
    reject(bad);
    bad = a;
    bad["bodies"][0]["k_W_mK"] = -1;
    reject(bad);
    bad = a;
    bad["bodies"][0]["role"] = "unknown";
    reject(bad);
    bad = a;
    bad["bodies"][3]["role"] = "silicon";
    reject(bad);
    bad = a;
    bad["bodies"][0]["extra"] = true;
    reject(bad);
    bad = a;
    bad["lower_path"]["gap_m"] = .002;
    reject(bad);
    bad = a;
    bad["lower_path"]["k_W_mK"] = .5;
    reject(bad);
    bad = a;
    bad["placement_m"][0] = .01;
    reject(bad);
    // Full parser rejects absent evidence, stale mapping identities, and duplicate keys.
    const auto root = std::filesystem::temp_directory_path() /
                      ("chipcae-assembly-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(root);
    struct Cleanup {
        std::filesystem::path root;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(root, ec);
        }
    } cleanup{root};
    std::ofstream(root / "duplicate.json") << R"({"schema":1,"schema":2})";
    bool caught = false;
    try {
        read_json(root / "duplicate.json");
    } catch (const std::invalid_argument&) {
        caught = true;
    }
    check(caught, "duplicate evidence key accepted");
    caught = false;
    try {
        real_assembly(
            J::parse(R"({"path":"missing","sha256":"bad"})"), root / "c.json", "mapping", p);
    } catch (const std::invalid_argument&) {
        caught = true;
    }
    check(caught, "missing evidence accepted");
    std::ofstream(root / "assembly.json")
        << R"({"schema":"chipcae.rb1-assembly/1","units":"m","mapped_sha256":"stale","source_step":{},"source_board":{},"source_materials":{},"native_evidence":{},"placement_m":[],"bodies":[],"contacts":[],"lower_path":{}})";
    J ref;
    ref["path"] = "assembly.json";
    ref["sha256"] = chipcae::io::file_sha256(root / "assembly.json")->hex;
    caught = false;
    try {
        real_assembly(ref, root / "c.json", "mapping", p);
    } catch (const std::invalid_argument&) {
        caught = true;
    }
    check(caught, "stale mapping identity accepted");
    J provenance = J::parse(
        R"({"schema":"chipcae.screen-trace-evidence/1","source":{"kind":"board"},"mapped_problem":{"sha256":"mapping"},"material_map":{"sha256":"materials"},"mapper":{"raw_sha256":"board"},"originals":[{"sha256":"board"}]})");
    J binding = J::parse(
        R"({"source_board":{"sha256":"board"},"source_materials":{"sha256":"materials"}})");
    native_provenance(provenance, binding, "mapping");
    for (const auto key : {"source", "mapped_problem", "material_map", "mapper", "originals"}) {
        auto wrong = provenance;
        wrong[key] = J::null();
        caught = false;
        try {
            native_provenance(wrong, binding, "mapping");
        } catch (const std::exception&) {
            caught = true;
        }
        check(caught, "unproven native import accepted");
    }
    provenance["source"]["kind"] = "synthetic";
    caught = false;
    try {
        native_provenance(provenance, binding, "mapping");
    } catch (const std::exception&) {
        caught = true;
    }
    check(caught, "synthetic native evidence accepted as RB1");
    std::cout << "self-generated assembly: preservation, 30W, residual, hotspot, rejection PASS\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
