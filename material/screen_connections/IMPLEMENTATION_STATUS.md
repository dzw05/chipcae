# c1218 implementation checkpoint

This checkpoint implements only the pre-existing rectangular synthetic seam.
It is not the completed ECAD connection evidence component. No engineering
capability is enabled: every assessment remains eligible=false.

The static library uses an x sweep and merged y intervals, independent of the
acceptance driver's partition integration. It unions distinct features before
volume accounting and subtracts projected geometry from the proven-area ledger.
The current aggregate executes 74 vectors (59 inherited and 15 review regressions).
The test-first stub remains as historical source but is no longer linked.

Limitations requiring further implementation or adjudication:

- The synthetic domain is [0,2] x [0,2]; endpoint booleans are synthetic evidence,
  not actual pad contact geometry. Equal-length heat conductance is supported
  only by this seam. It is not a general network solver.
- geometry/ecad/src/via_fraction.cpp uses 4096-sided inscribed circular rings.
  The analytic polygon deficit 1 - sin(2*pi/4096)/(2*pi/4096) is about
  3.921827967934277e-7, exceeding the brief's 1e-12 physical volume gate.
  The same routine does not account for slot_length_dbu or slot_angle_rad.
  It cannot supply that gate's physical volume evidence. This checkpoint does
  not call it, link ECAD/Clipper2, or claim to resolve that conflict.
- An adapter must retain independent actual geometry, ECAD raster coverage and
  the conflict as separate evidence. The upstream source is outside this card's
  write scope; it has not been modified.
- No production Expected error API, versioned connection/projection records,
  real per-layer contact graph, cross-material
  half-cell resistance, protocol serialization/digests, replay semantics,
  fixture generator or expanded coverage manifest has been implemented here.
- The inherited vectors are not complete brief coverage. In particular their
  gap/island cases retain identical pad evidence and distinguish disconnected
  geometry from the continuous strip. Broader real-contact coverage is still absent.
- Trace Mapping merge/review/signatures, engineering tolerance and method
  checker double signatures remain unverified. No formal acceptance is claimed.

Historical validation of implementation commit 5ae5e2b8 (54 vectors at that revision):

- Pinned clang-format 23.1.5 write and dry-run --Werror: exit 0.
- Release configure and build, GNU warnings with Werror: exit 0.
- Related aggregate and all tests registered in this leaf: each 1/1 passed,
  zero failures/skips/timeouts. No repository-wide CTest was run.
- slot.sh --bench leaf-build ./screen_material_connections_tests: exit 0,
  vectors=54, failures=0, wall_s=0.00101014, peak_rss_kib=3260,
  exchange_bytes=0. This is leaf synthetic overhead only.
- Shim selected host=box fallback profile=unsupported-source. No BF1 formal
  receipt or formal performance result was produced. No result was rerun to
  replace a failure. No push.

Current review revision:

- Via dielectric indices must exactly match the ordered non-copper interior layers
  between the named endpoints, following the existing ECAD reader convention.
- Proven features require a unique matching via ID, matching endpoints and complete
  source fields. Sources are retained per connection; unrelated via order has no effect.
- Nonfinite cell volumes and conductance intermediates/results are rejected.
- Release build and the related aggregate passed on box with 74 vectors; this
  synthetic validation does not replace formal acceptance or CI ci-ok.
