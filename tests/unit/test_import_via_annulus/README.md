Via annulus acceptance
======================

The byte-regression baseline is origin/main 1e8d5e3a98df3b444f28ffc8ce143aa8adf7f11a.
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
exact half-DBU matching boundaries and the unquantized 0.55um inner radius. It also checks
restored-via fraction counts, expanded bounds and analytic annular areas after partial,
complete and repeated mappings, including imports with only pending vias. Same-layer
spans must produce `ViaGeometry:` diagnostics with either file or missing plating and
remain rejected after an explicit material map. The polygon's
integer area cannot encode that small radius to the same relative tolerance; the CLI test
checks its winding, existence and the full annulus area. It also tests the production
winding normalization with the existing NonZero rasterizer.

Local shared-box verification uses the task's related-test selection and
`ctest --test-dir <build> -R '^import_via_annulus_' --output-on-failure` in Release.

Full-suite baseline-versus-PR comparison
---------------------------------------

A complete CTest comparison is required on CI or another runner that permits full-suite
execution. Build the recorded baseline and exact PR commit separately with matching Release
options and dependencies, then run all registered tests in both build directories. Preserve
both exit statuses and JUnit reports even when either run fails. With `baseline_build`,
`pr_build` and an existing absolute `comparison_dir` set to those artifact directories:

```sh
baseline_status=0
ctest --test-dir "$baseline_build" --output-on-failure --output-junit "$comparison_dir/baseline.xml" || baseline_status=$?
pr_status=0
ctest --test-dir "$pr_build" --output-on-failure --output-junit "$comparison_dir/pr.xml" || pr_status=$?
echo "baseline exit: $baseline_status; PR exit: $pr_status"
python3 - "$comparison_dir/baseline.xml" "$comparison_dir/pr.xml" <<'PY'
import sys
import xml.etree.ElementTree as ET

def failed(path):
    return {case.attrib['name'] for case in ET.parse(path).iter('testcase')
            if case.find('failure') is not None or case.find('error') is not None}

baseline, pr = map(failed, sys.argv[1:])
for label, names in [('baseline failures', baseline), ('PR failures', pr),
                     ('new failures', pr - baseline), ('resolved failures', baseline - pr)]:
    print(label + ':', sorted(names))
sys.exit(bool(pr - baseline))
PY
```

Record both commit SHAs, configure/build/test commands, pass/fail/skip totals and the four
failed-name sets with the run artifacts. The shared box prohibits full-suite runs; its
selected-test results do not satisfy this comparison. For the 2026-12-16 review fix, the
comparison baseline is `origin/main` at `3e7ae84e8dae5c0d989d716cf3e2fe96bdd5fdf4`;
record the exact PR commit alongside it in the run artifacts.
Full-suite results and failed-set comparison are pending CI or a permitted runner.
`ci-ok` remains the merge gate.

Build-directory and preview verification
----------------------------------------

Configure with the physical build-directory path when accessing the build through a
symlink. The preview executable locates source schemas relative to its physical
executable directory, so configuring through a symlink can produce an incorrect
source-relative path. Reconfigure with `cmake -S <source> -B <physical-build>`, then
rebuild `chipcae-preview` before running `odbpp_fixture_present`. Keep the configured
OCCT shared libraries available to the test processes.

For the MFEM/MPI numerical regression, use the MPI launcher from the same installation
as the configured MPI compiler and runtime libraries. A system launcher combined with
another installation's runtime can fail before completing the two-rank comparison.
Keep any required build-slot shims first on PATH when adding the MPI tools directory.

On 2026-12-07, all 20 via acceptance tests and all 89 selected import regression tests
passed in Release. `odbpp_fixture_present` also passed against an independent build of
origin/main `844cf2e3fafbcd2f3a7de9c347a01c4564e06254` with the same dependencies.
With MFEM/MPI enabled, `odbcli_odbpp_cli_e2e` passed its one- and two-rank checks.
No acceptance assertions or byte-regression assets changed during this verification.

On 2026-12-16, the review fix passed all 20 via acceptance tests in Release. The task's
related selection had 76 passed, 4 skipped and 0 failed tests. Each new API regression
failed before its corresponding production fix and passed afterward. The two metadata
fixture targets compiled; their execution is left to CI under the local test-selection
restriction. Full-suite baseline/PR failed sets have not been measured for this fix.

Recorded implementation deviations
----------------------------------

* Same-layer spans are rejected through `ViaGeometry:` before plating selection. The two
  metadata plating fixtures now span distinct copper layers; their existing report, via
  count and radius expectations remain unchanged.
* Via additionally owns the selected `plating_thickness_m` binary64 value, because
  subtracting its radii cannot recover the exact source value required by the layer report.
* IDs and parse indices are finalized while resolving deferred padstack definitions in
  source encounter order, before either model collection receives its record.
