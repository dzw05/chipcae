BLOCKED-OUT-OF-SCOPE: solvers/fvm/screen/power_rules.hpp BF1 formal configure exited 1: Production requires an explicit N1 target and power_rules.hpp; upstream entry absent from baseline.

c1218-import-sources — partial implementation, synthetic acceptance passes; formal acceptance BLOCKED.

Code tested: d0d8a5fd62f490994084faba32e92106fa2e0e02 (tree b206d41af7a3d539641d20413437a1faaea093a0).
Files: leaf CMake, include/chipcae/screen_sources/v1.hpp, src/{identity,persistence,ecad_adapter,snapshot,power_rules_adapter}.cpp, tests/missing_adapter.cpp. Existing Python acceptance assertions and fixture expectations unchanged.
Implemented: linkable internal Session, complete case-sensitive source tuples, deterministic allocation and tombstones, explicit restoration, integrity-checked map persistence, controlled ECAD rectangular conversion, immutable snapshot copies and injected rule response validation, boundary mW conversion, digest/serialization helpers, explicit optional N1 linkage. No power scaling/transfer solver algorithm copied. All eligibility remains false.

Commands, each following local commits:
cmake -S geometry/ecad/screen_sources -B build/c1218-import-sources -DCMAKE_BUILD_TYPE=Release -DCHIPCAE_BUILD_TESTS=ON -DSCREEN_SOURCES_ADAPTER_SELFTEST=ON
cmake --build build/c1218-import-sources -j2
ctest --test-dir build/c1218-import-sources --output-on-failure --no-tests=error -R '^screen_import_sources$'
ctest --test-dir build/c1218-import-sources --output-on-failure --no-tests=error -V
clang-format -i followed by --dry-run --Werror on touched C++ headers/sources (23.1.5); exit 0.

Latest Release build exit 0; -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror enabled.
Latest full leaf CTest: exit 0; 1/1 aggregate PASS, 70 scenarios, 119 operations, 494 assertions; failures 0, skips 0, timeouts 0. Aggregate wall 0.36 s; Python scenario driver wall 0.306173314 s, driver peak RSS 15692 KiB, exchange 177688 bytes. RSS is driver-only, not whole process tree; these metrics do not establish 1M-cell resource acceptance. Shim selected box fallback (outside-chipcae/local-input), not BF1 evidence. No independent benchmark claim.
Preserved iteration failure: ctest on 648f8f99 exited 8, 1/1 aggregate failed, one of 494 assertions failed (rule-response nonfinite field /dies/0/power_W vs required adapter boundary /). Failure run wall 0.35 s, scenario driver 0.304101483 s, RSS 15700 KiB, exchange 177683 bytes. Fixed only adapter error location; assertions unchanged. Initial bf27d513/9b980c47 acceptance run exit 0.

Formal command (one attempt, no retry):
<task-tools>/bf1-card-verify.sh c1218-import-sources <worktree> -R '^screen_import_sources$'
Actual captured HEAD d0d8a5fd62f490994084faba32e92106fa2e0e02.
Formal result: configure exit 1, remote_rc 1; tests executed 0, failed tests 0, skips 0, timeouts 0. This is FAIL/BLOCKED, never PASS.
Evidence: <evidence-root>/c1218-import-sources-d0d8a5fd/20261220T033423Z-3OMqWpTn25/{summary.json,configure.log,driver.log,SHA256SUMS}; returned manifest validated. Configure 1 second, evidence retrieval reported 30 seconds (queue excluded).

Deviations / remaining limits:
- Existing Python aggregate retained instead of proposed C++ aggregate; C++ bridge retains historical filename missing_adapter.cpp.
- Explicit SCREEN_SOURCES_ADAPTER_SELFTEST=ON needed for synthetic configuration; default production correctly fails without N1. Formal runner did not enable selftest; no external runner edits or alternative rerun attempted.
- Production N1 integration, exact frozen request/response wiring, method double-signature verification, original locked boundary vectors and numerical/resource acceptance remain unverified. Current Session request/reply adapter uses the synthetic internal shape; linkage hook alone is not integration evidence.
- Persistence write/sync/rename fault labels and corrupt-map fixture labels remain synthetic bridge injections, not OS failure demonstrations. Test success does not establish real filesystem fault coverage.
- Full frozen case schema validation, arbitrary Unicode/number canonicalization conformance, persistent map adversarial validation and complete return-value shape checks require further hardening; existing 70 tests are not a proof of all brief requirements.
- Stopped after formal out-of-scope prerequisite failure as instructed. No push. All repository changes confined to geometry/ecad/screen_sources/.

Resume verification (2026-12-20): implementation and second-round revisions already present at 86ac4dff187faa41bfbe9b4e2dbedf7031adf0a6; clean worktree confirmed. Ordinary Release production configure with CHIPCAE_BUILD_TESTS=ON exited 1 at CMakeLists.txt:18 because both same-tree upstream power_rules files are absent. No tests executed, no skips or timeouts; no retry or fallback performed. Existing acceptance assertions unchanged.
BLOCKED-UPSTREAM: solvers/fvm/screen/power_rules.hpp and power_rules.cpp missing; await c1218-solve-source integration before formal BF1 acceptance.
