# Development status

This leaf is a development implementation, not completion of the equivalence brief.
All screening results retain eligible=false. No product integration is performed.

Implemented: strict duplicate JSON key parsing, basic case validation, index permutation,
finite binary64 transport, independent canonical encoding, locked boundary predicates,
side-by-side adiabatic checks, analytic resistance examples, and a scalar 2-D finite
volume development reference with three resolutions and two windows. The CLI has
explicit self-test, reference and read-only score commands.

Deviations and outstanding work:

- The reference samples geometry at cell centers. It does not implement exact slanted
  intersections or the required 3-D via and pad contact geometry. Its cell-size bound
  is a spatial approximation indicator, not a proven error bound for temperature.
- Copper volume is not yet constrained across the generated geometries. Source motion,
  edit-order rebuilds and per-layer flux comparisons still need numerical adapters.
- Label-only corruption vectors are rejected as inadmissible evidence. They do not
  establish independent detection of corruption in resealed numerical artifacts.
- Pairing tests currently validate metadata only. No numerical comparison is claimed.
- The signed method lock is fail-closed; trusted signature verification and before/after
  revalidation are not implemented. Formal scoring cannot return success.
- General evidence-file confinement, complete protocol validation, binary artifact
  references, full RFC 8785 conformance vectors and six-group numerical scoring remain.
- Resource figures cover this leaf only. No formal performance or product gate claim.

The acceptance generator now snapshots each request. Previously the duplicate-identity
negative request shared an object with the later case-sensitive positive request;
mutating the latter changed both fixtures. Expectations and assertions are unchanged.
