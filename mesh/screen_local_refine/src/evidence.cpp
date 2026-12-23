#include <chipcae/mesh/screen_local_refine/v1.hpp>
namespace chipcae::mesh::screen_local_refine {
EvidenceV1 collect_evidence(const PatchMeshV1& mesh, const ProjectionV1& p) {
    EvidenceV1 out;
    // Offline candidates built by build_patch currently always have eligible=false.
    out.eligible = mesh.eligible;
    for (const auto* q :
         {"power", "geometric_moment", "load_moment", "temperature", "interface_flux"}) {
        EvidenceItem item{q,
                          "UNVERIFIED",
                          "Approved reference, applicability, tolerance and dual checker "
                          "signatures missing; no numerical acceptance assigned",
                          "I25@3.2 section 1.4; n0-freeze-unverified-1220-0914; "
                          "screen-checks-evidence method checklists",
                          "Zhiwei",
                          0,
                          0,
                          0};
        if (item.quantity == "power")
            for (const auto& e : p.entries)
                item.raw += e.power;
        out.items.push_back(item);
    }
    return out;
}
} // namespace chipcae::mesh::screen_local_refine
