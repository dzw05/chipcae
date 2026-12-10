# io

结果写出、结果清单和检查点。

目标格式是 HDF5 / VTKHDF。在关闭 HDF5 依赖时，清单和检查点使用轻量文本占位实现，保证内核在最小配置下也能写出结果索引。

新结果接口和兼容旧接口的区别见下文。

## File SHA-256

Include `chipcae/io/file_sha256.hpp` and use the header-only C++20 API with
`chipcae::io`; it requires no jobmgr linkage or additional dependencies:

```cpp
chipcae::io::FileSha256Error error;
auto result = chipcae::io::file_sha256(path, &error);
if (result) {
    // result->hex: 64 lowercase hexadecimal characters
    // result->bytes: number of bytes actually hashed
}
```

`file_sha256(const std::filesystem::path&, FileSha256Error* = nullptr)` returns
`std::optional<FileSha256>`. It reads through one heap-allocated
`kFileSha256Chunk` (1 MiB) buffer, with fixed-size incremental SHA-256 state.
The digest matches `mesh::sha256` on the same bytes, including empty input.
It uses POSIX `open` with `O_RDONLY | O_CLOEXEC`, retries interrupted opens and
reads, consumes positive short reads, and closes the descriptor once through RAII.

Open or read failures return `std::nullopt` without throwing filesystem
exceptions or returning a partial digest. When supplied, `error` receives
`FileSha256Error::open_failed` or `FileSha256Error::read_failed` on failure;
it is unchanged on success. The pointer can be omitted. Directories fail at
open or read depending on the platform. Ordinary C++ allocation failures may
propagate; the error enum describes file I/O failures only.

The digest and byte count cover bytes actually read until EOF. There is no
snapshot guarantee if another process changes the file concurrently. Hashing
leaves file content unchanged. Application adoption is a separate M3 change;
this API does not change result-file formats or the current pipeline callers.

## Event log scans

`EventLogReader::for_each(seq, next_offset, fn)` visits complete, validated
records in physical file order, including duplicate or decreasing sequence
numbers. Only records with `event.seq >= seq` reach the callback. The callback
borrows its `const Event&` until it returns; copy any data needed afterward.
`read_from` uses this traversal and copies the delivered events into its vector.

When supplied, `next_offset` is both an input cursor and an output cursor. Zero
starts at the beginning; a valid record boundary resumes at the following
record. Unknown boundaries are validated from the beginning; invalid offsets
(including offsets beyond EOF) fall back to zero. File shrinkage invalidates
cached boundaries. In `for_each`, every validated record advances the cursor
before callback delivery, including records filtered out by `seq`. Returning false stops
immediately at that delivered record's end without decoding another record.
Polling at EOF delivers no duplicates, and subsequent appends can be read from
that same cursor. Use increasing `seq` values when polling.

`read_from` publishes its output cursor only on successful return; an exception
leaves the caller's input cursor unchanged. Direct `for_each` calls retain their
progressive cursor updates if a later record or callback throws.

`last_kernel_exit()` scans once from zero and returns the last `KernelExit` in
physical order, or `std::nullopt` if there is none. It matches reverse-searching
`read_from(0)`, including when non-exit records follow the final exit. A missing
file or an empty file yields no events and no exit; a missing file resets an
output cursor to zero. Failure to open an existing file is an error.

All reader methods stop at the valid prefix before an incomplete, oversized,
or CRC-invalid record. Invalid magic and malformed decoded payloads remain hard
errors. Readers leave file bytes and directory entries unchanged, with no
truncation or salvage files. These APIs preserve the frozen CAELOG1 disk format,
CRC, and 64 MiB maximum record body.

The completion scan retains one reusable traversal event plus the last exit
payload, without an event vector or per-record cursor-cache growth. Its
additional storage is bounded by one record's decoding storage and the retained
exit payload, independent of the number of records. Decode/assignment may
create temporary objects; this is not a claim of one simultaneous C++ object.
The stream uses its standard implementation's buffering; no fixed 1 MiB buffer
is configured. `for_each` and `read_from` retain the existing boundary cache
(O(number of validated records)); `read_from` additionally retains its result
vector. Existing cache entries on a reused reader are not part of the
completion scan's additional storage.

