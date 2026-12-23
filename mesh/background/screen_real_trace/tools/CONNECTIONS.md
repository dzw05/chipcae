# Drilled connection inventory

`python3 connections.py layout.xml material-map.json output.json`

The output contains a request fragment (`connections`, `connection_source`) and
separate inventory and counters. Only the two fragment fields belong in a #572
manifest. Source records identify the tool, Git HEAD, layout SHA256 and material
mapping SHA256. Run from a clean committed worktree for reproducible provenance.
No real input or derived output belongs in Git.

The implemented input subset is direct LayerFeature/Set/Hole geometry with
DRILL/Span, Set geometry referring to PadStackDef, and a named net. All Hole
records must be accounted for. Missing/ambiguous mappings, unsupported units,
missing endpoints, duplicate hole identities and invalid sections fail the whole
inventory. Plating is read from numeric `via_plating_thickness_m@first|last#diameter`
entries in the mapping, never computed from a fallback constant.

Contract: src/manifest.cpp:343-385 validates connection_source as a string,
unique connection_id, feature, first/last layer references, metal, imported
ownership and center_um/diameter_um/wall_um. Net and padstack are provenance
in the inventory, not extra request fields. src/ecad_adapter.cpp remains the
independent importer and geometry reconciliation gate.

`screen-trace-native` uses the same manifest/import/geometry gates as the
existing CLI and exports the mapper fields in native C order [nx,ny,nz].
It bypasses only the I25 permutation; all mapper integrity checks remain.
The export is binary evidence arrays, not a serialized C++ Mapping object.
A thermal consumer still needs to construct its Mapping with these arrays.

UNVERIFIED: real contact graph and #551 connectivity checking. At b229883a,
material/screen_connections/src/connectivity.cpp:77-104 clips rectangles to
[0,2]^2; :174-176 combines supplied endpoint contact flags with this test.
It cannot establish contacts of real drilled annuli without an additional
geometric contact adapter. No rectangle envelope or supplied true contact flag
is used as a replacement proof here. Do not issue projection.ok on the basis
of inventory generation or native export alone.
