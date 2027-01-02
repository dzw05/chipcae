#include "chipcae/mesh/screen_layer_resolution/v1.hpp"

#include <Kokkos_Core.hpp>
#include <cmath>
#include <stdexcept>
namespace api = chipcae::mesh::screen_layer_resolution::v1;
void check(bool ok) {
    if (!ok)
        throw std::runtime_error("review regression failed");
}
int main(int argc, char** argv) {
    Kokkos::ScopeGuard runtime(argc, argv);
    api::Input in;
    in.layers = {{"a", "m", 1, 1, 1}, {"b", "m", 1e-9, 1, 1}};
    auto m = std::get<api::Mesh>(api::build_layers(in));
    auto f = std::get<api::Interfaces>(api::build_interfaces(m));
    api::ThermalInput t;
    t.ambient_K = 307;
    auto s = std::get<api::Solution>(api::solve_candidate(m, f, t));
    check(std::abs(s.powers[0].lower_W + s.powers[0].upper_W) < 1e-8);
    check(std::get<api::Audit>(api::audit(m, f, t, s)).synthetic_ok);
    for (int mutation = 0; mutation < 5; ++mutation) {
        auto bad = f;
        if (mutation == 0)
            bad.faces.clear();
        if (mutation == 1)
            bad.faces.push_back(bad.faces[0]);
        if (mutation == 2)
            bad.faces[0].upper = 0;
        if (mutation == 3)
            bad.faces[0].area *= 2;
        if (mutation == 4)
            bad.by_parent.clear();
        check(std::holds_alternative<api::Error>(api::solve_candidate(m, bad, t)));
    }
    for (int mutation = 0; mutation < 4; ++mutation) {
        auto bad = m;
        if (mutation == 0)
            bad.input.contact = "unsupported";
        if (mutation == 1)
            bad.input.layers.clear();
        if (mutation == 2)
            bad.input.layers[0].thickness *= 2;
        if (mutation == 3)
            bad.input.layers[0].dx = .5;
        check(std::holds_alternative<api::Error>(api::solve_candidate(bad, f, t)));
        check(std::holds_alternative<api::Error>(api::audit(bad, f, t, s)));
        check(std::holds_alternative<api::Error>(api::build_interfaces(bad)));
    }
    in.layers[0].dx = 0x1p-60;
    check(std::holds_alternative<api::Error>(api::build_layers(in)));
}
