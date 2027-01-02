# Internal screen ledger

This leaf implements the B-side `screen/1` ledger for later A/D/CLI integration.
The I25@3.2 final signoff governs. Synthetic functional checks do not establish
engineering acceptance, independent method verification, or product integration.

`Ledger::handle(raw)` strictly parses a command and returns its screen/1 envelope.
`poll(events)` serializes evidence settlement, exit and publication with requests;
`observe()` returns a snapshot. One Store holds an exclusive persistent writer lock.
A second writer fails acquisition; callers must provide an exclusively controlled
root directory and must not mutate its files. Reads through the ledger share the
mutation mutex and use committed snapshots.

`Adapters` is a trusted internal integration boundary, never a wire-selected executor.
It supplies method authority, source delivery identity, the same-version validate
implementation, preview originals, deterministic planning, original-task alias lookup,
server/resource limits, clock, execution ownership, and independent read-only start,
exit and result verification. Missing authority disables dispatch. The integration
must authenticate per-method original locks and independent solver/verifier signatures
for the same digest before supplying capability records. An injected record alone is
not proof of engineering approval. The production default provides no such records;
executable capabilities remain empty, screen_sources_pass and eligible remain false.
The private test Factory and synthetic subprocess are compiled only with tests.

Request decisions compare semantic canonical commands before BUSY, persist the first
write decision, and do not queue rejections. Aliases resolve into original task/design
accounts. Attempts increase across versions; reservation uses client, server, method,
cumulative and resource ceilings with checked arithmetic. Formal version admission
revokes previous activity before fallible admission checks. Call state, execution
status, validity, queryability and screening eligibility remain separate.

Persistence consists of `writer.lock`, `transactions/<sequence>.json`, and `objects/`.
Transactions contain complete snapshots, a state digest and the previous record byte
digest. Dependencies are staged before one exclusive transaction visibility boundary.
Installation writes an exclusive temporary file completely, syncs it, checks close,
links without replacement, removes the temporary link and syncs the directory. Newly
created directories and their parents are synchronized. Uncertain installation or
commit blocks further live writes. Recovery validates the chain; it never launches,
allocates a replacement attempt, or discovers a result by scanning receipts.

Durable intent precedes execution handoff. Matching start and synchronization originals
are retained before once-only consumption; incomplete evidence freezes the original
reservation as CALL_UNKNOWN. NOT_CALLED requires exclusive pre-intent dispatch closure.
Cancellation commits a publication barrier before requesting termination once. Publication
requires settled charges, independently confirmed normal exit, complete tree cleanup,
released lock, receipt verification and sealed dependencies. Each receipt file must match
exactly one verifier copy by name, path, size and digest. Copies stream through the reused
SHA-256 implementation. Result binding, dependency/cost index and attempt mapping commit
together; reopening the index and reading by result ID precede the response. Corrupt
readback isolates the result. Assessments read saved results and never launch solves.

`Process` directly reuses PosixSpawner start/terminate/reap, records durable resource
claims, tracks observed descendant start identities on Linux/macOS, and retains uncertain
claims after owner death. Observation cannot prove containment across unobserved rapid
fork/reparenting. `tree_cleanup_verified()` therefore stays false; an integration must
provide independent complete tree/lock closure before releasing the resource or publishing.
The 900-second resource window starts on acquisition. Queue waiting is separate.

`History` reads native legacy manifest IDs without modifying source bytes. Missing
optional evidence carries field/source/reason provenance. New receipts never use legacy
fallback. Complete product old-chain compatibility remains a separate verification gate.

Build with CMake 3.28+, C++20, Python 3 and the same-tree dependencies:

```sh
cmake -S jobmgr/screen_ledger -B build/screen_ledger -DCHIPCAE_BUILD_TESTS=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/screen_ledger -j2
ctest --test-dir build/screen_ledger -N -R '^screen_coupling_ledger$'
ctest --test-dir build/screen_ledger -j2 -V --output-on-failure --no-tests=error -R '^screen_coupling_ledger$' --output-junit build/screen_ledger/result.xml
python3 -B jobmgr/screen_ledger/tests/supplemental.py --subject build/screen_ledger/screen_ledger_test_subject --primitives build/screen_ledger/screen_ledger_primitives --output build/screen_ledger/supplemental
```

