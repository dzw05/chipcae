Candidate, not for merge, UNVERIFIED

Standalone synthetic screen-case/2 to native-input/2 file converter. Build this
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
moved or deleted; z is copied directly, preserving real 2.3 micrometre layers.
Materials, powers, source areas and boundary values retain their input values. Product validation and
heat balance audit remain authoritative; successful serialization does not
prove numerical suitability or successful solution.

Format references at dda19846: solvers/struct_thermal/src/product.cpp grid and
read_dies, src/native_v2_reader.hpp problem_v2 and native_boundaries, and
tools/native_conv/v2_conversion.py _serialize_v2. This tool adds no v1 route.
