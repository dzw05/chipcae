# Screen tolerance lock: manual acceptance

This is a proposed internal product record, not a frozen engineering tolerance or a
public protocol extension. Current outcome: **UNVERIFIED**. Document completeness
and checksum verification do not confer engineering acceptance. No numerical
engineering tolerances, signatures, speed limit or reference results were supplied.
Product and independent validation must supply those decisions before observing a
fresh challenge. No prototype error or auxiliary abs/rel default supplies a limit.

## Internal record contract

`screen-tolerance-lock/1` applies only to this directory. It adds no fields to
screen/1, capabilities, public interfaces or registries. The record is UTF-8 without
BOM, with LF and a final newline. Hash **exact file bytes**, including whitespace;
JSON parsing/reformatting is not hash canonicalization. Duplicate JSON object keys,
unknown schema versions, duplicate metric IDs and nonfinite values reject review.

The top level requires schema, record_revision, created_at, status, reason,
contract, scope, freeze, metrics, mandatory_gates, native_convergence, layer_gates,
resources, evidence_status and decision_precedence. This revision is a proposal;
changing any byte requires a new revision and approvals. created_at is preparation
time, never an approval time. There is no signature or self-digest in the JSON.

contract binds the v3.1 revision, baseline commit and exact SHA-256 source anchors
for contract-draft, audit-data, protocol, checker-lock, fault-matrix, APPROVE review3
and the two FVM sources. These are authorized handoff/source references, not copies
of private specifications. Source digests do not establish source-chain verification.
The review verdict approves the approach; it does not supply engineering thresholds.

scope requires the exact case-sensitive `(method, capability_version)` and the
raw-byte digest of its externally dual-signed `screen-checks/1` manifest. The
checker_requirements_source_sha256 identifies the requirements document only.
Here cc_struct_tpfa/1 is the proposed method; capability_version and
checker_lock_sha256 are null. Neither a synthetic C1 nor the requirements digest
may fill these gaps. HMM needs its own lock and is only a cross-discretization
reference. Unknown, changed or mixed method/version bindings reject acceptance.

Each of exactly seven metrics must contain: unique stable id, quantity, unit,
signed_formula, norm_reduction, comparison_operator, absolute_relative_rule,
threshold, zero_denominator_rule, reference_definition, baseline, scan_range,
applicability, definition, status and reason. The stable IDs are:

- principal-thermal-resistance
- transverse-heat-flow
- local-temperature-drop
- peak-temperature
- hotspot-location
- reference-stability
- minimum-discernible-change

The JSON defines signed quantities before reduction. Positive temperature drop is
ordered hot-minus-cold or A-minus-B; heat flow is outward along a frozen normal;
location uses a frozen coordinate frame. Reviewers must approve actual section
geometry, gradient vector, temperature weights/support, power denominator,
point pairs and material sides. For peak and location, use every die's positive
support, all tied and competing candidates and outside-source regions. Align
read_method, support and temperature convention with the reference; cv-cell/1 is
a control-volume readout, not a continuous-field maximum. Missing same-side
support cannot be replaced by the other material side. Subtract absolute_K values
for K differences; display Celsius conversion does not enter comparison rounding.

Proposed comparisons use absolute errors with <=; this is not an approved limit.
Changing to relative or combined rules requires a new record specifying scale,
operator and zero branch. Every threshold parameter is a decimal string when known.
Every missing engineering value is null with UNVERIFIED and a reason in its
containing metric/gap object. Composite stability and discernibility require
separate dimensional limits per target metric, never one number across K, W,
K/W and um. No epsilon fallback exists. Zero-power geometry is retained but R is
undefined at zero through-power until an explicit engineering decision is signed.
Unknown zero-denominator rules cannot PASS even on an otherwise plausible result.

Sort only unordered collections: metrics and gates by id and sources by id using
UTF-8 bytes. Evidence/check collections use their documented unique composite
keys, then object ID, following the method manifest. Identifiers remain case
sensitive. Preserve physical layer order, connection order, axis order, pair A/B
order, face orientation, support-part order, refinement sequence and scan order.
Reject duplicates rather than silently merging. Public protocol ordering rules
remain independently applicable.

## Mandatory gates remain independent

| Gate | Exact requirement | Boundary outcomes: predecessor / equality / successor |
|---|---|---|
| Original relative residual | ≤3e-10, dimensionless | PASS / PASS / FAIL |
| Maximum absolute cell imbalance | <1e-8 W | PASS / FAIL / FAIL |
| Absolute global imbalance | <1e-9 W | PASS / FAIL / FAIL |
| Each absolute adiabatic side imbalance | <1e-9 W independently for xmin, xmax, ymin, ymax | PASS / FAIL / FAIL |

