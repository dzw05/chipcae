# Authenticated raw native submission: BLOCKED

The task explicitly permits BLOCKED if the existing files structure cannot carry
original bytes. This checkout has no input files transport contract:

- canonical.hpp:8 and canonical.cpp:193-197 accept an opaque Json array for hashing.
  They define no file entry fields, byte storage, or reference resolution.
- ledger.cpp:517 calls input_identity(case) with the default empty array.
- protocol.cpp:189-208 enumerates preview/submit fields without files; :231-233
  reject unknown keys. A real Ledger::handle submission with a files array using
  existing result metadata returns INPUT_INVALID, /files, unknown key.
- publication.cpp:12-46 defines result file metadata: name, path, bytes (uint64
  length), sha256; verified copies additionally have source. This is exclusively
  result verification (ledger.cpp:993-1046), not caller input delivery.
- ledger.hpp:14-18 exposes source identity and validation callbacks, but no input
  file byte resolver. Store is ledger-owned, not a caller upload API.

Missing contract: where the caller supplies complete original file bytes (or an
 authenticated resolvable reference), the entry schema, and trusted resolution
 ownership. Reusing result source as a caller-controlled local pathname would
 invent an input transport and trust boundary. No such format is added here.
 input_hash is unchanged. No case-to-native conversion is implemented.

The supplied fixture is retained verbatim with provenance. Existing native_bytes
and native_digest_inner tests remain unchanged. Missing raw input continues to
use the legacy canonical JSON behavior; it is not claimed to satisfy raw_missing.
There is no controlled raw path to enable without defining the missing contract.

Reader source is actually solvers/struct_thermal/src/product.cpp. Reader, grid,
problem and Frame have anonymous-namespace linkage, and the translation unit
also defines main. Linking it as a separate read-only compilation unit does not
expose the requested parsed fields. This is a source-level observation, not a
failed link experiment. The minimal existing real Reader entry is the product
executable: struct_thermal solve input.native field.native stencil; its CMake
target links chipcae_struct_thermal and Kokkos. This exercises Reader but does not
provide the requested in-process grid/source assertions. No substitute Reader
or semantic converter has been introduced. A read-only inclusion harness with a
renamed main could inspect internals, but was not implemented or validated.

Raw Reader red/green, byte_flip, raw_missing and the 512 MiB size-check injection
remain unimplemented. The protocol rejection probe is diagnostic evidence only,
not a replacement for the requested Reader red phase. No green acceptance claim.
