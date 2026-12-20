#include "chipcae/mesh/screen_layer_resolution/v1.hpp"

// RED-phase link stubs only. No geometry, numerical operator or validation implemented.
namespace chipcae::mesh::screen_layer_resolution::v1 {
namespace {
Error missing() {
    return {"$", "NOT_IMPLEMENTED: c1218-mesh-layer"};
}
} // namespace
Expected<Mesh> build_layers(const Input&) {
    return missing();
}
Expected<std::size_t> local_index(const LayerGrid&, std::size_t, std::size_t) {
    return missing();
}
Expected<std::size_t>
adapt_index(std::size_t, std::size_t, std::size_t, std::size_t, std::size_t, std::size_t) {
    return missing();
}
Expected<Interfaces> build_interfaces(const Mesh&) {
    return missing();
}
Expected<Solution> solve_candidate(const Mesh&, const Interfaces&, const ThermalInput&) {
    return missing();
}
Expected<Audit> audit(const Mesh&, const Interfaces&, const ThermalInput&, const Solution&) {
    return missing();
}
bool accepts(Gate, double) {
    return false;
}
Expected<std::vector<double>> f8_roundtrip(std::span<const double>) {
    return missing();
}
Expected<Audit> authorize(std::span<const Evidence>) {
    return missing();
}
} // namespace chipcae::mesh::screen_layer_resolution::v1
