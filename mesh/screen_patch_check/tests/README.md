# Offline patch checks

Configure the leaf with Release and CHIPCAE_BUILD_TESTS=ON. The standalone
configuration also prepares a small external project in the build tree under
host. Configure that directory as a second source tree to exercise
add_subdirectory. An installed jsoncons include directory may be supplied via
PATCH_CHECK_JSON_INCLUDE.

The CLI reads one patch-check/1 object on stdin or with --file PATH. The optional
single argument on stdin is the case ID. To reproduce a full fixture, use
--batch PATH with one of the group files emitted by the aggregate. A batch holds
one base object and ordered cases with edits of the form [array, index, value].
An edit may replace an entry, append at size, or remove the last entry with
null. Edits are undone after each case. Verdicts are in JSON. A completed
negative case can therefore have exit code zero.

The base object uses [x0,y0,z0,x1,y1,z1] half-open integer boxes and a uniform
original grid of shape [nx,ny,nz]. Block IDs denote sources. Original indices
are z-fastest, then x, then y. The candidate cell ID indexes its temperature
reference. Internal faces occur once, pointing in the positive axis direction.
The left cell owns the outward flux. Rectangles use the remaining axes in
ascending order, with both lower bounds first. Domain boundaries have a null
right cell. All mesh coordinates use length_scale_si. The optional independent
coarse_face and fine_faces rectangle example is already in metres.

The fixtures use exact dyadic geometry, zero source and a diagonal conductivity.
Probe rows hold x,y,z in metres followed by local, full-domain and whole-layer
kelvin at that same location. The checker evaluates a normal line from each
cell center separately. This avoids a tangential temperature shift across
nonconforming faces.

In evidence/, cases.json and results.json index objects.jsonl.gz by one-based
line. Each check supplies column names for its object rows. Rows inherit the
case and check IDs. Tile detail holds the elementary box, original index,
source and candidate links. Face detail holds axis, plane, rectangle, left,
right and normal. Probe output holds coordinates, baseline, local, signed
difference, absolute difference and relative difference. A missing denominator
gives null. Only the aggregate judges whether an expected failure was detected.

The optional PATCH_CHECK_HANDOFF directory provides the frozen references and
two original method lists. The source report verifies available file bytes at
the pinned commits and records absent evidence, conflicts and unsigned methods.
No execution authority or engineering acceptance is issued. The fixed HMM
floor metric applies only to the nonzero test identified by the HMM source row
for original_relative. Native metrics require the effective rtol and exit
decision. Offline cost records are compared only under matching conditions.
The timing and RSS fields concern the synthetic checks alone.
