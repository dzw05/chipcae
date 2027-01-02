# N3 stored-field reader

The internal `screen_field_reader::v1` library opens B-supplied publication contexts,
returns immutable owned field arrays, and validates selection candidates transactionally.
Call synchronous IO on a worker. `readCells(begin,count)` returns at most 1,048,576 cells;
out-of-range, overflowing and replaced-file reads return empty. `diagnostic()` distinguishes
integrity failure from an empty valid range. Cell order is `((j*nx+i)*nz+k)`; field rows
are joined by explicit CV identity. Returned axes, cells and dies own their memory.

`ReaderWidget::display` is a read-only preview and does not commit selection. Consumers
call `SelectionModel::trySelect` after their own confirmation. Every `queryActive` call
asks the injected B port to revalidate the complete selected binding and session. No submit
operation is exposed by the reader or widget.

`LiveQueryPort::validate` 在 widget 的 GUI 线程同步调用，必须迅速返回，
不得在该调用内执行阻塞 I/O，也不得等待 worker、远端请求或锁而冻结 GUI。
远端证据应由 worker 预先刷新；GUI 与 worker 共享的状态须正确同步，
读取方应使用可立即取得的一致状态。本模块没有实现异步 B 口验证。

Stale live evidence changes the display to
不可用 while separately validated historical arrays remain available. Stored Celsius and
rise summaries are displayed directly, in the C locale with fixed precision; formatting
does not mutate raw doubles, and preserves negative zero.

`loadStoredVtk(context)` validates the same context, snapshots the attachment, then uses
unchanged `ResultSession::open/loadStep`. Its session is created and destroyed on the calling
worker thread and returned VTK data owns its arrays. This opt-in geometry path is separate
from the million-cell table path. The CMake leaf reuses `chipcae_desktop_results` if available,
otherwise compiles the unchanged legacy sources from `CHIPCAE_REPOSITORY_ROOT`.

Attachments are copied in bounded blocks to temporary files under the supplied output
context directory, hashed against trusted B references, and parsed from those snapshots.
The directory must be controlled by the caller and writable. Temporary files are removed
by RAII. Source inode, link count, size and nanosecond modification/change times are checked
before exposing arrays and on subsequent reads. This is a Linux/POSIX internal implementation;
consumers must prevent hostile changes to directory ancestors. HDF soft/external links,
object aliases, external storage and virtual datasets are refused. Arrays require little
endian f8/i8 types, checked dimensions and finite values. Whole field geometry is only
materialized when the VTK adapter is explicitly requested.

The CTest aggregate `screen_desktop_reader` executes 44 cases: non-square, 38 independently
specified rejections, history/live revalidation, stored temperature formatting and million-cell
streaming. A failed prerequisite is a failing assertion, never a skipped case. Validity of
initial selection is required before every transaction test. Release builds retain assertions
through explicit checks, independent of NDEBUG. Werror defaults ON.

其中 `old_session` 与 `stale_field` 两例的拒绝原因来自测试内的 `LivePort` 替身，
不是读取器自身产生的，因此这两例只覆盖控件接线（widget wiring），不算读取器的独立拒绝验证。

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
complete publication bundles and numerical capability remain integration requirements. This suite cannot certify them. In particular,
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
Functional measurements do not establish numerical or publication acceptance.

Implementation deviations from the proposal: the existing tests keep the v1 declarations
in Reader.hpp; SelectionModel and ReaderWidget remain in that header for source compatibility.
Attachment validation and HDF access are private in Reader.cpp rather than separate source
files. The table path reads HDF hyperslabs and retains compact immutable scalar/region arrays
and explicit die CV membership; it does not retain VTK geometry or repeatedly reopen HDF per
cell. This bounds allocation by a checked 10-million-cell implementation limit and the formal
million-cell process RSS gate remains unchanged. The synthetic schema is an internal B-port
projection, not a complete N0 bundle parser; production context translation requires the
same-version N2/N4 interface ruling before integration. Full N0 HMM arrays are unsupported by
this structured-table seam and must not be represented as accepted numerical capability.

See EVIDENCE.md for the per-method missing evidence and conflicts requiring Zhiwei's ruling.
Main-window wiring remains the screen_product_bind card; two-version comparison is excluded.

The VTK fixture generator now emits the format's fixed-width ASCII Type attribute.
The test-first generator used a variable-length Python string, which the unchanged legacy
ResultSession correctly rejects. This encoding correction does not change any independent
axis, cell, identity, diagnostic, temperature or chunk expectation; the aggregate additionally
asserts successful legacy VTK consumption in the existing non-square case.

VTK 适配器在入口复制并冻结 caller context；内部校验对象只持有该副本。
`Reader::open` 与第二次 VTK 快照的摘要检查复用同一份不可变发布证据，
不重新读取可变 caller context；VTK 加载前后检查源文件 stamp。
校验后替换源文件会被拒绝，即使 caller 同时提交新的 publication 摘要。
`screen_field_reader` CTest 用合成输入覆盖正常加载、caller 变更、字节相同替换、
字节不同且 caller 更新摘要四种情形；不提供数值验收或独立评审凭据。
`screen_reader_harness_error` 保留原 harness 错误路径自测。

Apple 时间戳分支使用 `st_mtimespec` / `st_ctimespec`，Linux 分支使用
`st_mtim` / `st_ctim`，均比较秒与纳秒。Mac/AppleClang 当前无实测环境，
编译与测试结论为 UNVERIFIED；Linux 通过不替代该项。

HDF5 1.10 variant (tests/hdf5_110)
----------------------------------
A standalone test project, not part of the parent build, that compiles the unchanged
Reader.cpp, SelectionModel.cpp and ReaderWidget.cpp with an acceptance driver derived at
configure time from tests/reader_tests.cpp (only the legacy ResultSession/VTK load is
removed and reported as not covered), and runs the original run_acceptance.py harness.
Configure fails only if one of the three removed pieces (the two includes and the VTK load
block) no longer matches; every other change to reader_tests.cpp flows into the derived
driver automatically. It never finds VTK. HDF5_ROOT is mandatory and configure fails if
HDF5 resolves (by real path) inside the desktop SDK, or is not 1.10.x. version_guard.cpp
static_asserts the 1.10 headers and, at startup and exit, requires runtime 1.10 and exactly
one mapped HDF5 (libhdf5_serial.so.103) and no VTK; check_linkgraph.py requires the same of
the link graph. The variant links with --allow-shlib-undefined (SDK libcurl/pcre2 symbol
versions), so the tests run with LD_BIND_NOW=1 and check_linkgraph.py fails on any
`ldd -r` undefined symbol; screen_desktop_reader_hdf5_110_undefined_negative proves a
library with a missing symbol is rejected by both. version_guard.cpp and the linkgraph
test also fail unless LD_BIND_NOW=1 is set. The SDK-path check only runs when
CHIPCAE_SDK_PREFIX is set; without it the 1.10 version check is the remaining guard. When
HDF5_110_BUILD_RPATH is ON (default) the resolved HDF5 library directory is added to this
test target's build RUNPATH only, so a private HDF5 prefix needs no LD_LIBRARY_PATH.
Evidence for the promised 1.10 support comes only from running this project against the
real system HDF5 1.10.10 on BF1; the original screen_desktop_reader is unchanged.
