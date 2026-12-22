# Implementation blocked by production zero-power validation

Inspected baseline: `e5d99b66665724ff5228f955f93989ba02899b66`.
The earlier missing-dependency diagnosis is superseded: PR #568 is merged in
`origin/main` at `e7e138a1578839206ced3c3dc18a8c48223e1793`, and this
branch already contains that merge. Both required production files exist.

## Remaining blocker

`solvers/fvm/screen/power_rules.cpp:209` requires package `total > 0`
inside `validate`. The production entry point validates the original case at
line 308 and the edited candidate at line 336. Clearing D1 in the committed
power fixture leaves both D1 and D2 at zero. Therefore the final validation
rejects this edit, returning `ok=false` and null case/rows/total, whereas
`editor-power-scale.expected.json:25–42` requires `ok=true`, zero rows and
`total_W=0`. A zero-power working copy is also rejected before the subsequent
explicit uniform/spots repower edit can run.

This is a direct source/fixture contradiction, not a missing link target.
The brief requires calling this unique production implementation and forbids
copying its rules. Fixing its validation exceeds the permitted editor leaf.
No tolerance, expected vector, assertion or dependency source was changed.

## Disposition and evidence limits

Stop under the user's BLOCKED-OUT-OF-SCOPE instruction; the module architect
must resolve zero-power editing versus N1 validation before implementation
can proceed. Do not synthesize successful zero-power rows in the adapter or
substitute a test implementation. The existing RED stub remains unchanged.

Only this status document changed. No new build, CTest, benchmark or formal BF1
verification ran, and there are no new measured results. Source inspection
is the evidence for this blocker, not an executed production probe.
The supplied earlier RED remains: 41 subcases, 461 assertions, 296 failures,
one failed aggregate, zero skips/timeouts; these are historical figures.

Deviation from the implementation plan: stop before GREEN because the merged
production dependency cannot satisfy the immutable zero-power acceptance.
The old missing-file blocker is resolved; this new semantic blocker remains.
Signed checker, product binding, independent N4 and whole-process resource
acceptance remain UNVERIFIED. No product or engineering acceptance is claimed.
