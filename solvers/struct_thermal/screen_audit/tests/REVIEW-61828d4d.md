# PR564 review 61828d4d — per-MUST response

Base 2a5d6f7f (screen_audit identical to 61828d4d). New coverage: `review_61828d4d_regressions()` in tests/review_regression.cpp (return code 46 on failure). Red before the source fix: only MUST-4 failed.

1. v1.cpp permute alias test — not a defect. `std::less<const T*>` is a strict total order over all pointers by [comparisons.general], so the overlap test is well defined; abutting buffers are not flagged. Added coverage: `in == out` rejected, abutting buffers accepted, both directions. No source change.
2. v1.cpp recover_internal exact mirrors — not reproduced. `lo`/`hi` are `long double` locals (v1.cpp:89-90) and fill the `exact_*` members directly; only `xf/out_*` are narrowed. Added asymmetric-input checks. No source change.
3. structured.cpp boundary lookup — unreachable after the residual pass (same function returns "missing boundary" at structured.cpp:190 first), but the same check is now applied at the recovery lookup as a defence. No behaviour change on valid input.
4. hdf5_sink.cpp finish keeps dataset handles open — reproduced (red: `H5Fget_obj_count(..., H5F_OBJ_DATASET) != 0` after finish). Fix: release dataset handles after a successful finish; failure paths unchanged (partial files retained per README). Finished sink still rejects new datasets.
5. manifest.cpp overlong 4-byte UTF-8 — not reproduced: `count == 3 && cp < 0x10000` already rejects `F0 80 80 80` and `F0 8F BF BF`. Added both as coverage. No source change.
6. `/diagnostic/boundary_jump_semantics` — 验收断言，未经授权不改（not changed, not removed). Acceptance assertion at `solvers/struct_thermal/screen_audit/tests/aggregate.py:225`, verbatim: `assert data['/diagnostic/boundary_jump_semantics'][()].decode() == 'not applicable; always zero'`. The reviewer decides; if a change is still required it is treated as an acceptance change and goes to the project lead for a ruling.
7. overflow scenarios — tightened: each scenario now asserts its specific reason ("nonfinite derived volume" vs "nonfinite derived power or moment"), so the power-product guard at source.cpp:99 is checked by name. Both pass on the unchanged source.

Acceptance unchanged: screen_audit_review_regression and screen_solve_audit pass; screen_solve_audit_formal stays UNVERIFIED (external signatures) with identical output before and after.
