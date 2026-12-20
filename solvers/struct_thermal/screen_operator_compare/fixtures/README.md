# Synthetic operator comparison

This is a single-threaded POSIX benchmark launcher. Each row starts a new child
before any OpenMP or Kokkos initialization. The child owns one two-thread
Kokkos OpenMP runtime. Call the comparison library only from this kind of
launcher, before starting application threads. GPU and product dispatch are
outside this benchmark.

## Dependencies and pin

Use CMake 3.28+, C++20, a Kokkos 4.3+ installation with OpenMP as the default
execution space, jsoncons and Python 3.9+ for the tests. SHA-256 reuses the
same-repository jobmgr streaming implementation; OpenSSL is not required.
Set `CMAKE_PREFIX_PATH` or the package roots as needed. Point `SCREEN_N1_ROOT`
(cache or environment) at a separate repository or unpacked source archive of
`92e746865b3e2c20deb7103811c7f833940211ad`. This timing revision adds
hierarchy and ELL7 instrumentation to the I25 checker reference
`32c09f2b7d41744d7aa95f3cb7c1c9607604b196`. It is an experimental dependency.
It has no product signoff.

The leaf can also find an adjacent `chipcae-struct-thermal` checkout and
`deps/{kokkos,jsoncons}`. For standalone toolchain pools configured with
`CMAKE_PREFIX_PATH=<pool>/<family>/<build>/prefix`, it looks for compiler
installations in `<pool>/*-gcc<major>/prefix` and the pinned archive in
`<pool>/../stage-92e74686-*/src`. It checks source and header hashes at
configure time and tracks them as configure dependencies. No download occurs.
An existing `chipcae::struct_thermal` target in its native source directory
takes precedence. An imported target explicitly supplied by a parent must
export target properties
`CHIPCAE_N1_REVISION` (full timing commit) and `CHIPCAE_N1_PRIVATE_DIR`
(pinned private headers) and link the private symbols. The leaf does not
automatically discover a `ChipcaeStructThermal` package; otherwise it builds
the three pinned N1 source files in place.

## Reproduce

Run these commands from the repository root with the dependencies above.

```sh
leaf=solvers/struct_thermal/screen_operator_compare
out=build/c1218-ls-operators
cmake -S "$leaf" -B "$out" -DCHIPCAE_BUILD_TESTS=ON
cmake --build "$out" -j2
ctest --test-dir "$out" --output-on-failure --no-tests=error -j2 -R '^screen_ls_operators$'
python3 -B "$leaf/fixtures/generate.py" "$out/cases.hpp" "$out/synthetic.json"
"$out/screen_compare" --input "$out/synthetic.json" --cells 50000 --scenario multi_rhs --output "$out/example"
```

Use a fresh output directory for each CLI run. The benchmark refuses
overwrites. The controlled input is synthetic screen-case/1. It accepts
scalar and diag3 materials, full-layer rectangular blocks and die replacements,
and bottom, ambient and reference at the same temperature. The fixture's
synthetic/1 digests bind compact JSON of the materials, block list and
`"cv-cell/1"` in the generator's key order. No external mapping is verified.
Negative background power is rejected without clamping. The original
power-rule tolerance is unresolved.

The CLI supports 5000, 50000 and 100000 cells. It keeps all material and die
interfaces, then divides the longest intervals at 9/16 until reaching
20×25×10, 50×100×10 or 100×100×10. It rejects too many mandatory cuts.
The C++ acceptance workload uses its own piecewise perturbed axes and
hand-specified tensors. Both paths preserve off-grid source edges and probe
basis, constant, alternating and cancellation-sensitive fields. The
handwritten two-cell and permutation references live in vectors.hpp.

## Measurements

* `cold` prepares and solves once. `multi_rhs` keeps the fine grid and
  conductances for full and half power. `reassemble` builds the full problem
  twice at full power. Every solve starts with zero rise.
* `setup_s` includes translation and assembly. `solve_inclusive_s` includes
  RHS scaling, the hierarchy rebuild (`pc_s`) and, for sparse, the native
  ELL7 rebuild (`sparse_build_s`) on every PCG call. These sub-times overlap
  the solve. `apply_s` counts the four separate fenced probes on the prepared
  representation. The preconditioner always uses the native shared stencil.
* `audit_s` includes native collection, heat audit and independent replay.
  Row wall time includes fork, initialization, teardown, binary exchange
  and comparison to sparse where applicable. Overall wall time includes
  validation and report review, excluding CLI input and output. Worker RSS
  includes inherited pages. Parent peak RSS is separate. Exchange bytes
  count the private unlinked stream, excluding fork-shared input.
* The output contains the original input, a JSON report and raw little-endian
  f8 fields addressed by filename and SHA-256. CV order is
  `(j*nx+i)*nz+k`. Conductances store only internal positive faces, with
  the two z boundary arrays in `j*nx+i` order. Outward powers have six
  entries per CV in xmin, xmax, ymin, ymax, zmin, zmax order.
* Differences store the unrounded maximum absolute error and L2 norm of
  the difference divided by the baseline norm. Zero denominators have a
  flag and null ratio; only an exactly zero absolute difference passes in that
  case. For each matched operator pair the relative Ax norm must be <=1e-12;
  a violation makes the report FAIL and the CLI exit nonzero. Passing Ax does
  not certify the method. Native exit, fresh
  residual, compensated original rows, ordinary rows, geometry replay and
  signed balances remain distinct. A known violation fails. Missing method
  signatures keep results UNVERIFIED and dispatch disabled. No tuning or
  complete-chain resource claim follows from these synthetic measurements.
