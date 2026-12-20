# Copper gap temperature-drop experiment

This standalone Linux C++20 experiment compares four material extractions on
the same 63 temperature cells. It uses only the [synthetic fixtures](fixtures/README.md).
The mapping and thermal implementations come from separate read-only Git
checkouts. Neither is assumed to be in the main tree.

## Reproduce

Use CMake 3.22 or newer, Git, Python 3.9 or newer, a CPU build of Kokkos 4.3+
and jsoncons. The original run used GNU 14.2, Kokkos 4.7.1 Serial and jsoncons
1.4.0. Set `CMAKE_PREFIX_PATH` to the installed package prefixes. Clipper2
2.0.1 can be installed, supplied as an unpacked archive through
`FETCHCONTENT_SOURCE_DIR_CLIPPER2`, or fetched with the repository's pinned
SHA-256. Use a single-configuration generator. Linux procfs supplies isolated
worker peak memory.

From the repository root, set the following variables to the **roots** of clean
checkouts at the listed commits. These variables also work as CMake cache
entries. The driver checks the dependency SHAs and status at configure, build
and run time, including untracked files. It records the comparison checkout
and both dependency revisions in each manifest.

| Environment or cache variable | Commit |
| --- | --- |
| `GAP_MAPPING_ROOT` | `c4106a7334a699731cd207173f4f6b98857a6e27` |
| `GAP_SOLVER_ROOT` | `32c09f2b7d41744d7aa95f3cb7c1c9607604b196` |

For example, given local repositories `MAPPING_REPO` and `SOLVER_REPO` containing
the pins, create separate detached copies in a new build directory.

```bash
build=build/c1220-mesh-gap-drop-compare
export GAP_MAPPING_ROOT="$PWD/$build/pinned-mapping"
export GAP_SOLVER_ROOT="$PWD/$build/pinned-solver"
git clone --no-checkout "$MAPPING_REPO" "$GAP_MAPPING_ROOT"
git -C "$GAP_MAPPING_ROOT" checkout --detach c4106a7334a699731cd207173f4f6b98857a6e27
git clone --no-checkout "$SOLVER_REPO" "$GAP_SOLVER_ROOT"
git -C "$GAP_SOLVER_ROOT" checkout --detach 32c09f2b7d41744d7aa95f3cb7c1c9607604b196

cmake -S mesh/trace_gap_compare -B build/c1220-mesh-gap-drop-compare -DCHIPCAE_BUILD_TESTS=ON
cmake --build build/c1220-mesh-gap-drop-compare -j2
ctest --test-dir build/c1220-mesh-gap-drop-compare --output-on-failure --no-tests=error -R '^trace_gap_drop_compare$'
```

The standalone build defaults to Release with warnings as errors. The aggregate
has labels `mesh;numerical` and a 600 second timeout. It runs the generator twice,
checks byte equality and geometry, exercises the ranking function and validates
fresh results. Checked reports are copied to `$build/evidence/`. To generate
tables independently of the acceptance checks, use the same build.

```bash
python3 mesh/trace_gap_compare/fixtures/generate.py "$build/fixtures"
"$build/trace_gap_compare" --fixtures "$build/fixtures" --output "$build/reports"
```

## What is solved

* **v1_diag3** calls `map_traces` once on the coarse grid with the original fixture
  bytes, then uses the structured solver's mapping adapter. The comparison
  retains material order, direction flags, signatures and interface through bits.
* **fraction** integrates rectangular or clipped diagonal copper area in each
  extraction cell. The layer interface fits the extraction grid. Each fine
  cell lies wholly in one coarse cell, so its intersection volume is its full
  volume. The transferred fraction f gives isotropic k = f kCu + (1 − f) kBase.
* **network** uses that same arithmetic mixture within each fine segment. Each
  transverse channel has series resistance Σ ℓ/(k A). Parallel conductances sum
  to G, giving k = G L/A for each coarse direction.
