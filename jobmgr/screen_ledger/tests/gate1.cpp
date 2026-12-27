// I25 gate 1 (ruling 12-27 08:44, option 1A): only cc_struct_tpfa/1 is opened at the
// production capability adapter; no signature, identity or lock evidence is fabricated.
#include "native.hpp"
#include "screen_adapters.hpp"

#include <iostream>
using namespace chipcae::screen;
// Test-only link substitute: verbatim copy of the unsigned production declaration at
// apps/chipcae-screen/native/src/native.cpp:112 (ed548f16). No solver or authority.
namespace chipcae::screen::native_v1 {
std::string capabilities() {
    return R"({"methods":[{"method":"cc_struct_tpfa/1","method_version":"1","limits":{"mesh_cells":1000000},"tensor_kinds":["scalar","diag3"],"resolution_modes":["global_structured"],"checker_lock_sha256":null}],"dispatchable":false,"error":"UNSUPPORTED"})";
}
bool execute_preparation(const std::filesystem::path&, const Preparation&) {
    return false;
}
} // namespace chipcae::screen::native_v1
static std::string code_of(const Adapters& a, const std::string& method) {
    Json c = Json::object();
    c["method"] = method;
    try {
        (void)a.capability(c);
    } catch (const Rejection& e) {
        return e.code;
    }
    return "";
}
int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "";
    try {
        const auto adapters = production_adapters(std::filesystem::temp_directory_path() /
                                                  "test-only-gate1-unused-store");
        if (!adapters.capability)
            throw std::runtime_error("capability adapter missing");
        if (mode == "hmm_closed") {
            // HMM is reference only; its capability is not opened in production.
            if (code_of(adapters, "fvm_hmm_face/1") != "UNSUPPORTED")
                throw std::runtime_error("fvm_hmm_face/1 capability not closed");
        } else if (mode == "unknown_closed") {
            if (code_of(adapters, "bogus_method/1") != "UNSUPPORTED")
                throw std::runtime_error("unknown method capability not closed");
        } else if (mode == "struct_unsigned") {
            // The structured method reports the real declaration verbatim and stays
            // unsigned: no placeholder lock, dispatchable stays false.
            Json c = Json::object();
            c["method"] = "cc_struct_tpfa/1";
            const auto cap = adapters.capability(c);
            if (cap != parse_strict(native_v1::capabilities()))
                throw std::runtime_error("production declaration altered");
            if (!cap.at("methods")[0].at("checker_lock_sha256").is_null() ||
                cap.at("dispatchable").as<bool>())
                throw std::runtime_error("declaration claims a signature it does not have");
            if (cap.contains("checker_lock_sha256"))
                throw std::runtime_error("top-level lock fabricated");
        } else {
            throw std::runtime_error("unknown mode");
        }
        std::cout << mode << " PASS\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << mode << ": " << e.what() << '\n';
        return 1;
    }
}
