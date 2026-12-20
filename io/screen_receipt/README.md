# Screen receipt primitives — incomplete implementation

The C++20 `chipcae_screen_receipt` library (alias `chipcae::screen_receipt`) currently
provides strict bounded JSON parsing, canonical JSON and typed hash projections,
source sums, numerical boundary predicates, synthetic candidate/probe helpers,
material lookup, HMM source projection, and an external JSONL merge sort. These
are leaf-owned declarations. They do not provide a usable screen/1 package codec.

Configure independently with CMake >=3.28, C++20, installed HDF5 and
nlohmann_json >=3.10; Python 3 is required when CHIPCAE_BUILD_TESTS is enabled.
Set SCREEN_REPO_ROOT to the same source tree and use CMAKE_PREFIX_PATH for installed
packages. Dependencies are required and never fetched or copied. A parent may use
add_subdirectory; it must enable testing to discover the leaf from its root.

Exactly one CTest, `screen_coupling_receipt`, aggregates the unchanged fixed
150-case manifest, with labels `screen;M5;numerical` and TIMEOUT 900. The test adapter
calls the primitives; unimplemented operations return an explicit rejection and
continue to fail their positive prerequisites. No assertion or manifest entry has
been removed or weakened. Test JSON operation names are private adapter commands,
not additions to screen/1.

The parser performs a SAX validation pass before constructing a size-limited DOM.
It rejects duplicates, BOM, invalid UTF-8, unsafe integers, nonfinite values and
excessive nesting. It does not yet enforce the closed screen key tables. Large
JSONL sorting uses bounded runs and a maximum 32-way merge; receipt candidate
arrays are not yet streamed. Canonical key order is UTF-16; case collection order
is handled separately. Binary64 numbers use shortest round-trip digits with JCS
fixed/exponent presentation. Full RFC 8785 conformance remains unverified beyond
the checked-in vectors. Source byte hashing uses the existing SHA-256 primitives.

Numerical predicates retain the exact inclusive residual and strict W boundaries,
including stricter applicable limits. Synthetic PASS means only that the predicate
worked; engineering eligibility is always false. HMM projection preserves native
CSR order and both independently supplied face powers. It explicitly reports
recovery UNVERIFIED and does not certify a method replay. The temperature helper
replays the specified binary64 conversion; its exact output comparison is a
functional conversion check, not a new physical tolerance.

The field helpers operate on already assigned synthetic cell ownership; they do
not establish geometric support or replace the required common geometry joins.
Outside-spot volume uses rectangle-union partitioning. Outside-spot peak currently
uses the retained whole-die peak and is not a compliant partial-coverage search.
Probe lookup currently supports exact cell centroids only. These limitations must
be resolved before those helpers are connected to a package reader or writer.

The following planned work is absent: write_receipt/read_receipt, authoritative
request/start/synced binding, closed schema inventories, controlled attachment
paths and identity checks, transactional durable installation, HDF5 block I/O
using the mandatory existing H5/check primitives, exact mirrors, independent
geometry/source/face joins, structured coefficient reconstruction and row replay,
full HMM elimination/recovery, and complete solved-package golden fixtures. The
required receipt.cpp and controlled_files.cpp have not been added as empty stubs.
No package rejection mutation has reached a production reader.

The external sort retains every input row and installs its output without replacing
an existing destination. Its RSS measurements describe the leaf process at the
measurement point, not full-product lifetime certification. Product speed gates,
method double-signatures, cross-leaf connections, Apple-clang arm64 compilation,
and boundaries sections 5–7 compatibility comparisons remain unverified. This
partial implementation must not be treated as leaf acceptance or dispatch support.