* **local_field** solves each coarse cell on its extraction grid in all three
  directions with the same fine mixtures. The equivalent k is L/(R A) using
  the specimen resistance below. The separate `wide` run extends each window
  by one coarse cell at each terminal where possible and assigns the whole
  window's equivalent k to the center cell. The windows are fixed across revisions.
  Neither calculation replaces the global section temperatures.
* **reference** assigns pure phases directly by cell center, fitting slit faces
  on every grid. At a shared diagonal the lower polygon owns exact ties.
  `staircase_error_dbu3` sums the symmetric-difference volume between the
  staircase and the analytic polygons. It counts both excess and missing copper.

All global and local solves call the pinned `cc_struct_tpfa/1` implementation
with its default stencil, cell and iteration limits. Axis permutation exchanges
the drive axis and solver z, including tensor components, material indices and
direction flags. Storage is z-fastest, `(i*ny+j)*nz+k`, in each coordinate system.
The Python launcher runs each measurement in a fresh CPU process. Geometry,
materials, temperatures and face data stay in memory within the C++ worker.
Only scalar measurement and ordering records cross process boundaries.

## Reading the evidence

* `comparison.csv` and `performance.csv` have unique, sorted
  (fixture, revision, method, resolution) keys. Section means are area-weighted
  using cell centers or the solver's recovered common face. `drop_K` is high
  minus low, and retention divides by the same revision's finest drop.
* Q is the positive outward cold-end flow. The hot-end outward flow is negative.
  Specimen resistance is (mean hot surface temperature − 300 K)/Q. Total resistance
  uses (301 K − 300 K)/Q and includes the film. Branch flow is cold-end flow
  through the fixed strip. Transverse flow is positive out of the strip across
  its y walls. The absolute column sums face magnitudes before cancellation.
* The signed global imbalance is the sum of outward boundary flows, and the
  normalized imbalance is its magnitude divided by Q. The true relative residual
  must be ≤ 3e−10, the maximum cell imbalance and face mismatch each < 1e−8 W,
  and the absolute global imbalance < 1e−9 W.
* Path diagnostics compare a straight metal channel with the exact geometry.
  v1 uses its through bits, including only interface-straddling cells for z
  contact. The direct reference uses phase labels. Fraction averaging checks
  positive copper weight along a coarse line. Network and local field use
  positive weight along an extraction line. A mixed cell records lost copper
  even when the grid misses the pure dielectric break. These diagnostics do
  not classify a finite dielectric heat flow as a copper contact.
* `performance.csv` times material extraction through global measurement with
  a steady clock. It excludes process startup, fixture parsing and serialization.
  RSS and virtual peaks are the worker's Linux VmHWM and VmPeak in KiB.
  Extraction count is zero for v1 and the reference, whose actual solve sizes
  appear in `comparison.csv`. Timings and memory are observations of single runs.
* `reference_convergence.csv` gives both successive differences for each
  revision and metric. `rankings.csv` covers the four primary methods and
  `window_rankings.csv` covers the separate sensitivity experiment. Deltas
  are after minus before. Absolute deltas ≤ 1e−10 in the metric's units are
  arithmetic ties. Missing levels or a nonzero sum of the two absolute final
  refinement differences covering the revision delta make reference order
  unresolved. A reversal requires two strict orders.
* `manifest.json` records inputs, compiler, dependency versions and methods.
  `result.md` interprets the measured tables. Diagonal two-terminal equivalents
  cannot preserve arbitrary multiport flow. All engineering conclusions remain
  **UNVERIFIED** because no engineering tolerance or minimum meaningful change
  was supplied. A resolvable order alone does not establish mesh independence.

For copper volume, tests use absolute and relative arithmetic tolerances of
1e−10 against independent polygon volumes. The intact control uses the parallel
path resistance R = L/[kCu ACu + kBase (A − ACu)]. The fixed numerical allowance
is R × (2 nx √(3 nx) × 3e−10 + kCu/(L h)), with nx = 140 on the finest grid.
It accounts for the end half cells, residual accumulation and finite film.
The permitted difference from the finest reference adds its absolute last
refinement change to this allowance. These checks do not set an engineering
accuracy threshold for the gapped specimens.