The `evscan_completion_scan` test runs its memory and timing acceptance gates
only in the Release configuration. Correctness, cursor, single-pass, and public
API checks run in every configuration, including Debug and RelWithDebInfo.

The job-manager completion caller is migrated separately. That migration must
preserve its full-file-validity check: a returned exit alone does not certify
that the log has no invalid tail.

## O1 results contract

`chipcae::io::ResultsWriter` (`vtkhdf_results.hpp`) accepts rank-local arrays without
MFEM dependencies. Enable `CHIPCAE_ENABLE_HDF5`; MPI support uses `MPI_COMM_WORLD`
when initialized. All ranks call the constructor, `write_step`, and `finalize` in
the same order; provide identical summary metadata on all ranks. The partition
count is the communicator size and stays fixed across steps. Never share a run
directory between concurrent writers. Existing finalized runs are rejected.

Each `<run>/out/step-<n>.vtkhdf` is a PartitionedDataSetCollection with Version
`[2,8]`, fixed ASCII Type attributes, and four indexed blocks in order:
hex, cut, eb_surface, particles. Assembly contains soft links at
volume/hex, volume/cut, boundary/eb_surface, lagrangian/particles, including
empty blocks. The first two blocks are UnstructuredGrid; the last two are
PolyData. `eb_surface` contains embedded-boundary triangles for cut meshes;
`particles` remains empty.

The cut interface accepts polyhedra only: `connectivity` and `offsets` describe
cell point lists; `face_conn` and `face_off` describe outward face
loops; `poly_faces` and `poly_off` describe each cell's faces.
All offsets start at zero and terminate at their connectivity length. Each cell
owns its faces; negative/shared face IDs and mixed hex/polyhedron inputs are
rejected. Callers must supply simple planar outward loops with opposite paired
edges, and verify positive divergence volume against solver truth (the fixture
uses absolute tolerance 1e-12 for a unit cube). vtkCellSizeFilter alone is not a
geometry certificate.

Empty blocks retain typed empty fields, Points/U shape (0,3), and one zero
per rank in counts and offsets. For nonempty geometry-only cut blocks, the
optional T/U schema is omitted consistently on all ranks. Cut always includes
all four face arrays and three face counts; PolyData always includes Vertices, Lines, Polygons, Strips.

Constructor `layer_names` and `material_names` are invariant writer-level tables,
identical on all ranks, emitted as variable-length ASCII string arrays in each
block's FieldData (validated with VTK 9.7.2). For PDC files this reader requires
`UpdateInformation()` followed by explicitly enabling `layer_names` and
`material_names` in `GetFieldDataArraySelection()` before `Update()`. Also call
`SetUseCache(False)`: the 9.7.2 field-array cache otherwise attaches names only
to the first block. This deprecated reader switch is a tested workaround; the
on-disk arrays remain present on every block. As in mesh PR #37, table entry
`id-1` names one-based classification ID `id`. IDs are bounds checked when a
table is supplied; empty tables permit callers without name metadata. No names
are inferred from stackup JSON. The S1 driver explicitly supplies its trilayer
tables; other exporters should supply their own metadata.

`ResultsStep::cut` accepts rank-local points, connectivity/offsets, face_conn /
face_off and poly_faces / poly_off. All offsets start at zero and include the
terminal offset. Connectivity lists the unique points of each cell. Faces are
copied per cell, with outward winding and nonnegative face IDs. Types are 42;
all face arrays and the three face counts are int64. Empty partitions retain
all datasets, including offsets `[0]` and zero-length CellData.
Cut metadata layer_id/material_id/cell_kind is int32, elem_gid is int64 and
volume is float64. T and U are optional on cut, with the same names and types
as hex and a matching schema across nonempty ranks. Invalid lengths fail
collectively before writing. A geometry-only cut block omits both point fields.

