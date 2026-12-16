# Mesh preview (P0-1)

预览子进程。用于在不阻塞桌面界面主进程的前提下生成网格或结果的轻量预览。

Build with `CHIPCAE_ENABLE_JSONCONS=ON` and `CHIPCAE_ENABLE_HDF5=ON`.
Without either dependency the executable remains available and reports
`NOT_IMPLEMENTED` (exit 2). The schema path is bound to this source tree at
configure time; this entry point does not yet provide an installed schema layout.

The Python preview acceptance tests require NumPy and h5py in the interpreter
selected by CMake (`Python3_EXECUTABLE`).

```
chipcae-preview input.stack.json --nx 2 --ny 2 --levels 0 -o output.vtkhdf
```

`-o` accepts a stem or a filename ending in `.vtkhdf`. `--nx` and `--ny`
must appear together and be positive integers. `--levels` accepts a nonnegative
integer; 0 retains automatic hierarchy selection. Defaults come from `GridOptions`:
`--max-ratio R` defaults to 2 (finite R >= 1), matching solve when `mesh.max_ratio`
is omitted. The K1 / FCBGA demo fixture requires explicit `--max-ratio 10` because
it has a 10:1 interface cell-height jump. Preview accepts ratio 1; solve requires
a ratio greater than 1.

`--cell-budget B` accepts an integer in [1, INT_MAX] and sets the grid cell budget
(default 50000). `--min-elems-per-layer M` accepts the same integer range and
applies `max(layer.n_elem_min, M)` to every layer. Omitting it preserves the stack's
layer counts. Preview and solve both default to ratio 2. Preview retains the stack
layer counts, while solve defaults to a layer minimum of 2.
To reproduce a solve mesh, supply its case values explicitly. For a case that
omits all three controls, use the solve defaults:

```sh
chipcae-preview input.stack.json --nx 4 --ny 2 --levels 1 \
  --max-ratio 2 --min-elems-per-layer 2 --cell-budget 50000 -o output.vtkhdf
```

Replace these defaults with any values set in the case's mesh object, and use
matching stack and integer grid settings as well. Budget rejection uses the
existing mesh error mapping; rejected runs exit 14 with a `cell_budget: `
message and produce neither grid nor EB output.

`--coarse-eq-cap N` accepts an integer in [1, INT_MAX] (default 50000) and sets
the coarse-equation cap for automatic hierarchy selection (`--levels 0`).
With explicit nonzero levels it has no effect. If no eligible coarse level meets
the limit, rule 2 selects the largest eligible level and emits
`coarse equations exceed n_cap: L=.. C_L=.. N_L=.. n_cap=..` on stderr as a warning.
This limit is independent of `--cell-budget`, which limits dense grid cells.

Unknown options, duplicate options, malformed numbers, and extra input paths fail.
Every stdout line, including help, version, success, and errors, is a JSON object
with `stage`, numeric `progress` in [0,1], and string `message`. Diagnostics and
stack warnings go to stderr. Progress and success events come only from MPI rank 0;
errors may come from any rank. The success `message` is itself valid JSON with
`grid`, `max_ratio`, `L` (effective finest level, zero based), and `n0` (effective
coarse grid dimensions, `AxB`). The success object also reports the effective
`cell_budget` and `min_elems_per_layer` (the supplied integer, or JSON `null` when
omitted), both in `message` and as top-level keys. The keys `cell_budget`, then
`min_elems_per_layer`, immediately follow `mesh_sha256`. After `copper_area_m2`,
the final key `opening_area_m2` is appended only when the stack has a layer with
`copper.role = "opening"`, including zero-area openings. Without opening layers,
the output is unchanged. The top-level order is `stage`, `progress`, the same message
keys in order, then `message`. Mesh failures use the shared
solve error mapping: unsupported cuts
exit 13, invalid outline input exits 14. Other failures use `INTERNAL` (exit 1).

