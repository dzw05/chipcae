# Mapping checker acceptance tests (RED stage)

This leaf contains synthetic acceptance vectors and deliberately empty link stubs.
No independent integrator or mapping checker is implemented yet. The aggregate must
fail assertions until those features exist. It never links production mapping,
Clipper, Morton ordering, or a tessellated-circle oracle. Internal proposed API
symbols are confined to this directory and do not change public interfaces.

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
in m² and is counted once per physical via. Reference area is pi*(R²-r²), not a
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