The caller partitions the preparation mesh and builds rank-local point IDs.
`CutOptions::export_polyhedra` enables host `CutPolyhedra`; the solver evaluates
fields using each point's `point_parent_elem` and interleaved reference
`point_xi`. The mutable kernel overload remaps parent local IDs after removal.
Layer IDs are one-based first-occurrence order of layer names in the source
attribute table; material IDs come directly from the parent attribute record.
Retained voids have no clipped solid and do not export an empty polyhedron.
`ResultsStep::cut_as_hex` writes the caller-supplied parent hexes, retaining
cell_kind=1, and leaves cut empty. Otherwise all kind-1 parent cells are removed
from hex. Hex points are retained to preserve supplied field indexing.

This extends PR #35's writer; S2 must use `io::ResultsWriter`. The separate
`mesh/background/vtkhdf_writer.*` API remains a mesh preview writer.

`CutPolyhedra` host interface (no device-view changes):

| Fields | Type / layout |
|---|---|
| points, point_xi | Real, interleaved xyz |
| point_parent_elem | Local, source parent local element per point |
| face_conn, face_off | Index, local point rings and CSR offsets |
| poly_faces, poly_off | Index, local face IDs and CSR offsets |
| parent_elem_gid | Index, parent global identity per cell |
| body, layer_id, material_id, cell_kind | Local (int32), per cell |
| volume, volfrac_ref | Real, signed-divergence volume and existing sub_volfrac |

Vertex canonicalization is local to each cell, using Euclidean distance with
physical snap `max(snap_phi, 32*epsilon*max(cell dimensions))`. Faces smaller
than snap squared are discarded; fewer than four faces or nonpositive signed
volume is not exported. Existing quadrature and sub_volfrac remain unchanged.
Point IDs never refer to the background node array. Faces are never shared.

Coordinates, T and U are float64 SI arrays. U has three interleaved components;
the solver supplies the exact eight Q2 vertex values (edge/face/interior DOFs
are omitted). T is scalar Kelvin. Cell layer_id/material_id/cell_kind are int32;
optional elem_gid is int64 (dense Morton column index times global nz plus k).
Connectivity is int64 and rank-local, VTK_HEXAHEDRON order. Counts contain one
entry per rank; concatenated Offsets restart at zero for every partition,
including empty partitions. Point/field lengths and IDs are checked collectively.

Parallel HDF5 uses MPI-IO and collective dataset writes; empty rank selections
use H5Sselect_none. With serial HDF5, MPI_Gatherv collects each array on rank 0,
which writes the same partition layout. This fallback costs rank 0 memory
proportional to global output size; MPI byte counts are bounded by INT_MAX.

`finalize()` writes `manifest.json.tmp` in the run directory, closes it, then
renames it to `manifest.json`. Existing readers see a complete old or new
manifest. Steps are published only after their HDF5 temporary files close and
rename successfully. The manifest uses `chipcae.results/1.0`, units SI, relative
step paths, field descriptors, four blocks, stackup.json, and summary entries.
The input chipcae.stack 0.2 JSON is copied verbatim as stackup.json; the caller
must validate it against schema/stack-0.2.schema.json. The legacy ResultManifest
and ResultWriter APIs remain available unchanged.
Step VTKHDF files omit HDF5 object timestamps and are byte-identical for identical input.

The `chipcae.results/1.0` step compatibility subset consumed by the crash-atomicity
test is a JSON object with that exact `schema_version` string and a `steps` array.
Each step has a nonnegative integer `n`, a finite numeric `time` in seconds, and
a nonempty run-relative `file` string referring to a fully published step.
JSON whitespace, object member order, equivalent string escapes, and additional
members (including nested values) are compatible changes; there is no serialized
step-entry byte limit. Incompatible changes to these keys or types require an
explicit schema-version and consumer update. The shared manifest schema remains
[`schema/manifest-1.schema.json`](../schema/manifest-1.schema.json); this subset
also covers the writer's `time` field. The crash test's nonempty array, four-step
count/range, increasing order, formula times, and `out/step-N.vtkhdf` names are
expectations for its particular fixture, not general manifest-format limits.