Run through the site's build-slot shim; commit before building. Parent projects may use
add_subdirectory after enable_testing. Existing dependency targets are reused, otherwise
same-tree sources are referenced without copying. jsoncons may resolve through
CMAKE_PREFIX_PATH. Private spawner/streaming headers still require SCREEN_REPO_ROOT
(default: repository root); installed-only support has not been demonstrated. Missing
required dependencies fail configuration. Compiled targets enable warnings as errors.
There is exactly one CTest, screen_coupling_ledger, labels screen;M6;tierA. The frozen
209-case inventory gives TIMEOUT=209*(900+30)+60=194430 seconds. Supplemental probes
exercise streaming/exclusive installation, owner death, observed reparenting, assessments,
project isolation and receipt dependency mismatch; they do not replace the inventory.

Validation limitations: macOS Apple clang arm64, real SCREEN_SAMPLE, actual product
bindings, independent numerical verification and dual signatures, CUDA, full old-chain
compatibility, whole-chain paired performance and tree RSS/PSS remain unverified.
Harness time/bytes/native child RSS describe only the synthetic harness. Full-state
transactions have not demonstrated bounded scale across long production histories.
No engineering, throughput, or memory acceptance is claimed by a functional test pass.

### Explicit parent start permission (partial integration)

`Adapters::launch_start(material_fd, store_fd, start_fd)` borrows an explicit
SOCK_SEQPACKET socketpair endpoint for inheritance across exec. The child calls
`authorize_start(submission, store_fd, start_fd)`. Kernel SCM_CREDENTIALS and the
committed PID/starttime/boot ID bind the request to the launched process instance.
The parent commits `start_authorized` in its existing Store sequence before replying.
The client also checks the durable record, so a forged socket reply alone is insufficient.
A prior durable permission prevents replacement with BUSY, including after recovery.
Duplicate starts are rejected. No expiration is attached to permission.

The two-descriptor launcher and two-argument authorization remain legacy integrations;
new explicit-channel material cannot use that authorization overload. Legacy callers
have not been migrated to the durable start contract. Service contention is fail-closed:
requests arriving while the Ledger mutex is occupied are denied, including callbacks
that wait for a child before returning the PID. Destruction shuts down endpoints and
joins workers, releasing blocked reads. No timeout or independent ledger lock is used.

The 200-round supersede race and broken-control validation remain unimplemented;
this implementation must not be treated as completed atomicity acceptance.

### Authenticated raw native input

Preview and submit may carry the optional top-level `input.native` object:
`{"encoding":"hex","bytes":"3320312031..."}`. `bytes` is the complete file as
lowercase hexadecimal pairs, including whitespace, NULs and any trailing bytes.
Hex has a simple strict decoder and does not interpret input as Unicode or trust
caller-selected filesystem paths. It costs twice the raw size on the wire.

Compute `input_hash` with `submission_identity(command)`: its existing `input`
domain payload contains the canonical case and a files array. For native input,
that array has exactly `{"name":"input.native","sha256":SHA256(decoded bytes)}`.
Without the entry it remains the original empty array; physics identity is unchanged.
Preview and submit must carry the same entry and identity. Legacy launch remains
supported, including verified/start launches: absent entries carry canonical case
JSON and authenticated `native_input_kind="canonical_case_json_legacy"`; entries
carry `native_input_kind="input.native"`. Native consumers must call
`verified_submission_v1::require_native_input(handle)` before constructing their
Reader. It rejects legacy kind and verifies the byte digest. `native_bytes()` is
retained for legacy clients, and is not the native consumption gate. The installed raw object and its digest are authenticated
by the attempt record and material digest. Decoded native size is limited to 512 MiB.
The pre-existing handoff transport also has an 8 MiB material limit; this change
does not certify acceptance of every input below the raw size ceiling.

Real Reader tests can be enabled with `SCREEN_READER_ROOT` pointing at a read-only
solver checkout and `Kokkos_DIR` at its dependency. They include that checkout's
unmodified `solvers/struct_thermal/src/product.cpp`, renaming only the CLI symbol
in the test translation unit, as the solver's native adapter already does.
