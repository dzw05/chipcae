# ECAD screen layer acceptance, test-first

This leaf contains synthetic acceptance tests and a provisional internal v1 test
seam. `src/adapter.cpp` contains only deliberately failing linkage stubs. It does
not implement adaptation or authorize screening. No existing public interface is
extended. The aggregate is `screen_import_ecad` (120 seconds; screen, geometry,
tierA, numerical); the manifest requires every individual case to execute.

Configure with `cmake -S geometry/ecad/screen_layers -B build/c1218-import-ecad
-DCHIPCAE_BUILD_TESTS=ON`, build with `cmake --build build/c1218-import-ecad -j2`,
and run `ctest --test-dir build/c1218-import-ecad --output-on-failure
--no-tests=error -R '^screen_import_ecad$'`.

An integrating parent can supply `chipcae::geometry_ecad`. Otherwise
`CHIPCAE_SCREEN_REPOSITORY` defaults to the inferred repository root: only the
existing core, geometry and ECAD directories are configured, using their pinned
dependency discovery. A compatible installed chipcae package can provide the
target when that repository path is unavailable. Missing dependencies are fatal.
Existing geometry CMake uses PROJECT_SOURCE_DIR for schema includes; the leaf
binds that variable in the dependency function scope to the selected repository.
The parent owns enable_testing when integrating in a larger test tree.

All input and expected data are synthetic. Run `python3 fixtures/generate.py` to
regenerate the coverage inventory; the seven M2 rows are handwritten from the
frozen fault-matrix M2 example and audit-data section 5.2 ordering. Copper area
expectations use independent integer rectangle arithmetic. The fixture reference
hashes are SHA-256 over exact file bytes, including the final newline. These
hashes prove fixture integrity only. No engineering signatures are supplied.
Evidence record dependency lists retain input order. Null risks means a missing
field; an empty risk list is distinct. Null layout is tested only for a permitted
no-copper input with an explicit missing-layout risk.

The context binds case-sensitive names to physical ordering, source locations,
sealed input bytes and opening evidence unavailable in the current EcadModel.
The import/material owner must supply trustworthy records before product
integration. General polygon equivalence is not approved: tests require explicit
rejection of nonrectangular projections. Raw versus reviewed layer limits and
unsigned numerical thresholds remain decisions for Zhiwei under the brief's
freeze ruling. Real data, method-specific independent checklists and dual
signatures remain outstanding. Leaf callability does not prove desktop reachability.

Metrics are written to the build directory even on assertion failure, with case
scale, wall time, process high-water RSS and zero in-process exchange bytes.
These small synthetic measurements do not establish whole-product resource
compliance. Original material_blocks and final audit partitions have distinct
fields; partitions are provenance records, not a solver mesh.

Thickness fixtures use the reader's integer-micrometre multiplication by 1e-6
binary64 representation. Adjacent-value negatives are relative to that precise
encoding. Expected z values sum those already-metre values in physical order;
roundtrip checks compare bits. Auxiliary area/volume comparisons alone use the
brief's absolute-plus-relative tolerance, never thickness admission.