`copper_area_m2` contains only `role="metal"` layers, including those with
`orientation="vertical"`, and is `{}` when there are no metal copper layers.
Opening layers appear only in `opening_area_m2`, with the same area definitions;
their φ represents the opening area fraction. Each report uses the layer's exact
stack name in input layer order, with inner keys `polygons`,
then `raster`, both in m². Polygon area is the NonZero union of the entire
referenced polyset layer in its native database units. Raster area sums the stored
column fractions times column areas over the background grid, including padding,
before outline or region cuts. Copper outside that grid can therefore make the
two areas differ. Fraction layers use the same fraction times summed background
area for both values, making them bitwise identical. Copper with neither a
fraction nor polygons reports zero for both values.

`--polyset file` overrides the polygon data used for meshing. Stack loading still
validates all declared sidecars, including containment and digests. An explicit
polyset is also accepted for stacks without polygon copper (the builder uses only
referenced layers). Without the option, declared sidecars are loaded relative to
the input file and combined; they must share a database unit. Polygon copper
rasterization additionally requires the existing `CHIPCAE_ENABLE_ECAD` feature.

The existing writer always emits both the grid and an EB companion, including
an empty EB when there are no cuts. `--surface path` names the exact
EB filename: after the writer succeeds the CLI moves its companion to that path.
It never redirects the primary grid output. The destination directory must exist;
a move failure reports an error but may leave the successfully written grid and
default companion. This avoids changing the writer interface in P0-1.

Cell fields are `layer_id` and `material_id` (int32); the old names are removed.
`layer_id` is the stack layer order + 1. Stack 0.2 has no material table:
`material_id` follows tensor_grid's 1-based first-appearance order of material
names. The grid's `VTKHDF/FieldData/layer_names` and `material_names` string
arrays map index i to ID i+1, using the same attribute-table source as the cell IDs.
`cell_kind` remains 0 for regular, 1 for cut, and 2 for void cells.

By default, inline `outline.polygon` is clipped using the same convex half-space API
as solve, after building the full bounding grid. Clockwise rings and repeated
closing points are accepted. Non-convex or degenerate rings are rejected; vertices
must be finite and inside `outline.box`. Clipping failures emit an error event
before output is written. Holes are unsupported.

`--nonconvex-outline` enables simple non-convex outlines through the mesh/cut
general entry point, using convex decomposition and per-cell union. The option is
off by default to keep preview consistent with `chipcae-solve`; the default will
change together with solve's non-convex outline support. Self-intersecting outlines
still exit 13, and holes remain unsupported. Convex and empty outlines delegate to
the default cutter and retain identical output.

```sh
chipcae-preview input.stack.json --nx 8 --ny 8 --levels 1 --max-ratio 10 \
  --nonconvex-outline -o output.vtkhdf
```

The flag takes no value. Repeating it exits 1 with
`duplicate option: --nonconvex-outline`. A cut that leaves disconnected solid
pieces within one background cell remains unsupported (exit 13).

Regions with a `footprint.polygon` are clipped in the same pass as the outline:
`region_cut_planes` supplies the extra planes to the selected cutter. Errors use
the shared mapping: `CUT_UNSUPPORTED` and `outline.unsupported` exit 13;
other clipping errors, including `INPUT_INVALID`, exit 14.

The success event reports `cell_count`, `node_count`, `cut_cell_count`, and
`mesh_sha256` after clipping. Non-convex cutting removes cells with no retained
volume and their unused nodes. Each retained background cell is counted once,
even when it intersects several decomposition pieces. `cell_count` matches the
number of eight-node hexes in Connectivity, and `node_count` matches the number
of Points. `cut_cell_count` agrees with the number of `cell_kind=1` entries in
VTKHDF. `vol_frac` contains the retained volume fractions, relative to each
original background hex. Grids with no outline or region polygons have zero cut
cells. Use identical integer grid parameters and ratio settings to compare
preview and solve digests.

An external polyset layer named `outline` without an inline polygon is unsupported:
preview exits with `CUT_UNSUPPORTED` (13) and explains that an inline polygon is
required. It does not silently preview the bounding box in this case.
This rejection also applies with `--nonconvex-outline`.

`--events-file <path>` creates or truncates a dedicated event file. Only MPI rank 0
writes it; each complete line is byte-identical to the corresponding stdout line
and is flushed immediately. The file is closed before MPI finalization. Because
mpiexec can forward stderr fragments into stdout, tests and automation should read
this event file as their JSON event stream. The path must differ from the grid
and any explicit surface output path.

