#include "chipcae/adapt/cutcell/direct.hpp"
#include "chipcae/adapt/cutcell/quadratic_state.hpp"
#include "package_fixture.hpp"

#include <sstream>
using namespace package_study;
int main() {
    try {
        Fixture f;
        const auto mesh = build_mesh(f.background, f.geometry);
        test::require(bool(mesh), mesh.error.c_str());
        f.mechanics.delta_temperature.assign(mesh.value->cells.size(), 1);
        std::ostringstream log;
        auto* previous = std::cerr.rdbuf(log.rdbuf());
        const auto state = k2::mechanics_state(*mesh.value, f.mechanics);
        std::cerr.rdbuf(previous);
        test::require(bool(state), state.error.c_str());
        test::require(log.str().find("solver=amg-cg") != std::string::npos,
                      "package path must report solver=amg-cg");
        test::require(log.str().find("direct n=") == std::string::npos,
                      "package path must never call sparse_direct");
        test::require(state.value->relative_residual <= 1.6e-12, "package residual");
        // Direct verification is forbidden above the owner 20000-DOF limit.
        CsrMatrix large;
        large.offsets.push_back(0);
        for (std::size_t i = 0; i < 20001; ++i) {
            large.columns.push_back(i);
            large.values.push_back(1);
            large.offsets.push_back(i + 1);
        }
        const auto forbidden = sparse_direct(large, std::vector<double>(large.size(), 1));
        test::require(!forbidden && forbidden.error.find("verification") != std::string::npos,
                      "direct hard verification-size guard");
        std::cout << log.str();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
