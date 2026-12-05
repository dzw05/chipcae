Via annulus acceptance
======================

The baseline is origin/main 1e8d5e3a98df3b444f28ffc8ce143aa8adf7f11a.
The requested resume branch contained neither earlier acceptance nor implementation files;
these tests were added on that HEAD, without rewriting history or a separate RED commit.

Baseline configuration: Release, ECAD=ON, JSONCONS=ON, OCCT=ON. Before production edits,
build `chipcae-import`, then for each case run from an empty build-directory subdirectory:

```
chipcae-import board.xml -o stack.json --polyset polyset.json --material-map map.json --report defects.json --accept-b-tier
sha256sum stack.json polyset.json
```

The inputs are the existing board_2layer.xml and board_4layer.xml under
`tests/integration/ecad/data/`, and via_plating_mixed.xml under its kicad_like/
subdirectory with the PLATING_THICKNESS Property removed (all other bytes retained).
The map is JSON serialization of `BASE` in acceptance.py, without via keys.
The exact filenames and map contents are shared by the baseline acquisition and regression.
Committed SHA256 assets are read-only regression expectations and are never regenerated
by acceptance.py. Runtime inputs, STEP fixtures and outputs live under the build directory.

`acceptance.py` inspects the actual CLI stack, binary polyset, layer report and I3 reports.
Analytic geometry comes from the public fixture and synthetic XML dimensions in the brief.
`test_via_annulus_api.cpp` inspects owned pending state, idempotence, missing diagnostics,
exact half-DBU matching boundaries and the unquantized 0.55um inner radius. The polygon's
integer area cannot encode that small radius to the same relative tolerance; the CLI test
checks its winding, existence and the full annulus area. It also tests the production
winding normalization with the existing NonZero rasterizer.

Run only `ctest --test-dir <build> -R '^import_via_annulus_' --output-on-failure` or the
related-test selection required by the task. No full-suite box run is required.

Recorded implementation deviations
----------------------------------

* The baseline reader accepts a same-layer span as a Via with no crossed dielectric.
  Both frozen metadata acceptance tests require that behavior. It is preserved here,
  producing no rings, despite the brief's description of a preexisting rejection.
* Via additionally owns the selected `plating_thickness_m` binary64 value, because
  subtracting its radii cannot recover the exact source value required by the layer report.
* IDs and parse indices are finalized while resolving deferred padstack definitions in
  source encounter order, before either model collection receives its record.
* The extra material-override combination in `map_key_pair_diameter` reaches a preexisting
  dispatcher restriction: `--stack-override` exits 2 before run_ecad. The assertion is
  retained. Changing kernel/src/import_main.cpp is outside this brief's file list, so
  the task was stopped and reported as BLOCKED-OUT-OF-SCOPE. The preceding card
  acceptance run was 20/20; this added combination is currently failing.
