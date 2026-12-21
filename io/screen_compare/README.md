This directory implements the internal offline D comparison draft. It preserves
I1–I25 and screen/1. `screen_compare` is a C++20 library with private declarations;
`screen-compare` and the acceptance adapter call the same request dispatcher.
There is no result allocator, solver, dispatch service or ledger writer linked
into this leaf. The reported zero call counts describe that structural boundary.
All capability claims remain UNVERIFIED and eligible is always false.

`ResultSource` resolves published results through a read-only boundary. Only the
synthetic adapter is supplied here. Production must implement this boundary
through B's immutable index, attachment and evidence services; desktop legacy
results and selected VTKHDF fields cannot establish these bindings. Synthetic
success provides no numerical, production, CUDA or performance acceptance.

The private stdin JSON transport supports compare, scenario, audit_reuse,
read_comparison, codec_roundtrip, canonical_bytes, check_evidence, layer_verdicts,
contract_vectors and validation operations. Detailed inputs are described by the
public synthetic fixtures and their deterministic generator. A scenario runs
steps against one store. `index_adapter_test_only` computes all index mappings;
its input is rejected by the production case validation entry. This entry is
only a schema guard, not a replacement for B's complete case validation.

Results retain original raw text, an independent raw-byte digest, an immutable
binding, a normalized result view and attachment metadata. All five binding
fields and the result hash are checked on both sides. Attachments are streamed
through io/file_sha256.hpp and bytes through jobmgr/local_paths.hpp, compiling
the existing SHA translation unit when the parent has no jobmgr target. No
primitive sources are copied. Parsing detects duplicate keys before inserting
members, limits nesting to 128 and transport size to 32 MiB. Each synthetic
result view is limited to 1 MiB. These bounded offline views are metadata, not
full native meshes; the production adapter must keep mesh fields in streamed
attachments. Collections within these bounds are sorted in memory. An external
sort and full-field streaming adapter are not implemented.

Dies form a complete UTF-8 sorted union. Probe matching uses all six key parts;
identical keys merge origins, conflicting values are rejected. Missing or
invalidated probes have attributed POINT_MISSING nulls. Differences use stored
unrounded values. Peak displacement has three right-minus-left components.
Candidate ties remain in separate evidence; ambiguous migration stays null.
Candidates sort by descending temperature, numeric coordinates, material side
and support key within each die. Margins use this assessment's rule, and absent
limits receive attributed REFERENCE_MISSING nulls. Method meaning changes make
differences incomparable; unsigned or uncertain mesh effects remain unverified.

Comparison objects use the closed comparison/1 key table. The reader and writer
share a validated private JSON representation, rather than introducing public
C++ structs. Unknown fields, methods, missing codes, malformed types and invalid
digests are rejected. comparison-c14n/1 removes only assessment_hash and uses
compact UTF-8 JSON without BOM or LF. Negative zero becomes 0. Number conversion
uses shortest-roundtrip C++ to_chars with ECMAScript decimal placement. Configure
runs literal exponent/subnormal/Unicode vectors and 10000 deterministic binary64
round trips; a failing compiler conversion stops configuration. This is a local
vector-validated implementation, not an imported RFC library. The draft orders
object keys by UTF-8 bytes (U+E000 before U+10000), intentionally differing from
RFC 8785's UTF-16 object-key ordering. That interpretation has fixture coverage
but still needs format compatibility approval. screen-c14n/1 uses distinct
[type, version, payload] triplets; raw hashes never substitute for either domain.

Comparison output lives under SHA-256(project/id) subdirectories. If either ID
contains a slash, the preimage is the canonical JSON pair of IDs instead. A private
pending directory is populated and renamed to publish request, assessment,
evidence and record together. The record binds evidence by digest. A replay rechecks the raw results and attachments, then verifies the entire
record, assessment and evidence against their reconstructed canonical bytes. Identical normalized requests return the original
assessment; changed baseline, limit or rule returns REQUEST_CONFLICT before
writing. This is a local single-writer store, not B's durable publication
transaction or a trusted multi-user store. It does not fsync or isolate ledger
entries. Recovery of interrupted pending directories belongs to its caller.

Reuse audit reports M/L/K/b, RHS, recovery, metrics and evidence independently.
Power changes invalidate RHS, recovery and metrics; boundary changes affect b
or K plus descendants. Support, geometry, copper, discretization and execution
drift invalidate conservatively. Actual hits require matching traceable records,
source and fingerprints; a prediction never proves a hit. Descendant reporting
follows recorded reuse/derive edges and excludes independently rebuilt branches.
B owns quarantine, full dependency extraction and ledger changes. Snapshot
fingerprints supplied by B must cover axes, method, properties, support,
solver/PC/tolerance, process and transfer dependencies.

Configure with CMake >=3.28, C++20, Python 3, and jsoncons provided
by an existing target, CMAKE_PREFIX_PATH or the repository desktop headers. Required missing
dependencies fail configuration. Only this leaf's CMake changes. For example:

```bash
out=$(mktemp -d)
cmake -S io/screen_compare -B "$out" -DCMAKE_BUILD_TYPE=Release \
  -DSCREEN_REPO_ROOT="$PWD" -DCHIPCAE_WARNINGS_AS_ERRORS=ON
cmake --build "$out" -j2
ctest --test-dir "$out" -j2 -V --output-on-failure --no-tests=error \
  -R '^screen_coupling_compare$' --output-junit "$out/result.xml"
```

Use the shared build shim first in PATH where required. The entry-mode harness
configures standalone and external-parent add_subdirectory builds without
changing root CMake. Exactly one CTest is registered, screen_coupling_compare,
labels screen;M5;numerical, TIMEOUT=900+144*5=1620 s printed at configure time.
All 144 prewritten acceptance branches remain mandatory and unchanged.
The supplementary tools/check_integrity.py takes the offline executable and
fixture directory as arguments. Run it from a build directory. It checks
rehashed malformed documents, invalid dependency records and replay corruption.

The original branches.json reports aggregate child high-water marks through
each case. Individual child RSS is unavailable from that file. For Linux leaf
cost evidence run the configured ./screen-compare-cost in the build directory
via the shared benchmark slot. It needs external GNU time. Each invocation
consumes one synthetic request with the same arguments as the acceptance
adapter. The script saves screen-compare-cost.json in BF1_RESULTS or the
build directory, including driver and fixture hashes, per-request bytes,
wall time and rejection cost. GNU time measures the whole child lifetime.
The --profile CLI flag writes stage durations and Linux VmRSS to stderr
at the end of input, parsing, evaluation and output. The largest sampled
stage is only an observation. The exact instant of the lifetime peak is
unknown. The two RSS sources have different sampling and accounting rules.

Apple clang arm64 compilation, full legacy compatibility, production B
integration, externally countersigned method and threshold evidence, CUDA
and full-process performance each require independent evidence. The leaf
build includes no legacy solver targets. Formal BF1 acceptance is separate
from these local checks.
