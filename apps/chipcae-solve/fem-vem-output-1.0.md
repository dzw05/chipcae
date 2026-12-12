# FEM/VEM product output contract 1.0

Status: frozen. Identifier: `chipcae.solve.fem_vem-output/1.0`.
Owner: `chipcae-solve` (`src/fvm_pipeline.cpp` and `src/product_pipeline.hpp`),
using `io::ResultsWriter` and `io::EventLogWriter` for serialization.

This contract freezes the subset below for successful, steady `fem_vem.solid`
CLI runs with HDF5 output and displacement U enabled. It covers both serial
and MPI runs. The producer declares this identifier in the `output_contract`
member of its `VEM_LINEAR` LogLine. That declaration covers the manifest,
event payload and vertex datasets together. Consumers must require the exact
identifier before interpreting this subset; missing or unknown identifiers
are unsupported, rather than permission to infer a compatible layout.

The identifier is independent of the manifest schema and VTK format versions.
Changes to paths, required fields, types, units, method strings or meanings
below require a new contract identifier and a corresponding producer/consumer
update. Additional manifest members, summary names and JSON diagnostic members
are allowed; consumers ignore those they do not use. JSON member order and
whitespace are unspecified. The regression consumer is
[`test_bimetal_fem_vem.py`](../../tests/integration/bimetal_fem_vem/test_bimetal_fem_vem.py).

## Manifest subset

After successful CLI completion, `<out>/manifest.json` is a complete JSON
object with `schema_version="chipcae.results/1.0"` and `units="SI"`.
The `mesh` object contains integer `nx0`, `ny0` (background x/y cell counts)
and `nz` (total z cell count across layers). These counts describe the generated
mesh, rather than an echo of input minimum layer counts.

`summary` is an array keyed uniquely by `(name, step)`. Exactly one
`warpage_pv` entry is published, at integer `step=0`, with finite nonnegative
numeric `value`, `unit="m"`, and this exact `method`, substituting the requested
VEM order (integer 1 or 2) for `<k>`:

```text
Hex27 Q2 + prism VEM k=<k> top point DOFs; least-squares plane removal
```

Its value is the peak-to-valley residual of U_z on the top point DOFs after
removing an equal-weight least-squares plane. Q2 interior/edge/face nodes
participate in that calculation; vertex output alone cannot reproduce it.
Missing required entries or duplicate keys are contract violations. Array
order has no meaning; consumers select summaries by key, without merging.

## Linear diagnostic subset

`<out>/events.bin` uses the frozen
[CAELOG1 v1 framing and LogLine layout](../../protocol/README.md#event-log-v1-二进制线格式).
Decode validated records, including length and CRC checks, before selecting
LogLine messages. Searching arbitrary binary bytes is not a decoding API.
For each successful run exactly one rank-0 LogLine has `level=1`, `rank=0`,
`code=""`, `error_code=0`, and a message beginning with `VEM_LINEAR ` followed
by one complete JSON object. Its required members are:

| Member | Type and meaning |
|---|---|
| `output_contract` | String, exactly `chipcae.solve.fem_vem-output/1.0`; identifies this entire output subset |
| `order` | Integer, requested VEM order (1 or 2) |
| `pc_requested` | String, requested preconditioner name |
| `pc_used` | String, actually used preconditioner name, using the same naming scheme |
| `reason` | Integer PETSc KSP convergence reason; positive after a successful nonzero-RHS solve; zero when zero RHS bypasses KSP |
| `rhs_norm` | Finite nonnegative number, Euclidean norm of the reduced mechanical right-hand side |
| `residual_norm` | Finite nonnegative number, explicitly recomputed Euclidean norm of the reduced mechanical residual |

The names `boomeramg` and `gamg` identify those preconditioners without
translation to PETSc's low-level PC type. Successful nonzero-RHS solves preserve
the requested name in `pc_used`; fallback must not be concealed. A zero RHS
bypasses KSP and reports `pc_used="none"`. Residuals use
the same reduced system, so their ratio is the true relative residual for
nonzero RHS. A zero load may have zero norms; positivity and a particular
ratio threshold are acceptance conditions imposed by the loaded bimetal test.
Duplicate diagnostic messages or missing required members are violations.
Unrelated event kinds and LogLines retain their physical order and are ignored
for this selection; this contract adds no event kind or wire-format change.

## Vertex displacement subset

The steady step is `<out>/out/step-0.vtkhdf`. `/VTKHDF` has `Version=[2,8]`.
For the uncut hexahedral mesh used by the regression, the datasets
`/VTKHDF/hex/Points` and `/VTKHDF/hex/PointData/U` are float64 arrays of matching
shape `(N,3)` with `N>0`. Points are physical x/y/z coordinates in metres;
the matching U row is displacement U_x/U_y/U_z at that vertex, also in metres.
Both arrays contain finite values. The Q2 field is evaluated at the output
vertices; higher-order DOFs are omitted.

Rows concatenate rank-local partitions in rank order with corresponding
point/field indexing. A coordinate may occur more than once, including at
partition boundaries. There is no unique-coordinate or global row-order
guarantee. Consumers checking constraints must inspect every matching row;
coordinate deduplication is appropriate only for counting anchor locations.
This subset does not promise a layout for cut/prism blocks. The general
[O1 writer documentation](../../io/README.md#o1-results-contract) describes
other blocks. The result reader's lack of schema migration remains unchanged;
future writer layouts must preserve this subset to declare this identifier.
