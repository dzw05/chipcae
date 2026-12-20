# N3 reader acceptance (TEST-FIRST)

This leaf contains automated tests and compilation stubs only. `Reader::open` returns
`UNIMPLEMENTED`; selection, chunks and the QLabel display have no reader implementation.
No legacy interface or production behavior is changed. Replace the stub bodies with the
reader during the implementation pass; the expected vectors must remain independent.

The single CTest `screen_desktop_reader` executes 42 cases: non-square, 38 independently
specified rejections, history/live revalidation, stored temperature formatting and million-cell
streaming. A failed prerequisite is a failing assertion, never a skipped case. Validity of
initial selection is required before every transaction test. Release builds retain assertions
through explicit checks, independent of NDEBUG. Werror defaults ON.

`fixtures/reader-non-square.json` freezes all 24 index/value/region rows and every axis bit.
Axes originate from the frozen non-square input example; values are synthetic 300+c/4 K.
The million-cell input freezes 16 half-open ranges, a 24-value bit period and formatting text.
Only generator parameters and small expectations use JSON; bulk arrays use HDF5. Field rows
are reversed relative to CV rows. Die-A and die-a intentionally differ in case; the latter has
zero input power and retains geometry. Rejection reasons are exact **internal adapter**
expectations; they do not add protocol error codes, keys or frozen reason strings.

`tests/fixture_model.py` independently constructs the restricted synthetic signature
preimages with the screen-c14n/1 wrapper and finite ASCII-key canonicalization. Expected
signature literals are committed in the fixture descriptors before reader execution. The
runtime generator never reads reader output or writes expected vectors. It refreshes raw
transport digests after semantic mutations, so deeper validation is exercised separately
from transport corruption. Session identity lives in the injected publication/live-port
context and is never written into attachments.

These are internal B-port test vectors, not publishable N0 receipts: publication evidence
is injected, model preimages include only the portions consumed by the table/display seam,
and numerical equation/lock evidence is not fabricated. Real N2/N4 same-version linkage,
complete publication bundles, numerical capability and the existing ResultSession worker
adapter remain integration requirements. This suite cannot certify them. In particular,
no executable capability, numerical acceptance or screen_sources success is implied.
Both method checklists remain UNVERIFIED; eligible remains false. Contract references:
I25@n0-thermal-method/3.2, final 2026-12-20 09:16 signoff; audit-data sections 1,2,5.2;
protocol section 3; contract sections 2.1,2.2,4,5. Missing evidence and conflicts from the
structural and HMM screen-checks checklists require Zhiwei's ruling and independent dual
signatures before numerical acceptance; synthetic UI/IO checks do not resolve them.

Required dependencies are Qt6 Core/Widgets, VTK CommonCore/CommonDataModel/IOHDF, HDF5 C,
and a Python interpreter with h5py/numpy. Supply their installation prefixes through
CMAKE_PREFIX_PATH or CHIPCAE_SDK_PREFIX (also accepted from the environment); no machine
paths are committed. Missing dependencies fail configuration.

```sh
cmake -S desktop/screen_field_reader -B build/c1218-desktop-reader -DCHIPCAE_BUILD_TESTS=ON
cmake --build build/c1218-desktop-reader -j2
ctest --test-dir build/c1218-desktop-reader --output-on-failure --no-tests=error -R '^screen_desktop_reader$'
```

A parent project may enable testing and use add_subdirectory on this leaf. All generated
attachments, reader logs and report.json are confined to the leaf binary directory. The
report retains wall time, total fixture bytes, reader whole-process peak RSS, generator
RSS and actual returned-array exchange bytes even on assertion failure. The formal RSS
gate is <=1,000,000,000 bytes; a missing reader metrics file also fails the aggregate.
Synthetic red measurements cannot establish the performance of the unimplemented path.
