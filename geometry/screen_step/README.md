
Implementation notes (candidate)
-------------------------------
`recognize_boxes` consumes retained OCCT topology, requires one solid with six
axis aligned planar faces, twelve linear edges and eight vertices, and preserves
cumulative XCAF occurrence placement. Without an XCAF document, recognition
returns UNVERIFIED because occurrence-level solid evidence is unavailable. Integer micrometre conversion is exact:
nonintegral binary64 projections return UNVERIFIED, with no snapping tolerance.
`resolve_materials` accepts the separately prepared object table, validates grid
bounds, layer membership, safe block numbers and positive volume intersections,
then merges source segments along x and adjacent y strips. It never calls the
reader. Synthetic partition inputs may reuse original occurrences; strict raw
occurrence uniqueness is enforced at recognition. No product integration exists.

Deviations and remaining limitations: the versioned request currently models one
z interval per layer and uses the first material as background. It does not yet
carry explicit per-layer background material references, raw metre endpoints,
entity identities or structured missing-item diagnostics. Installed-library-only
use is unsupported: matching private source headers remain mandatory. A bounded
100 million cell work budget and one million row interval budget reject oversized
requests; these are implementation budgets, not engineering numerical gates.
Binary64 persistence currently uses native byte order for same-host replay.
No signed geometric tolerance is invented; nonexact orthogonal axes can be
rejected. Checker lock, material numerical certification and real data validation
remain UNVERIFIED (owner: Zhiwei, brief acceptance and N0 checker-lock).
All results retain eligible=false. Synthetic PASS does not certify the full
product memory gate or authorize executable screening capability.
