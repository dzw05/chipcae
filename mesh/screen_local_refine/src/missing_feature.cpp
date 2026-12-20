#include <chipcae/mesh/screen_local_refine/v1.hpp>
// Test-first link stubs only. No geometry, validation, numerical or evidence behavior yet.
namespace chipcae::mesh::screen_local_refine {
PatchMeshV1 build_patch(const PatchInputV1&) {
    return {};
}
TransitionsV1 build_transitions(const PatchMeshV1&) {
    return {};
}
ProjectionV1 project_sources(const PatchMeshV1&, const std::vector<Source>&) {
    return {};
}
FaceSidesV1 recover_face_sides(double, double, double, double, double, double, double) {
    return {};
}
EvidenceV1 collect_evidence(const PatchMeshV1&, const ProjectionV1&) {
    return {};
}
} // namespace chipcae::mesh::screen_local_refine
