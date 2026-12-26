Candidate, not for merge, UNVERIFIED

Standalone screen-case/2 to native-input/2 file converter. Its tests use only
synthetic inputs; the engineering-scale one (876150 cells before the edge fix,
867328 after) is a synthetic fixture, not real RB1 data or a real operating case. Build this
directory with CMake and jsoncons; it compiles the existing v2::parse without
linking any thermal solver. Invoke `screen_native_convert input output nx ny`,
then separately invoke the product `struct_thermal solve output field`.

The requested nx/ny subdivisions are augmented with exact source rectangle
edges. Original z coordinates and all six boundary conditions are retained.
Material IDs are written in product x/y/z order; isotropic scalar conductivity
is repeated in the three material slots. Direction flags are zero.

Each positive surface source receives a reporting die covering its rectangle
and the z cell immediately below its plane (above for the bottom boundary).
These are synthetic reporting regions, not inferred physical chip identities.
Overlapping reporting regions, missing sources, incompatible native IDs, zero
surface power, and grids above one million cells are rejected. Output geometry
uses exact physical doubles. Only generated x/y nodes within one or two
`std::nextafter(edge, node)` steps of an original footprint endpoint or source
rectangle edge are replaced by that exact edge. At three steps or more they
remain unchanged. This local representable-number rule removes arithmetic
roundoff, without a global or footprint-relative tolerance. Distinct physical
edges within two steps, multiple matching edges, and chains of generated nodes
snapping to one edge are rejected with rc=2 and a reason. No physical edge is
moved or deleted; z is copied directly, preserving physical 2.3 micrometre layers.
Materials, powers, source areas and boundary values retain their input values. Product validation and
heat balance audit remain authoritative; successful serialization does not
prove numerical suitability or successful solution.

Format references at dda19846: solvers/struct_thermal/src/product.cpp grid and
read_dies, src/native_v2_reader.hpp problem_v2 and native_boundaries, and
tools/native_conv/v2_conversion.py _serialize_v2. This tool adds no v1 route.

CTest cases: screen_native_process_{small_contract, synthetic_scale_snapped,
pre_snap_failure_counterexample, thin_layer_kept, distinct_interfaces,
ambiguous_multiple_edges, chain_rejected}. The pre-fix counterexample runs a
converter binary built from commit 4b6ba0be, passed as
-DSCREEN_PRE_SNAP_CONVERTER=<path>; without it that test reports Skipped.
