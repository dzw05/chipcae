# Independent mapping checker

This leaf implements an independent synthetic mapping checker and mutation suite.
It links no production mapping, Clipper, Morton ordering or polygonized-circle
oracle. Internal symbols remain confined to this leaf.

Standalone reproduction (from the repository root):

```sh
cmake -S tests/vv/screen_mapping_gate -B build/c1218-vv-mapping -DCHIPCAE_BUILD_TESTS=ON
cmake --build build/c1218-vv-mapping -j2
ctest --test-dir build/c1218-vv-mapping --output-on-failure --no-tests=error -R '^screen_vv_mapping$'
```

A parent project may call `enable_testing()` and `add_subdirectory()` on this leaf.
There is exactly one CTest registration, `screen_vv_mapping`, with a 120-second
limit and labels `screen;vv;tierA;numerical`. Disabling the required tests fails
configuration. Root registration is outside this card's allowed file scope.

`fixtures/generate.cpp` contains analytic positive vectors and corruptions; the
independent required-case manifest is in `tests/test_mapping.cpp`. Every named
case must execute exactly once; assertion failures accumulate so one missing
feature cannot hide later branches. Empty execution, missing cases, duplicates
and skips fail. There are no XFAILs or skip return codes.

Geometry uses integer DBU coordinates and an explicit metres/DBU scale (normally
1 for readable synthetic SI arithmetic). Cells have index `((j*nx+i)*nz+k)`.
Polygon overlap is union, explicit holes subtract, and volume is XY intersection
area times actual Z overlap with each ordered layer. Empty copper is valid;
missing required geometry is invalid. Empty source and zero power preserve the
geometry. Expected volumes are literal analytic areas, never checker outputs.

Via identity is the case-sensitive physical ID, independent of coordinates.
Endpoints follow the layout's layer order, including both endpoint layers;
reversal is invalid. The conductor occupies the annulus between its radii over
that span. Copper is the union of planar copper and via metal, so metal already
inside a full pad is not added twice. A connection requires geometric contact at
both declared endpoints. A connection contribution is the annular cross-section
in m² and is counted once per physical via. Connection check values report the
dimensionless claimed/reference area ratio. Reference area is pi*(R²-r²), not a
polygon approximation. Clipped circles require analytic intersection evidence;
this first acceptance suite permits explicit UNVERIFIED for that unsupported
case. Checked rational overflow must reject input before integration.

For each cell and each layer the volume gate is abs(mapped-reference)/reference
<= 1e-12; zero reference requires exactly zero mapped volume. The helper tests
nextafter on both sides and equality for both signs. End-to-end vectors use
representable volumes bracketing the gate (the decimal error threshold itself is
not always attainable by subtracting two binary64 volumes). No physical epsilon
is introduced. Wiener bounds for f=(1/2,1/2), k=(1,4) are [1.6,2.5]; inclusive
endpoints and one-ULP outside values are tested. Fractions are checked separately.
Known failures take precedence over absent connectivity evidence. Unknown
connectivity, vendor data without original layout, and diag3 diagonal direction
risk retain UNVERIFIED reasons. These tests cannot certify a product adapter or
engineering applicability. V&V/solver owners still owe original checker and
mapping zero-rule signatures; V&V/product owners owe engineering tolerances.

The driver writes metrics only to the CTest-supplied build output path, including
failed cases: stage wall seconds, input cell count, whole-process Linux peak RSS
(KiB converted to bytes), and exchange bytes (zero for these in-memory calls).
The 1M-cell case requires one million cell verdicts and applies a decimal
1 GB = 1,000,000,000 byte process RSS limit, including fixture and report storage.
Serialization vectors are nonphysical auxiliary f8 values, including signed zero
and a NaN payload, and demand bitwise preservation. Display precision cannot
change decisions. No thermal solve or real-board fixture is run here.

Implementation details (GREEN implementation)

The checker uses a separate, bounded exact rational sweep rather than a production
mapping library. Numerators and denominators are reduced signed 64-bit integers;
every arithmetic operation and cross product is checked for overflow. Coordinates
are restricted to [-1,000,000, 1,000,000] DBU. Range or arithmetic overflow rejects
input; it never falls back to floating point. Supported synthetic polygon edges
are horizontal, vertical, and ±45 degrees. Simple polygon rings use even/odd
interior semantics; holes subtract from their own polygon before polygon union.
Slabs split at vertices, edge intersections and cell clipping intersections. The
occupied interval length at the slab midpoint integrates the affine length exactly.
Planar area and actual integer layer overlap are accumulated as exact rational
volumes, then converted to binary64 at the physical comparison boundary using
the explicit DBU scale. Analytic annular contributions use binary64 pi. The SI volume unit is m³;
fractions are dimensionless and conductivity is W/(m·K).

Planar integration is cached only for a single XY column, then reused across Z.
Every cell still receives separate volume, fraction and tensor decisions. Layer
references are separately accumulated. Claimed fractions must be finite, in [0,1],
sum to exactly one and equal geometry-derived fractions; there is no invented
fraction tolerance. Wiener bounds are independently computed from geometry.
For `scalar`, conductivity[0] is the scalar; the other two storage entries are
inactive. For `diag3`, all three entries are eigenvalues. All enum spellings and
identifiers are case sensitive. Physical layer and connection order is retained.
Unique IDs share one namespace across input objects; references resolve exactly.

Bridge checking constructs a contact graph of the union's occupied slab intervals,
joining neighboring intervals only across positive shared cross-section. Holes
can split that graph. The selected bridge axis spans the mesh domain on its
specified layer. Via spans include their ordered endpoint layers. Endpoint contact
is established for complete annular-pad coverage and disproved for disjoint pads;
partial annular-pad contact remains UNVERIFIED. Partial planar/annular unions,
clipped annuli and intersecting annuli are unsupported, rather than approximated.
Different physical IDs are never deduplicated by coordinate coincidence.

`SMGR/1` is a length-delimited binary report format: eight-byte little-endian
unsigned lengths/counts, raw string bytes, status ordinal and raw binary64 bits.
It preserves report order, signed zero and NaN payloads; the reader rejects unknown
versions/statuses, truncation, invalid lengths and trailing bytes. Decisions are
stored explicitly and never reconstructed from display-rounded numbers.

The original TEST-FIRST history and its 87-case manifest remain intact. Additional
implementation checks may extend the manifest but cannot remove cases. Fixtures
are split into generation helpers, positive vectors and mutations. Internal types
live in `types.hpp`, with checking and codec declarations in `checker.hpp`.
This leaf does not accept a product adapter. A future adapter requires a reviewed
merged upstream SHA, a versioned interface and a mandatory dependency check.

Deviations: no external exact-arithmetic dependency is required; checked bounded
rational arithmetic is implemented locally. The existing fixture declaration
header is retained rather than introducing separate declaration headers for each
vector file. Resource instrumentation remains in the aggregate driver (where it
measures the whole process, including both retained million-cell reports), while
`report.cpp` implements the deterministic exchange codec. No root registration,
product adapter or engineering-acceptance claim is added.