Every published step requires solver summaries warpage_pv (m), T_max (K), and
U_mag_max (m). warpage_pv must come from the solver's full Q2 field with the
best-fit plane removed; it cannot be reconstructed faithfully from this vertex
output. sigma_vm is reserved in the manifest and absent from step data.

Specification: https://docs.vtk.org/en/latest/vtk_file_formats/vtkhdf_file_format/vtkhdf_specifications.html
The target reader baseline is VTK 9.7.2 with independent outward faces.
Manifest field descriptors include exact dtype strings; `partitions.per_step`
lists the communicator size for each step, with `solver_fixed_per_run=true`.
The `result_summary` readback tool requires a `partitions` object; absence fails
with exit code 14 (`INPUT_INVALID`), reporting `partitions: required object`.
An explicit null retains `partitions: expected object` with the same exit code.
It validates these fields and cross-checks the selected step's `per_step` value
against its VTKHDF partition array lengths.
When present, `CellData/copper_fraction` (cells,) and
`CellData/conductivity_diag` (cells,3) in hex, cut, and eb_surface must have the
specified shapes, float64 dtype, and finite values; validation failure exits 14,
and absent fields are skipped.
The keys remain schema_version, steps[].n, fields[].location/components and
U_mag_max; aliases are not emitted. After `set_mesh` is called, `finalize` emits
`mesh` with exactly five JSON integer keys (`nx0`, `ny0`, `L`, `padded_cells`,
`nz`) and the string `mesh_sha256`. Without a call to `set_mesh`, `mesh` is
omitted.

`add_summary` accepts an optional method string. S1 warpage_pv uses exactly:
`top surface (z=max) Q2 nodes; least-squares plane w=a+bx+cy removed; PV=max-min residual`.

`CHIPCAE_RESULTS_FAULT_INJECTION` defaults OFF. Only builds with both this
option and `CHIPCAE_BUILD_TESTS=ON` compile the CHIPCAE_RESULTS_FAIL and
CHIPCAE_RESULTS_FAIL_RANK reads and fault behavior. Production builds ignore
both variables. CI explicitly enables the option for results fault tests;
ordinary test builds keep it off and check that variables have no effect.

### Generate S1 (binary output stays outside git)

```bash
source /workspace/prototypes/p1-mfem-thinlayer/env.sh
cmake -S . -B /workspace/build-o1 -DCHIPCAE_ENABLE_HDF5=ON \
  -DCHIPCAE_ENABLE_MPI=ON -DHDF5_ROOT=/workspace/hdf5-mpi
cmake --build /workspace/build-o1 -j4
NP=2 S1_RUN=/workspace/samples/s1b O1_BUILD=/workspace/build-o1 tools/samples/make_s1.sh
# Optional: NP=2 S1_RUN=/workspace/samples/s1b-np2 tools/samples/make_s1.sh
```

The script copies P1 source into a disposable directory, applies the committed
p1-export.patch there, builds CPU MFEM, and solves the uncut trilayer at p=2,
n=8, nz=1 per layer, dT=-100 K. It exports exact vertex DOFs and the original
Q2 best-fit-plane top-surface PV. The S1 reference temperature is 293.15 K,
so output T=193.15 K. U_mag_max is the maximum norm over Q2 element nodes.
The patch exports stackup.json from the same solver layer definitions, using
chipcae.stack 0.2; s1.stack.json is the equivalent checked-in test fixture. Output defaults to /workspace/samples/s1b/;
the script refuses to overwrite an existing path. For root OpenMPI execution
set OMPI_ALLOW_RUN_AS_ROOT=1 and OMPI_ALLOW_RUN_AS_ROOT_CONFIRM=1 as required
by the local MPI installation.

CTest runs independent h5py structure/dtype/empty-partition/manifest checks,
and vtkHDFReader checks when Python vtk is installed (`pip install h5py vtk`).
Missing optional Python packages are reported as skipped readback checks.
