# Native preparation library

This leaf builds independently or through `add_subdirectory`. Set
`CHIPCAE_NATIVE_ROOT` to a main source checkout containing struct_thermal and
jsoncons; provide `Kokkos_DIR`. SHA-256 uses the repository implementation in
`chipcae/io/file_sha256.hpp` through `chipcae::io`. Existing `chipcae::io` and
`chipcae::struct_thermal` targets are reused. Missing dependencies are fatal.

`native.hpp` exposes the versioned library API. `capabilities()` reports only
cc_struct_tpfa/1, with no signed lock and dispatchable=false. `execute(attempt)`
fails closed. `execute_preparation(attempt, options)` is explicitly a preparation
API, not ledger-authorized dispatch or publication. The caller owns the attempt
directory and must durably create it and synchronize its parent before invoking
this library. Do not rename, modify or replace an attempt while it is running.

Preparation opens `input.native` relative to the open attempt directory with
O_NOFOLLOW, checks the opened descriptor is a regular file, and reads a private
snapshot bounded by the product Reader's 512 MiB budget. It checks SHA-256 against
the caller-supplied binding's existing native_input_sha256 before parsing. The product Reader parses
that snapshot once into Frame/Problem; the adapter keeps those same objects alive
through solve. No external input path is reopened after validation. It produces `artifacts/field.native` and per-die
`artifacts/dies.csv`, followed by an ineligible preparation receipt, or failure.
The adapter includes main's product translation unit with its CLI symbol renamed;
no solver code is copied. It serializes product stdout capture. Future upstream
library extraction can replace this adapter without changing the leaf API.

The binding JSON is supplied by the preparation caller. This does **not** verify
ledger request/intent, command_hash or preview authorization. The raw-byte digest
comparison assumes the caller supplies a trusted binding; it is not authentication. Identity fields follow
N0 3.3; process identity and PID are supplied locally. The synchronization receipt
hashes the exact installed start bytes. Temporary files and partial evidence are
retained on failure. Duplicate claims and existing destinations are never reused.
The failure call state remains conservatively CALL_UNKNOWN, even if start evidence
exists: the ledger must independently inspect both originals to establish CALLED.

位置待裁：需改 struct_thermal 内部钩子，白名单外。契约 §3.3 要求写在原生求解函数内部；
本轮在 native/ 完成快照摘要核对和 Reader 解析之后、调用对象式 product run() 之前
写双证。本预备件不计正式开始证据验收通过。

Pending interfaces (no placeholder production success): ledger #566 request/intent
reader, preview_snapshot validation and command_hash recomputation; import-pipeline
and trace-solver versioned input adapters; external dual-signature checker lock
validation; internal solver start hook. All require later integration/ruling.

The aggregate `screen_solve_native` generates a deterministic three-cell case and
checks independently derived peaks (304.75 K and 300.25 K), single-call receipt,
duplicate rejection, destination preservation and fail-closed synchronization
faults. These are synthetic functional checks, not engineering certification.

`screen_native_snapshot_binding` also checks same-length in-place edits and path
replacement at the start persistence checkpoint: both CSV and field bytes must
match the unmodified solve. Hash mismatches, symlinks, directories and oversized
inputs must reject before either start record. Test invocations use child processes
because the product owns a per-call Kokkos lifetime.