These are additional checks, not replacements for native convergence, stricter
original settings, original relative cell/face/global checks or the unresolved
original remainder, power, moment, load moment, recovery and field predicates.
The FVM sources anchored in the record retrieve effective PETSc tolerances after
options processing. Compensated original-row residuals from residual_dd.hpp drive
the nonzero-RHS norm; ordinary MatMult residual is diagnostic. Configured defaults
are not evidence of effective settings. Preserve native exit and iteration checks;
equality in a norm gate cannot override a native failure. Zero RHS requires original
zero-branch evidence, not a manufactured denominator. Missing original-chain
coverage in checker-lock §§2–5 remains UNVERIFIED.

The JSON's layer_gates separately preserve checker-lock §4 copper volume,
SPD/Wiener bounds, via endpoints, connectivity, affine flux, MMS, anisotropy,
thin-layer convergence, independent-reference and peak-resolution requirements.
They cannot be compensated by a favorable engineering metric. Zero copper is
exact zero; affine zero-reference handling requires the original rule. A refinement
peak change >0.1 K or location crossing a cell flags resolution risk separately.
Gaps cannot become bridges; design direction cannot reverse. diag3 oblique copper
must carry **方向性未表达、需局部精算或升级**; affected regions cannot receive
engineering pass or strong ranking. inplane2_kz/full tensor upgrades are outside
this card; reserved enums do not grant support.

## Evidence frozen before observation

Validation controls fresh unobserved challenges and independent references.
Before any challenge result is visible, freeze the baseline input hashes, complete
metric definitions, numerical thresholds and zero rules, applicable material/domain,
reference implementation and refinement criteria, grids, representations, settings,
ordered scan levels, iteration cap and approved solve budgets. Retain immutable
input/source/executable hashes, raw outputs, original-equation terms, support and
face contributions, all missing fields, independent recomputation and signed
method-manifest references. Definitions cannot be fitted to a product result.

The scan plan must include horizontal, vertical, +45° and -45° copper under both
X and Y gradients, equal-copper connected/gapped/island alternatives, and controlled
via start/end-layer and contact comparisons with all other physical quantities
held fixed. Preserve signed transverse flux and orientation. Compare representation
changes on a fixed grid, then grid changes with fixed representation, then joint
changes. Compare increments to same-discretization complete rebuilds. HMM is a
separate cross-discretization comparison, not proof of structured original rows.

Reference-stability evidence needs at least three consecutive preselected refinements,
raw per-metric changes, independent implementation/analytic justification and
uncertainty bounds. For scalar metrics retain s_m,k = m(reference_k) -
m(reference_(k-1)). For hotspot-location retain all tied hotspot sets X_k and use
d_H(X_k, X_(k-1)), the same Hausdorff distance defined in the location metric;
sets have no signed subtraction. Take the maximum adjacent change across those
levels separately per metric, using the parent norm for scalar changes and the
Hausdorff distance for location sets. Reference-stability is an independent required
reference-convergence prerequisite with metric-specific dimensional limits, not a
version-ranking target; exclude it from minimum-discernible-change targets.
Product self-agreement is insufficient. Proven instability
or a change below discernibility means **证据不足**, with ranking prohibited.
Missing stability limits/reference evidence is UNVERIFIED. Known direction or
mandatory-gate violations remain FAIL even when other evidence is absent.
For discernibility, freeze D_m and uncertainty u_m per metric: ranking requires
abs(reference change)-u_m > D_m and the parent error gate; equality is insufficient.
Hotspot-location ranking remains prohibited: Hausdorff distance provides neither
a signed change nor direction reversal; report **证据不足** for location ranking.
These are proposed decision definitions requiring both parties' approval.

Only one screening heat solve per physical version is allowed. Extra reference,
refinement or backend runs require separately authorized tasks and recorded cost;
this document does not schedule them. No automatic fallback/re-solve, implicit
retry or historical reopen solve is authorized. Retain failed and unknown-attempt
costs and protocol/fault-matrix start, confirmation, exit, publication and readback
evidence; a receipt or zero exit alone does not prove the chain.

## Signing, chronology and invalidation

1. Resolve the required definitions/evidence and finalize JSON, including a new
   revision and creation timestamp. Freeze raw bytes in immutable controlled storage.
2. Compute its SHA-256. Product and validation independently record identity, role,
   approval timestamp, that same digest, exact method/version, evidence index and
   chronology references outside JSON, in signoff.md or controlled records linked
   there. Current null fields are unsigned, never inferred approvals.
3. Document the earliest challenge observation boundary (including intermediate
   outputs), observers, challenge identity and independent access/custody logs.
   Both approvals must be strictly earlier. A claim of preapproval without immutable
   chronology evidence is insufficient. Missing chronology blocks preapproval;
   equal or late timestamps fail it. Already-seen results cannot be retroactively
   approved: select a fresh, demonstrably unobserved challenge.
4. At acceptance start and report issuance, recompute raw-byte lock SHA-256, compare
   both signers' digests and frozen copy, and record time, digest and verifier.
   Any drift invalidates approval. Preserve old revision and evidence; never
   overwrite signed history. Evidence, source, scope, baseline, scans, read method,
   domain or threshold changes require a new applicable record and both approvals.
