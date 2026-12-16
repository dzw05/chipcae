#pragma once

#include "chipcae/io/vtkhdf_results.hpp"

namespace chipcae::io {
// Reads only the hex subset of this repository's current ResultsWriter step-file layout:
// /VTKHDF is a PartitionedDataSetCollection and /VTKHDF/hex is an UnstructuredGrid.
// Both groups must have the writer's fixed-width Type string and an integer Version
// attribute of shape [2] equal to {2, 8}. Construction validates these headers.
// General VTKHDF layouts and compatibility across writer schema changes are unsupported;
// there is no schema migration or fallback. Other blocks and the manifest are ignored.
// The step file must remain unchanged for the reader's lifetime. Operations open it read-only
// and throw std::runtime_error for unsupported metadata, invalid data or unavailable HDF5.
class ResultsReader {
public:
    explicit ResultsReader(std::filesystem::path step_file);
    // Actual dataset names: PointData first, then CellData, each sorted by unsigned bytes.
    // Names appearing in both groups are listed twice. Extra names are enumerated even if
    // read_hex cannot map them to a ResultsPartition member.
    std::vector<std::string> field_names() const;
    // Always reads Points [N,3] and Connectivity [8*M]. Supported fields are PointData's
    // T and U, and CellData's layer_id, material_id, cell_kind, elem_gid, volume,
    // copper_fraction and conductivity_diag. U and conductivity_diag have three components;
    // the rest are scalars. Requested shapes and tuple counts must match the topology.
    // Duplicate requests are ignored; an empty selection returns only topology. Unknown or
    // absent requested fields throw. Unrequested fields are not read or validated.
    ResultsPartition read_hex(const std::vector<std::string>& fields) const;

    // Enumerates cut PointData then CellData, with the same ordering/duplicate rules as hex.
    // Includes unmappable datasets without reading field payloads.
    std::vector<std::string> cut_field_names() const;
    // Returns cut topology and requested fields; hex and unrequested fields remain empty.
    // Validates cut headers, integer counts, offsets, references and polyhedron Types (42).
    // Preserves empty topology offsets {0}; Types and counts are not retained.
    // Field names, components, duplicate requests and errors follow read_hex semantics,
    // with tuple counts taken from cut points/cells. Unrequested fields are not validated.
    ResultsPartition read_cut(const std::vector<std::string>& fields) const;

private:
    std::filesystem::path step_file_;
};
} // namespace chipcae::io
