# Per-die thermal readout v1

This internal C++20 leaf implements the die and point fragments of I25
`n0-thermal-method/3.2`, audit-data §§2, 5.2 and 6. It consumes a supplied
field. There is no solver entry point or dispatch path. All measurements
here are synthetic. The numerical checks remain UNVERIFIED and screening
remains `eligible=false`.

## Build and link

From the repository root, with Kokkos 4.3 or newer, OpenSSL Crypto and
Python 3.9 or newer for tests installed, run

```sh
cmake -S solvers/struct_thermal/screen_perdie -B build/c1218-solve-perdie -DCHIPCAE_BUILD_TESTS=ON
cmake --build build/c1218-solve-perdie -j2
ctest --test-dir build/c1218-solve-perdie --output-on-failure --no-tests=error -R '^screen_solve_perdie$'
```

A parent project can enable testing, call `add_subdirectory` on this
directory and link `chipcae::screen_perdie_v1`. An existing `Kokkos::kokkos`
target is reused. Set `Kokkos_ROOT`, `OPENSSL_ROOT_DIR` or `CMAKE_PREFIX_PATH`
for nonstandard installations. Discovery also checks adjacent dependency
installs and compiler-specific sibling prefixes. Missing required packages
fail configuration. The executable owns a Kokkos scope guard. Applications
must initialize Kokkos before field operations and keep it alive through
the last call. The test uses two OpenMP threads on a host build. CUDA
compilation and device execution require separate evidence.

## Data boundary

Include `chipcae/solvers/struct_thermal/screen_perdie/perdie_v1.hpp`.
All declarations live in `chipcae::solvers::struct_thermal::screen_perdie::v1`.
Keep the header, adapters and linked library at the same version.

* `FieldViewV1` borrows immutable contiguous arrays and bindings for one
  synchronous call. `FieldV1` owns the same columns and provides `view()`.
  Axes, support boxes and centroids use metres. CV volume uses m³. Every
  CV supplies absolute K, an actual assembled power in W and a native
  region. Supply the current ambient in °C. Nominal input W and active
  spot rectangles in global µm are separate. The source owner checks
  source budgets and the source-to-CV projection. This leaf sums the
  supplied injection without adjusting it to match nominal input.
* Each region has a unique native ID and material side, a layer and
  material, bounds and an explicit membership list. Its optional die ID
  distinguishes background and material blocks. Every die has one region
  and one input record, including unpowered dies. The adapter must supply
  the original associations. Neither temperature nor source density
  determines ownership.
* Part rows increase strictly by `(elem_gid,subcell)`. CV rows are zero
  based. The inverse CSR has nonempty ascending rows of part indices.
  The structured path requires one axis cell per CV, subcell zero and
  `c=(j*nx+i)*nz+k`. The shared multipart fixture accepts same-region
  groups of complete lattice boxes tagged `fvm_hmm_face/1`. It exercises
  the support convention only. General cut meshes and HMM recovery remain
  outside this component.
* `normalize` adapts the array convention of the prototype at
  `32c09f2b7d41744d7aa95f3cb7c1c9607604b196`. Supply the problem axes,
  result rise and source_W, explicit geometry and identities in
  `p=(i*ny+j)*nz+k` order, layout `ijk`, temperature kind `rise` and
  reference_K. Missing reference yields `REFERENCE_MISSING`. Each rise
  receives its reference once. All CV columns and both support directions
  follow the permutation. Part keys remain unchanged.
* For callers with actual structured-solver arrays, include
  `structured_result_adapter.hpp` and call `normalize_structured_result`.
  Supply `Problem.x/y/z, ambient_K` and
  `Result.rise, reference_K, source_W` in the original solver order, plus
  the original per-CV native region and element identifiers, region
  descriptors (including material side and bounds), and nominal die inputs.
  The adapter derives support boxes, centers and volumes from the actual
  structured axes; orders support rows by explicit native element ID;
  and delegates the permutation, checks and temperature conversion to
  `normalize`. It rejects omitted/duplicate/unknown identities and does not
  infer ownership, source power, signatures or a published result. It makes
  a temporary geometry view before normalization: full product memory and
  performance remain unverified. This is only an in-process readout adapter;
  it never launches a solve, stores an engineering receipt or marks it valid.
* `validate` checks sizes, geometry, ownership, finite inputs and aggregate
  arithmetic. For consistency with rounded geometric quantities it encloses
  the volume and centroid calculations using adjacent binary64 bounds.
  These bounds carry rounding uncertainty through the arithmetic. They
  confer no engineering tolerance.

## Operations and ordering

`summarize_dies` writes a JSON object with `dies`, `probes` and `evidence`
to a caller-owned stream. Discard all output on failure. The caller owns
the output path, close, synchronization, publication and receipt binding.
Failures carry code, field and reason. On success the field digest uses
the little-endian binary64 absolute temperature of each part in row order,
including repeated CVs. The consumer still needs to compare the digest to
the actual persisted field.

