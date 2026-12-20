# Implementation blocked before GREEN

Baseline: `091b9424b88d5a37e8bc8b0327f26a9b8725396b`.

The required N1 production dependency is absent from this checkout and the
configured SDK: repository/SDK searches found no `power_rules_v1` implementation
or power-rules header, and `git ls-files solvers/fvm/screen/*` returned no files.
I25@3.2 contract-draft §1.3 requires the unique implementation in
`solvers/fvm/screen/power_rules.hpp` and forbids acceptance using a test stub.
Implementing that dependency would exceed this card's permitted leaf scope.

Deviation: stop before feature implementation under the requested
BLOCKED-OUT-OF-SCOPE rule. No assertions, expected vectors, production code or
build configuration were changed. The explicit RED stub remains RED.
No new build, test, benchmark or formal verification was run; no new measured
results exist. Preserve the supplied committed RED evidence: 41 subcases,
461 assertions, 296 failures, one aggregate failure, zero skips/timeouts.
Those are prior-run figures, not measurements from this documentation commit.

Resume requires the architect to supply the reviewed, merged N1 implementation
and its link target/package within an authorized dependency configuration.
Signed checker, desktop service binding and independent N4 remain UNVERIFIED;
no product or engineering acceptance is claimed.
