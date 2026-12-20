# ECAD reviewed screen layers, internal v1

`adapt_v1(const EcadModel&, const AdaptContextV1&)` returns a complete projection
or source/field-specific diagnostics, never a partial projection. It reuses the
existing model, layers, vias and `apply_material_map`; no ECAD parser is added.
The leaf-owned header does not extend existing I1/I25 objects. Link
`chipcae::screen_layers` and bind consumers to this same v1 implementation.

The context producer supplies case-sensitive layer names, explicit bottom-to-top
order, a complete inventory, unique physical layer numbers, sealed source
references, opening evidence, material definitions, material evidence and reviewed
block/die rectangles. References use SHA-256 over exact bytes (including final
newlines); evidence logical filenames resolve next to the sealed material map.
Evidence versions, sources, digests, record order and dependency order are retained.
Only layout may be null, for no-copper cases with an explicit `missing-layout`
risk. An empty risk list is different from a missing risk field.

The adapter copies the model once and orders that copy before mapping, because
upstream copper-base mapping uses neighbouring container indices. It remaps
original via membership indices to physical indices, preserving endpoint names,
plating metadata and source parse indices. Missing plating, omitted masks,
unsupported import elements and unprojected components are rejected for review.
Pending upstream objects are never quietly removed to fit the layer limit.

Layers are restricted to 2–10 with exactly the reader's binary64 representations
of `40.0 * 1e-6` or `80.0 * 1e-6` metres. These are admission rules, without epsilon
or rounding. Thickness is accumulated directly in metres. Integer micrometre
axis plans convert once; source polygon coordinates use explicit model DBU.
Unordered material/inventory keys are sorted; physical and evidence dependency
orders are preserved. Block IDs must already be positive safe integers in numeric
ascending order. Zero-power dies, empty spots and empty refinement are preserved.

Geometry supports simple four-corner axis-aligned rectangular rings, unions and
explicit rectangular openings, with checked signed integer area arithmetic.
Coordinates are restricted to ±2147483647; rectangle arrangement axes and supplied
axis plans are each limited to 4096 coordinates. Larger or general polygon inputs
are rejected explicitly, without homogenization. All material boundaries must be
on the supplied axes. Copper replaces background only where covered; openings
retain background, with zero copper there. Overlapping explicit block/die regions
or their overlap with copper replacement is rejected. Coverage records retain DBU
rectangles, integer union area and SI volume. These are evidence of geometry,
not approval of arbitrary copper-to-material equivalence.

Original `material_blocks` remain separate from final provenance partitions.
Partitions use audit-data §5.2 maximal x-runs, adjacent-y merging by source and
x-span, and `(k0,j0,i0,k1,j1,i1)` ordering. Sources are background 0, original
positive block ID, or die −1 with die identity. Matching materials do not erase
original block/die provenance. These records are not a solver mesh.

`serialize_v1` persists the projection in a leaf-local versioned binary envelope:
length-prefixed UTF-8 bytes, little-endian 64-bit integers and exact binary64 bits,
with a raw-payload SHA-256 checksum. The reader rejects unknown versions,
truncation, invalid lengths/types, nonfinite values, checksum errors and trailing
bytes. It does not execute screening or treat a checksum as a signature. File
references are for persistence and independent inspection; in-process calls use
vectors, with no JSON array exchange. Persistence currently uses a projection
snapshot; no product-scale memory claim is made.

Configure with `cmake -S geometry/ecad/screen_layers -B build/c1218-import-ecad
-DCHIPCAE_BUILD_TESTS=ON`, build with `cmake --build build/c1218-import-ecad -j2`,
and run `ctest --test-dir build/c1218-import-ecad --output-on-failure
--no-tests=error -R '^screen_import_ecad$'`.

A parent can supply `chipcae::geometry_ecad`; otherwise
`CHIPCAE_SCREEN_REPOSITORY` defaults to the inferred root. Only existing core,
geometry and ECAD directories are configured using their dependency discovery.
A parent may provide the ECAD target from an installed package explicitly; the leaf
does not discover installed packages automatically. SHA-256 reuses the repository
streaming implementation. Missing required source dependencies fail configuration. Existing geometry uses
PROJECT_SOURCE_DIR for schema includes; the dependency function binds it to the
selected repository without changing the parent scope. The parent owns top-level
test discovery. Exactly one aggregate is registered, `screen_import_ecad`, with
TIMEOUT 120 and labels `screen;geometry;tierA;numerical`.

All fixtures are synthetic. `python3 fixtures/generate.py` regenerates the case
inventory; the seven M2 expected rows are handwritten independently of production
projection code. Metrics include every case, failures, wall time, process lifetime
high-water RSS (Linux KiB ×1024) and exchange bytes. Small synthetic inputs do not
establish the 1M-cell whole-process resource gate.

Numerical status remains UNVERIFIED and eligible remains false. Checklist items
from both method-specific review inventories retain source references and known
CONFLICT states. No approved real-data evidence, checker-lock authorization or
dual signatures are claimed. Known violations reject and retain the reason.
The import/material owner must supply trustworthy order, sources and openings;
EcadModel alone cannot reconstruct these. General copper equivalence, raw versus
reviewed layer constraints, numerical thresholds and conflicts require Zhiwei's
ruling with checker-lock and method-code sources. Product/desktop integration and
screen_sources approval are outside this leaf. No solver capability is exposed.

Implementation and verification history, including deviations and retained failure
costs, is in `VERIFICATION.md`.