Die rows sort by exact UTF-8 ID. Kokkos evaluates fixed blocks of 128 CVs
in tiles of at most 16,384 samples. The final reduction merges compensated
sums in CV order. A multipart CV contributes once. Mean temperature is
Σ(T·V)/ΣV. Celsius conversion subtracts 273.15 at output, and rise
subtracts ambient_C from Celsius. Stored historical Celsius and rise
values are read directly.

Candidates cover the whole die. Sort keys are descending absolute
temperature, die ID, xyz, side and support key. There is no tie epsilon.
All ties are written and the first gives the peak. A multipart centroid
in a gap falls back to the first part centroid with a recorded reason.
Outside an active spot union each remaining positive box contributes its
own volume and centroid and its owning CV temperature. Full coverage gives
a null peak with a reason. Empty spot sets reuse the whole-die result.

`OutputOptions` sets a positive run length and an existing caller-controlled
scratch directory. Sorted runs contain indices only. Pairwise merging
alternates two files with two readers and a single writer. At most 65,536
indices are sorted in memory per run. Scratch is cleaned on return. The
JSON numbers are locale independent and preserve finite binary64 values
on round trip.

Point keys order by result ID, die ID, frame, xyz in µm, material side and
versioned read method. A repeated request unions sorted distinct origins.
Closed support boxes retain every incident same-side part. The minimum
support key chooses the CV and multiple hits mark the position ambiguous.
The source result identifies the requested point. The supplied field is
the current target. A material-frame request requires an explicit versioned
correspondence. The request key stays unchanged. The point itself
reports the design location and current material side. Material-frame
history must retain that resolved location. A missing mapping, wrong
side or absent saved key gives a null point with `POINT_MISSING`. A missing
point leaves other readings available. Duplicate saved keys are invalid.
`query_points` emits live probes and their field evidence without a die
array. `lookup_saved_points` emits only saved or missing point records.
Requests and lookup records share the bounded index sort. The writer
streams origins and retains only the current reading and per-die counts.

`diagnose_supplied_snapshots` compares one die on two already supplied
fields. It retains the change at the previous peak and the change of the
whole-die peak separately. Only a uniquely located peak crossing a face
present in both grids confirms a position shift. Ties and unresolved
changes on refined axes have no position verdict. The unsigned temperature
diagnostic uses strict |Δpeak| > 0.1 K. Neither this comparison nor point
lookup launches another solve.

## Evidence still required

The test checks the supplied non-square permutation and synthetic vectors,
reads every million-cell candidate, and accounts for the child from launch
through output and exit. The 1,000,000,000 B ceiling applies to the full
production process. Formal evidence additionally needs mapping, solve,
recovery, attachments, synchronization, readback, GNU time and independent
process-tree measurements. No timing threshold is inferred here.

The 09:16 freeze signoff and 09:14 ruling of 2026-12-20 govern unsigned
checker entries. Field support, ties, candidate order, temperatures,
same-side correspondence, general peak movement and speed need adjudication
and independent verification under checker-lock §§4–5. Product integration
requires the reviewed merged upstream SHA and signatures. The current
component imports no in-flight headers and registers no executable
capability. Per-method double signatures on the same checker digest are
still required for dispatch and screen_sources acceptance.

The separate structured adapter test checks analytical non-square fields,
explicit nonmonotonic element IDs, old-point and peak changes, and serialized
readback values/hash. If a parent already provides the merged
`chipcae::struct_thermal` target, an additional test runs the real solver on
a miniature analytic steady conductor and passes its actual result arrays
through the adapter. These are local numerical/functional tests only and
do not change engineering acceptance.

### S1 artifact fragment projection

`tools/s1_projection.py::project_report(raw)` projects the numeric output of
`summarize_dies` into only the `dies` and `probes` fields of the #600
comparison reader. The result-local native region is an exact unsigned
integer rendered as ordinary decimal text. Each candidate uses result-local
`part:` plus 16 decimal digits of its first sorted support row, not its CV
index. IDs are parsed as integers, never via binary64; oversized support IDs
and duplicates within one die are rejected. Independent dies and probes may
refer to the same support row. A complete design-frame probe must carry its
original key, resolved matching position/side, temperature and origins.
Unavailable probes and material-correspondence probes are rejected rather
than inventing a reading or losing resolved-side evidence.

The original numeric report (including its risk and field evidence) must
remain intact. This projection creates no result metadata, file attachments,
hashes, acceptance evidence or publication envelope. It is not registered as
a production source and cannot establish a real engineering comparison.
Actual project geometry, region/side mapping and immutable result-source
evidence remain prerequisites. The registered S1 test reads real numeric
output from the existing analytical adapter and structured steady-solver
executables; integer boundary and malformed-input cases are schema fixtures.
