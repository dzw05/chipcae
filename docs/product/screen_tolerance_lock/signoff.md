# Signing records — UNVERIFIED

No product, validation or performance approval has been supplied. No signature,
identity, approval timestamp or observation chronology is fabricated. This is an
unsigned review worksheet. The preparation timestamp in JSON is not approval time.

Candidate record: screen-tolerance-lock/1, revision 3.
Proposed method: cc_struct_tpfa/1. Actual capability_version: null.
Candidate raw-byte SHA-256: `b1ba04266ddb2f8c2e5f473a9951ac547d326ea919a8ac9bb7f6128906472cf2`.
This candidate digest is an integrity anchor only, not either party's signed digest.

| Required field | Product approval | Independent validation approval |
|---|---|---|
| Status | UNVERIFIED | UNVERIFIED |
| Signer identity | null | null |
| Role | Product manager (person unassigned) | Independent validation lead (person unassigned) |
| Approval timestamp (UTC) | null | null |
| Signed raw-byte lock SHA-256 | null | null |
| Signed record revision | null | null |
| Signed method / capability_version | null / null | null / null |
| Signed checker manifest digest | null | null |
| Controlled identity/signature record and digest | null | null |
| Evidence index reference and digest | null | null |
| Independent chronology evidence reference | null | null |

The signatures must be separate, independently attributable records binding the
same immutable JSON bytes, exact method/version, evidence and source anchors.
Controlled identity records may be used only after disclosure policy is confirmed
and authorized reviewers can verify them. Merely filling this table is not proof
of independent approval or chronology. See acceptance.md for rejection rules.

| Observation and verification field | Value |
|---|---|
| Fresh challenge identity / input digest | null |
| Earliest observation boundary timestamp | null |
| Boundary definition, observers and custody/access-log reference | null |
| Evidence both approvals strictly preceded observation | null |
| Acceptance-start time / verifier / recomputed digest | null / null / null |
| Report-issuance time / verifier / recomputed digest | null / null / null |
| Acceptance decision | UNVERIFIED |

An absent boundary does not mean results are unobserved. Missing or equal/late
chronology blocks preapproval. Already-observed challenges cannot be signed
retrospectively: obtain a fresh challenge with independently evidenced custody.
Any changed lock byte invalidates these approvals and needs a new revision and
both approvals; preserve prior records. Re-read the raw digest at acceptance start
and report issuance. Never insert this file's hash or signatures into the JSON.

Performance approval is distinct from the two numerical approvals:

| Required performance field | Chief configuration submission | Zhiwei speed approval path |
|---|---|---|
| Status | UNVERIFIED | UNVERIFIED |
| Named accountable person / signer identity | null | null (path named, actual signer not evidenced) |
| Identity/role authorization record | null | null |
| Timestamp | null | null |
| Approved CPU/RAM/OS/compiler/threads/disk configuration reference and digest | null | null |
| Whole-process measurement evidence reference and digest | null | null |
| Approved seconds threshold | null | null |
| Bound numerical lock digest / revision | null / null | null / null |
| Independent process-tree/exit/readback evidence | null | null |

No prototype wall time sets a product seconds limit. Keep failed-attempt costs.
External reference, GPU, board and disclosure gaps are separately assigned by role
in owners.csv; named persons and evidence remain missing. Product/validation
signatures cannot close performance or external-evidence gaps by implication.

After any signing-record edit regenerate SHA256SUMS over the other four files.
SHA256SUMS excludes itself; signing the JSON outside it avoids a circular preimage.
