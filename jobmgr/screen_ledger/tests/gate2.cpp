// I25 gate 2 (ruling 12-27 08:44, option 2A): the production validate adapter calls the
// separate small screen-power/1 library (validate op only). Written after the gate-2
// implementation, as a behaviour check that the real library is reached; it is not a
// red-first test. Only rejection paths are exercised: no real case data is used.
#include "native.hpp"
#include "screen_adapters.hpp"

#include <iostream>
using namespace chipcae::screen;
namespace chipcae::screen::native_v1 {
std::string capabilities() {
    return R"({"methods":[],"dispatchable":false,"error":"UNSUPPORTED"})";
}
bool execute_preparation(const std::filesystem::path&, const Preparation&) {
    return false;
}
} // namespace chipcae::screen::native_v1
int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "wrong_lock";
    const std::string locked = "a1f6495a5c1ad82958959a2f1c665573ea34f5655435116532a2e0baefe73769";
    const auto adapters = production_adapters("/nonexistent-test-only-store");
    if (!adapters.validate || adapters.plan) {
        std::cerr << mode << ": validator missing or planner installed\n";
        return 1;
    }
    if (mode == "missing_lock") {
        // Review SHOULD: a request without checker_lock_sha256 is INPUT_INVALID, not a json error.
        Json bare = Json::object();
        bare["case"] = Json::object();
        try {
            adapters.validate(bare);
        } catch (const Rejection& error) {
            if (error.code == "INPUT_INVALID") {
                std::cout << mode << " PASS\n";
                return 0;
            }
            std::cerr << mode << ": code " << error.code << '\n';
            return 1;
        } catch (const std::exception& error) {
            std::cerr << mode << ": non-Rejection " << error.what() << '\n';
            return 1;
        }
        std::cerr << mode << ": accepted\n";
        return 1;
    }
    Json c = Json::object();
    c["checker_lock_sha256"] = mode == "wrong_lock" ? std::string(64, 'b') : locked;
    c["case"] = Json::object();
    const auto r = adapters.validate(c);
    const bool shape = text(r, "schema") == "screen-power/1" &&
                       text(r, "checker_lock_sha256") == text(c, "checker_lock_sha256") &&
                       r.contains("ok") && r.at("ok").is_bool() && !r.at("ok").as<bool>() &&
                       r.contains("errors") && r.at("errors").is_array() && !r.at("errors").empty();
    const auto field = shape ? text(r.at("errors")[0], "field") : std::string{};
    const bool where = mode == "wrong_lock" ? field == "/checker_lock_sha256"
                                            : field.rfind("/case", 0) == 0;
    if (!shape || !where) {
        std::cerr << mode << ": unexpected validator reply " << r.to_string() << '\n';
        return 1;
    }
    std::cout << mode << " PASS field=" << field << '\n';
}