Once opened, the file also mirrors rank 0's argument-error events, including when
a missing numeric value precedes `--events-file`. If opening the file fails, only
rank 0 reports the failure, with one stderr diagnostic and one stdout error event.
All ranks exit with code 1 without meshing; a missing parent directory is not created.

`--kz-min N` checks a positive per-layer z cell floor without changing the stack.
It is independent of `--min-elems-per-layer M`, which explicitly raises input
counts before building. For example, to request and check four cells per layer:

```sh
chipcae-preview schema/examples/fcbga_demo.stack.json -o out/kz4 \
  --max-ratio 10 --min-elems-per-layer 4 --kz-min 4
```

When the option is present, success inserts `"kz_min":4` and
`"layer_kz":{"substrate":4,"bump_eq":4,"die_layer":4}` immediately after
`min_elems_per_layer` and before `copper_area_m2`. Layer names follow stack order;
counts come from the generated mesh before clipping, and their sum equals `nz`.
Rank 0 writes one complete stderr line before the `write` event, using the
post-clipping cell count, for example:

```text
layer_kz kz_min=4 nz=12 cell_count=300 substrate=4 bump_eq=4 die_layer=4
```

Explicit `--kz-min 1` requests this reporting without enforcing a new floor.
Omitting the option preserves the existing event keys, stdout and stderr.
Duplicate options, missing values, zero and negative values use the existing
parser errors. Giving only `--kz-min 4` for FCBGA exits 14 with
`layers/kz_min: KZ_BELOW_MIN layer=0 kz=2 min=4` and writes no grid.

For floors above 1, budget and padding errors retain their paths and append
` [kz_min=<m> nz=<sum> nx=<x> ny=<y> dense_cells=<product> cell_budget=<budget>]`.
The display arithmetic prints `overflow` if needed. Interface-ratio errors append
lower/upper layer names, the actual adjacent dz operands, ratio and max_ratio at
17-digit precision. Budget and layer errors exit 14; hierarchy padding errors
exit 4. A failed check never lowers kz or increases the budget.

For the measured 15-layer board at `--nx 56 --ny 44 --levels 0 --max-ratio 100`,
use `--min-elems-per-layer 4 --kz-min 4 --cell-budget 200000` for the minimum
configuration. Production kz8 uses `--min-elems-per-layer 8 --kz-min 4
--cell-budget 400000`; verification kz16 uses 16 and 800000 with the same floor.
The default budget remains 50000 and the default max_ratio remains 2. M3 must
pass the method's registered floor through `GridOptions::kz_min` for `fvm.solid`;
validation orchestration keeps levels fixed and scales each explicit budget.

`tests/unit/region_ls/real_board_kz_measure.py` measures the full preview process
(load, mesh, cut, write) from an external input and expected SHA-256. It preserves
commands, raw stdout/stderr, events and RSS files. Linux requires at least 4 GiB
MemAvailable and sums per-rank peak RSS for Open MPI. macOS requires
`CHIPCAE_MAC_RUNNER=1`, measures `peak memory footprint`, and skips MPI measurement.
The hard cap is 15360 MiB; SKIP (77) leaves measurement acceptance outstanding.

Measured on 2026-11-27 (实测), Release with JSONCONS/HDF5/MPI enabled, Linux
x86_64 host `grok-bot-vm-509543457`, using the board settings above:

| Requested kz | np | nz | cell_count | padded_cells | Wall s | Peak MiB |
|---|---|---|---|---|---|---|
| 4 | 1 | 60 | 184320 | 33840 | 2.204 | 137.008 |
| 8 | 1 | 120 | 368640 | 67680 | 2.882 | 262.137 |
| 16 | 1 | 240 | 737280 | 135360 | 4.396 | 478.289 |
| 4 | 2 | 60 | 184320 | 33840 | 2.246 | 274.160 (sum of rank peaks) |

All four passed the 15360 MiB gate. Initial MemAvailable was
4712876–5230544 kB; load1 was 5.02–5.58. The historical configuration without
`--kz-min` or input raising also passed: nz=15, cell_count=46080,
padded_cells=8460, 1.698 s, 56.434 MiB. Earlier attempts skipped while memory was
below 4 GiB; the table records later completed measurements after recovery.
These figures measure preview only; solve-stage memory still needs measurement.

