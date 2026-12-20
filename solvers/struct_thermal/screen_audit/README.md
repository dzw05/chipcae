# Structured solve audit evidence

This independent C++20 leaf provides versioned, borrowed production views,
production-row replay, independent half-cell and two-sided face recovery,
source-intersection callbacks, typed chunked HDF5 sinks, original-precision
recovery mirrors and logical-byte SHA-256 manifests. The library does not solve
another thermal system or assemble a CSR. References: I25@3.2, audit-data
sections 2–5.2, checker-lock and the 09:14 ruling.

`v1.hpp` contains the small arithmetic/structural operations.
`structured_v1.hpp` contains the structured production view, streaming sink,
source records and explicit prototype adapter. The adapter accepts only the
specified 32c09f2b producer and prototype ijk order; positive top gz moves into
the boundary table, and all absent-neighbour G entries become zero. Bottom
conductance is supplied separately. Actual mg/order originals are explicitly
missing from that producer Result; the adapter never invents them.

The sink creates files exclusively, propagates callback/HDF5 errors and retains
partial files. The small binary64 roundtrip operation accepts an identical
existing artifact after bounded bitwise readback; conflicting content is never
overwritten. Raw arrays carry explicit little-endian dtype, shape and borrowed
bytes; referenced mg originals must be supplied. Recovery values evaluated above
binary64 retain 96-byte ASCII hexadecimal mirrors. Source geometry moments and
actual injected load moments remain separate.

`write_audit` writes diagnostic audit columns, actual order/mg text, binding
metadata and available original arrays. It is not a complete screen transaction:
source originals must be supplied through the typed source records/raw columns;
field/model/receipt publication and external method-lock authentication belong
to the product integration. A diagnostic file alone is not an accepted
`screen-audit/1` attachment. Eligibility stays false, with explicit UNVERIFIED
provenance owned by Zhiwei. No signed numerical tolerance or engineering PASS is
claimed. Real production integration requires an accepted merged producer SHA
and a versioned original-data delivery point, outside this leaf's file scope.

Configure independently or use `add_subdirectory`. HDF5 C, OpenSSL Crypto and
jsoncons headers are required. Supply `JSONCONS_INCLUDE_DIR` for an installed
header package, or `CHIPCAE_REPOSITORY_ROOT` for the repository's existing
headers; no upstream code is copied. With tests enabled, Python with h5py/numpy
is required and configuration fails if unavailable.

```sh
cmake -S solvers/struct_thermal/screen_audit -B build/c1218-solve-audit -DCMAKE_BUILD_TYPE=Release -DCHIPCAE_BUILD_TESTS=ON
cmake --build build/c1218-solve-audit -j2
ctest --test-dir build/c1218-solve-audit --output-on-failure --no-tests=error
```

The one registered CTest is `screen_solve_audit` (120 seconds). All original 95
assertions remain; a 96th case independently reads a structured streaming
fixture, including the higher-precision mirrors. Tiny JSON requests belong only
to the compiled test bridge; production arrays use typed borrowed views.
`screen_audit_bench nx ny nz output.h5` exercises the same library, checks
constant-field recovery, callback failure propagation, source moments,
prototype boundary adaptation and a canonical digest known vector. It reports
wall time, input cells, faces, RSS and file bytes; its small synthetic workload
does not establish the full-process million-cell resource gate.

Implementation deviations from the initial plan: related small routines are
consolidated in `v1.cpp`; production streaming has a separate `structured.cpp`
and `write_audit.cpp`; the existing Python aggregate is retained instead of
replacing it with a second C++ aggregate. Actual producer originals and external
dual method signatures remain explicit integration requirements. Complete
screen artifact publication is not implemented by this evidence-only leaf.