5. Keep performance approval separate: chief submits measured configuration and
   speed limit to Zhiwei's approval path. Numerical product/validation signatures
   cannot imply speed approval. Recompute SHA256SUMS after any signoff edit.

Public disclosure of signer identities is unresolved. Until policy is confirmed,
leave identities absent here and arrange controlled identity/role/time/digest
records with immutable references and authorized reviewer access. Private inputs,
private challenges, customer data and specification text never enter this repository.

## Resource evidence

The formal decimal structured submission gate is 1,000,000 cells and whole-process
peak RSS ≤1,000,000,000 B. ≤400,000,000 B is a target; the ambition to fit 2,500,000
or more cells in 1 GB does not increase the formal limit. Retain the method's other
stricter limits (HMM remains 53,000). Do not use GiB conversion for the decimal gate.

Measure preprocessing/mapping, mesh/coarse levels/PC, solve/recovery, all outputs,
hashing/synchronization/readback and exit. Require independent GNU time lifetime
high-water evidence (KiB multiplied by 1024), independent exit evidence and
synchronized process-tree RSS/PSS samples so subprocesses cannot hide memory.
Retain wall time, input bytes and cells, peak RSS, exchanged bytes, configuration
(CPU/RAM/OS/compiler/threads/disk), every attempt and failed-attempt costs.
Solver self_peak alone cannot establish this gate. No speed-in-seconds threshold
is invented. Device owner supplies actual CUDA/device evidence; CPU fallback does
not qualify. Validation owns independent-reference evidence, and the data owner
supplies authorization and controlled real-board evidence.

## Manual acceptance procedure and exact assertions

Run only against a locally committed HEAD. This product-document card adds no
CTest, synthetic generator or product build. From repository root run the brief's
existence check, then from this directory verify checksums:

```bash
python3 -c "from pathlib import Path; p=Path('docs/product/screen_tolerance_lock/'); assert (p/'acceptance.md').is_file(); assert (p/'owners.csv').is_file()"
```

```bash
sha256sum -c SHA256SUMS
```

Record content review separately from file existence and hash integrity. In a
controlled review worksheet, execute these assertions; hypothetical outcomes do
not assert that current engineering evidence passes:

1. Exactly the seven stable IDs above appear once, with every required metric field.
   Check dimensional units, signed formulas, actual baseline/scan/domain values,
   timestamps and all metric-specific details, not just key presence.
2. Missing threshold, reference, approval or mandatory provenance yields UNVERIFIED,
   never PASS. Known violations yield FAIL. Unstable/indiscernible evidence cannot rank.
3. Product digest = validation digest = recomputed raw-byte lock digest, each a valid
   SHA-256. Missing either signer, wrong method/version/digest, duplicate metric ID,
   duplicate JSON key or mixed binding rejects acceptance. Missing approvals here
   are intentionally a blocked acceptance, not a successful positive control.
4. Both approval times < documented earliest observation boundary, with independent
   chronology evidence. Missing/equal/late chronology cannot establish preapproval.
5. Make a disposable copy outside this directory, change one byte and recompute:
   digest verification must fail against the frozen digest. Never modify the signed
   original. A signature record asserting the changed digest alone cannot cure drift.
6. Check numeric mandatory gates and operators against the anchored source exactly.
   At source precision use nextafter(t,0), t, nextafter(t,+infinity). Residual expects
   PASS/PASS/FAIL; strict imbalance gates expect PASS/FAIL/FAIL. For absolute gates
   negate those same three values and obtain identical outcomes. Reject NaN/Inf
   before comparison. A pair of sides +2e-9 W and -2e-9 W must FAIL independently
   even though their combined imbalance is zero. Native failure still fails.
7. Unknown engineering zero-denominator rules yield UNVERIFIED with no epsilon
   fallback. Check zero-power cases retain geometry and no fabricated R value.
8. Every owners.csv gap has accountable role, explicitly absent or confirmed person,
   status, required evidence, release condition and evidence reference. No named
   assignment or closure is inferred. Inspect all original-chain/layer/resource gaps.
9. All four SHA256SUMS entries verify; it excludes itself. Recheck lock digest at
   report issuance. Review `git diff --name-only b816c3af HEAD`: every changed file
   must be inside docs/product/screen_tolerance_lock/. Check a clean worktree too.

A completed worksheet must distinguish document integrity, negative-control
behavior and actual engineering evidence. Only all applicable fully evidenced
predicates permit PASS; screening still has eligible=false.

## Implementation deviations and open decisions

The explicit three manual acceptance items override the brief's generic synthetic
fixture/CTest wording: no generator, automated test registration or BF1/product
build is added. The previous committed RED check tested file existence only.
The expected brief-relative fixture root is absent; matching filenames in
critical-path-code/fixtures are not assumed equivalent and are unused. The internal
schema, absolute-error reductions and decision definitions here are proposals,
not changes to public schemas or assertions of engineering approval. Missing
thresholds, signers, chronology, references, GPU, board authorization and speed
approval remain explicit gaps in owners.csv and signoff.md. Preparation may finish
while the associated engineering acceptance remains UNVERIFIED.
