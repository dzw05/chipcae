# PR567 review df000997 — per-MUST response

Evidence: logs under the PR comment; head-before df000997, all runs with `screen_account_check_cli` built Release from this tree.

1. acceptance_extended.py:177-199 mixed tuple lengths — not reproduced. `add()` (line 41-42) appends 5-tuples `(name, item, expected, fixture, diagnostic)`, same as the `cases.append(...)` regressions. At df000997 `run_cases.py` reports `extended_executed=68, extended_failures=0`. No change.
2. physical() rejected by `validation.shape` — not reproduced. `PASS extended.physical.*` for all physical cases at df000997 (e.g. constant.flux, affine_flux, total, robin). The `/1` schema does not go through the `/2` column shape check at fixture.cpp:174-175. No change.
3. review_r3.py second_cell/cross_cell depend on (2) — not reproduced; review_r3.py passes 7/7 at df000997. No change.
4. accounting.cpp:411-418 `/2` probe path — `/2` does enforce `readout.method` (accounting.cpp:422) and `POINT_MISSING` (:430). The missing piece was coverage: new `tests/review_r4.py` asserts `/2` original_hotspot value, `readout.method` rejection and `POINT_MISSING`. Passes before and after (behaviour already correct).
5. run_cases.py sub-suite exception escapes — reproduced (red: `r4.suite_crash_summary` escaped RuntimeError). Fix: `checked_run` catches a runner exception, prints a `suite_error` JSON line and counts the suite as failed; the inventory assertion is unchanged so `harness_integrity.self_checks()` still rejects incomplete runners.

Acceptance unchanged: required_*.json, fixtures and thresholds untouched; primary/extended/arrays/io counts 85/68/53/6 with 0 failures before and after.
