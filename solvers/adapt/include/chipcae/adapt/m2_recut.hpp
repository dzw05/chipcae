#pragma once
#include "chipcae/adapt/background.hpp"
#include "chipcae/mesh/cut/plane_cut.hpp"

namespace chipcae::adapt::private_adapter {
// M3-side adapter. M2's contracts remain unchanged. Each balanced leaf is cut
// independently; these arrays do not claim to encode an M2 nonconforming mesh.
struct CutModel {
    mesh::cut::CutGeometry geometry;
    std::optional<mesh::Footprint> outline;
    // Region planes are evaluated on the refined parent, not on the root axes.
    std::optional<mesh::StackModel> regions;
    mesh::AttributeTable attributes;
    mesh::Local attribute = 1;
    mesh::cut::CutOptions options;
};
struct CutCell {
    mesh::HexMeshArrays background;
    mesh::cut::CutLayerArrays cut;
    double fraction{};
};
Result<CutCell> recut_m2(const Box&, const CutModel&);
} // namespace chipcae::adapt::private_adapter
