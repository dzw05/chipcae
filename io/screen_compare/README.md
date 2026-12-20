This is a TEST-FIRST acceptance suite for the internal comparison draft. No D
comparison implementation exists yet. `internal/acceptance_stub.hpp` is the
minimum private link seam: it returns JSON null for every request. The adapter
compiles with C++20 and the repository warning flags. Every behavioral case must
fail until the seam is replaced with calls to the real private library. The
adapter must never generate fixture-specific answers.

`fixtures/generate.py` deterministically creates the checked-in inputs and
expectations; it never calls the adapter. All inputs are synthetic. The two
case/index fixtures originate in the public synthetic contract vectors. The
private transport uses normalized result views, raw bytes plus independent
hashes and bindings, stored probes, rule and immutable evidence references. It
is deliberately not an implementation of the B publication interface or a
screen/1 receipt. A future thin adapter resolves these objects through the
private ResultSource and exposes observations from instrumented solver and
result-allocation services. Operations `compare`, `scenario`, `audit_reuse`,
`read_comparison`, `codec_roundtrip`, `canonical_bytes`, `check_evidence`,
`layer_verdicts`, `contract_vectors` and the validation/index operations name
library behavior, not public CLI commands. The detailed transport and expected
JSON pointers are in acceptance.json. A scenario shares one immutable store
across its steps. Each request has a fresh workspace and an explicit comparison
output directory. Diagnostics have code, reason, object and JSON pointer.

Only comparison/1 keys go into `comparison`; detailed candidate/probe audits go
into separately persisted immutable evidence exposed in `evidence`. The tests
keep these out of the closed comparison key table. Missing-side and missing-limit
cases require attributed fields without inventing a new frozen missing code.
Serialization uses the draft's UTF-8 byte ordering for object keys (including
U+E000 before U+10000), with RFC 8785 number spelling. This intentionally differs
from RFC 8785's UTF-16 key ordering. The supplementary Unicode vector makes the
interpretation explicit; it grants no external format approval. Raw attachment
hashes, comparison preimages and screen triplet hashes have separate tests.

The aggregate runs every enumerated branch even when earlier assertions fail,
records stdout failures and a branches.json report under the build directory,
and returns nonzero for any failure, omission or timeout. It records child high
water RSS, elapsed time, byte counts and failure costs. Step RSS is explicitly
unavailable once a child exits. These are leaf overhead observations, not
whole-process performance acceptance. No synthetic predicate success counts as
signed capability; thresholds and missing evidence remain separate.

Configure/build/run using plain cmake and ctest, Release, and at most -j2 as in
the brief. `tests/entry_modes.py --repo <repo> --output <external-build-dir>`
configures, builds and checks discovery through standalone and external parent
entry modes. There is exactly one CTest registration, with labels
screen;M5;numerical. Its timeout is 900 s plus five seconds per enumerated case;
the timeout is printed during configuration. No production library dependency
is hidden or vendored: this test-only stub target needs only C++20 and Python 3.
The future implementation must separately require JSON and vector-validated
canonicalization dependencies and reuse the existing hashing primitives.

Production B integration, Linux/Apple arm64 portability, boundaries sections
5–7 compatibility, signed numerical validation, CUDA and full-chain performance
remain separate verification work. This RED pass does not claim them.