With MPI and explicit `--kz-min`, the complete rank-0 diagnostic write includes
a leading newline so another rank's partially forwarded log cannot hide the
`layer_kz` line prefix. Serial reporting emits the diagnostic directly.

Remeasured on 2026-12-03 (实测) with the same board, build configuration and
host after resuming from baseline `d1ba2f4e5a279685fda972b298da5478a5312f7a`:

| Requested kz | np | nz | cell_count | padded_cells | Wall s | Peak MiB |
|---|---|---|---|---|---|---|
| 4 | 1 | 60 | 184320 | 33840 | 2.231 | 136.539 |
| 8 | 1 | 120 | 368640 | 67680 | 3.082 | 261.668 |
| 16 | 1 | 240 | 737280 | 135360 | 4.704 | 477.555 |
| 4 | 2 | 60 | 184320 | 33840 | 2.422 | 272.832 (sum of rank peaks) |

All four passed with `--kz-min 4` and budgets 200000/400000/800000/200000.
Initial MemAvailable was 6506788–8044644 kB; load1 was 15.095–15.452.
The historical configuration also passed: nz=15, cell_count=46080,
padded_cells=8460, 1.775 s, 56.121 MiB. Fresh isolated baseline captures preserved
every existing golden value, including the full default stderr literal.

A further resume on 2026-12-03 recaptured the isolated Release baseline at
`76159edf264e806520b86a692f42aa0fd5d707d0`. All four baseline/current stdout,
stderr and exit-code comparisons remained byte-identical, and every golden
assertion was retained. Fresh measurements (实测) on the same host/configuration:

| Requested kz | np | nz | cell_count | padded_cells | Wall s | Peak MiB |
|---|---|---|---|---|---|---|
| 4 | 1 | 60 | 184320 | 33840 | 2.195 | 136.914 |
| 8 | 1 | 120 | 368640 | 67680 | 2.907 | 261.988 |
| 16 | 1 | 240 | 737280 | 135360 | 4.306 | 477.988 |
| 4 | 2 | 60 | 184320 | 33840 | 2.312 | 272.895 (sum of rank peaks) |

All four passed. Initial MemAvailable was 8555724–9122108 kB, load1 was
4.685–4.919, and the maximum single-rank peak was 137.957 MiB. The historical
configuration retained nz=15, cell_count=46080 and padded_cells=8460:
1.721 s, 56.750 MiB, with initial MemAvailable=9012564 kB.

`--thickness-levels KZMIN` accepts an integer in [1, INT_MAX] and calls the mesh
library's three-level thickness sequence. First, `--min-elems-per-layer M`, if
given, raises each production count P to `max(n_elem_min, M)`. Each P must be even
and P/2 must meet KZMIN; this option neither changes `GridOptions::kz_min` nor
raises P to satisfy the check. It is mutually exclusive with `--kz-min` and
`--surface`, and requires a single MPI rank. Other grid, polygon, outline and
event options remain available. `--cell-budget B` is the production budget;
the library scales the three budgets to ceil(B/2), B and 2B without reducing
resolution on failure.

The sequence writes level 0 (P/2), level 2 (2P), then level 1 (P). Production
uses the normalized `-o` stem; auxiliaries use `<stem>-lv0` and `<stem>-lv2`.
Each writes `.vtkhdf` and `.eb.vtkhdf` companions. Output and event paths must
differ, including canonical aliases. Failure emits no success event, preserves
completed auxiliary files, and prevents production output if an auxiliary fails.
Without the option, output is unchanged. With it, the success event describes
production and appends only `thickness_levels`, then `cost_ratio`, after all
existing business keys in both the message object and top-level object (before
the top-level `message` key). An optional `opening_area_m2` keeps its position
immediately after `copper_area_m2`. `thickness_levels` contains three integer
arrays in level order 0, 1, 2, each in stack layer order. `cost_ratio` is a JSON
number: total library cell counts divided by production cells, before clipping;
the standard nonempty sequence writes `3.5`, and an all-void sequence writes `0`
following the library's zero-cell convention. GCI calculations and solve
orchestration are separate from this preview option.
