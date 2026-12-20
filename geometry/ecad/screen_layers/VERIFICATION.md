# c1218 implementation verification

The previous committed acceptance suite provided the test-first red result:
089049904400f24fc5c623aea75abce7e5c81443, 90/90 cases executed and failed on
NOT_IMPLEMENTED, confirmed by its BF1 receipt in the handoff.

First implementation run (2a0f8d86): configure/build exit 0, Werror Release;
CTest exit 8, 90 executed, 87 passed, 3 failed. Missing layout/equivalent/projection
were masked by downstream dependency diagnostics. No assertion was changed.
Driver wall 0.0106276 s, peak RSS 9994240 bytes, exchange 0 bytes. Input scale:
90 synthetic small-stack/rectangle cases. The correction checks inventory first.

Plan deviations: added private src/internal.hpp for shared leaf error handling;
added OpenSSL Crypto dependency for established SHA-256; added sealed producer
records and axes to the leaf-owned projection for replay. Explicit checked
geometry/resource limits reject excessive arrangements. General polygons and
copper/explicit replacement overlap remain unsupported pending an approved rule.
No existing public interface or out-of-scope repository file changed. No product
compliance, signatures, numerical acceptance or reachability claim.

Local follow-up on 6b04a9d6: all original 90 assertions plus eight archive,
via-permutation, axis and die-overlap checks passed: 98 executed/98 manifest,
0 failed. CTest aggregate 1/1, zero skips/timeouts; driver wall 0.0122829 s,
process peak RSS 9990144 bytes, exchange 0 bytes. Final implementation also
streams sealed file hashes in 64 KiB chunks rather than retaining source bytes.
BF1 final committed-source receipt and measured results are recorded in the
external task log; synthetic verification does not resolve engineering gates.
