# io

结果写出、结果清单和检查点。

目标格式是 HDF5 / VTKHDF。在关闭 HDF5 依赖时，清单和检查点使用轻量文本占位实现，保证内核在最小配置下也能写出结果索引。

新结果接口和兼容旧接口的区别见下文。

## File SHA-256

Include `chipcae/io/file_sha256.hpp` and use the header-only C++20 API with
`chipcae::io`; it requires no jobmgr linkage or additional dependencies:

```cpp
chipcae::io::FileSha256Error error;
auto result = chipcae::io::file_sha256(path, &error);
if (result) {
    // result->hex: 64 lowercase hexadecimal characters
    // result->bytes: number of bytes actually hashed
}
```

`file_sha256(const std::filesystem::path&, FileSha256Error* = nullptr)` returns
`std::optional<FileSha256>`. It reads through one heap-allocated
`kFileSha256Chunk` (1 MiB) buffer, with fixed-size incremental SHA-256 state.
The digest matches `mesh::sha256` on the same bytes, including empty input.
It uses POSIX `open` with `O_RDONLY | O_CLOEXEC`, retries interrupted opens and
reads, consumes positive short reads, and closes the descriptor once through RAII.

Open or read failures return `std::nullopt` without throwing filesystem
exceptions or returning a partial digest. When supplied, `error` receives
`FileSha256Error::open_failed` or `FileSha256Error::read_failed` on failure;
it is unchanged on success. The pointer can be omitted. Directories fail at
open or read depending on the platform. Ordinary C++ allocation failures may
propagate; the error enum describes file I/O failures only.

The digest and byte count cover bytes actually read until EOF. There is no
snapshot guarantee if another process changes the file concurrently. Hashing
leaves file content unchanged. Application adoption is a separate M3 change;
this API does not change result-file formats or the current pipeline callers.

## Event log scans

`EventLogReader::for_each(seq, next_offset, fn)` visits complete, validated
records in physical file order, including duplicate or decreasing sequence
numbers. Only records with `event.seq >= seq` reach the callback. The callback
borrows its `const Event&` until it returns; copy any data needed afterward.
`read_from` uses this traversal and copies the delivered events into its vector.

When supplied, `next_offset` is both an input cursor and an output cursor. Zero
starts at the beginning; a valid record boundary resumes at the following
record. Unknown boundaries are validated from the beginning; invalid offsets
(including offsets beyond EOF) fall back to zero. File shrinkage invalidates
cached boundaries. In `for_each`, every validated record advances the cursor
before callback delivery, including records filtered out by `seq`. Returning false stops
immediately at that delivered record's end without decoding another record.
Polling at EOF delivers no duplicates, and subsequent appends can be read from
that same cursor. Use increasing `seq` values when polling.

`read_from` publishes its output cursor only on successful return; an exception
leaves the caller's input cursor unchanged. Direct `for_each` calls retain their
progressive cursor updates if a later record or callback throws.

`last_kernel_exit()` scans once from zero and returns the last `KernelExit` in
physical order, or `std::nullopt` if there is none. It matches reverse-searching
`read_from(0)`, including when non-exit records follow the final exit. A missing
file or an empty file yields no events and no exit; a missing file resets an
output cursor to zero. Failure to open an existing file is an error.

All reader methods stop at the valid prefix before an incomplete, oversized,
or CRC-invalid record. Invalid magic and malformed decoded payloads remain hard
errors. Readers leave file bytes and directory entries unchanged, with no
truncation or salvage files. These APIs preserve the frozen CAELOG1 disk format,
CRC, and 64 MiB maximum record body.

The completion scan retains one reusable traversal event plus the last exit
payload, without an event vector or per-record cursor-cache growth. Its
additional storage is bounded by one record's decoding storage and the retained
exit payload, independent of the number of records. Decode/assignment may
create temporary objects; this is not a claim of one simultaneous C++ object.
The stream uses its standard implementation's buffering; no fixed 1 MiB buffer
is configured. `for_each` and `read_from` retain the existing boundary cache
(O(number of validated records)); `read_from` additionally retains its result
vector. Existing cache entries on a reused reader are not part of the
completion scan's additional storage.

The `evscan_completion_scan` test runs its memory and timing acceptance gates
only in the Release configuration. Correctness, cursor, single-pass, and public
API checks run in every configuration, including Debug and RelWithDebInfo.

The job-manager completion caller is migrated separately. That migration must
preserve its full-file-validity check: a returned exit alone does not certify
that the log has no invalid tail.

## O1 results contract

`chipcae::io::ResultsWriter` (`vtkhdf_results.hpp`) accepts rank-local arrays without
MFEM dependencies. Enable `CHIPCAE_ENABLE_HDF5`; MPI support uses `MPI_COMM_WORLD`
when initialized. All ranks call the constructor, `write_step`, and `finalize` in
the same order; provide identical summary metadata on all ranks. The partition
count is the communicator size and stays fixed across steps. Never share a run
directory between concurrent writers. Existing finalized runs are rejected.

Each `<run>/out/step-<n>.vtkhdf` is a PartitionedDataSetCollection with Version
`[2,8]`, fixed ASCII Type attributes, and four indexed blocks in order:
hex, cut, eb_surface, particles. Assembly contains soft links at
volume/hex, volume/cut, boundary/eb_surface, lagrangian/particles, including
empty blocks. The first two blocks are UnstructuredGrid; the last two are
PolyData. `eb_surface` contains embedded-boundary triangles for cut meshes;
`particles` remains empty.

The cut interface accepts polyhedra only: `connectivity` and `offsets` describe
cell point lists; `face_conn` and `face_off` describe outward face
loops; `poly_faces` and `poly_off` describe each cell's faces.
All offsets start at zero and terminate at their connectivity length. Each cell
owns its faces; negative/shared face IDs and mixed hex/polyhedron inputs are
rejected. Callers must supply simple planar outward loops with opposite paired
edges, and verify positive divergence volume against solver truth (the fixture
uses absolute tolerance 1e-12 for a unit cube). vtkCellSizeFilter alone is not a
geometry certificate.

Empty blocks retain typed empty fields, Points/U shape (0,3), and one zero
per rank in counts and offsets. For nonempty geometry-only cut blocks, the
optional T/U schema is omitted consistently on all ranks. Cut always includes
all four face arrays and three face counts; PolyData always includes Vertices, Lines, Polygons, Strips.

Constructor `layer_names` and `material_names` are invariant writer-level tables,
identical on all ranks, emitted as variable-length ASCII string arrays in each
block's FieldData (validated with VTK 9.7.2). For PDC files this reader requires
`UpdateInformation()` followed by explicitly enabling `layer_names` and
`material_names` in `GetFieldDataArraySelection()` before `Update()`. Also call
`SetUseCache(False)`: the 9.7.2 field-array cache otherwise attaches names only
to the first block. This deprecated reader switch is a tested workaround; the
on-disk arrays remain present on every block. As in mesh PR #37, table entry
`id-1` names one-based classification ID `id`. IDs are bounds checked when a
table is supplied; empty tables permit callers without name metadata. No names
are inferred from stackup JSON. The S1 driver explicitly supplies its trilayer
tables; other exporters should supply their own metadata.

`ResultsStep::cut` accepts rank-local points, connectivity/offsets, face_conn /
face_off and poly_faces / poly_off. All offsets start at zero and include the
terminal offset. Connectivity lists the unique points of each cell. Faces are
copied per cell, with outward winding and nonnegative face IDs. Types are 42;
all face arrays and the three face counts are int64. Empty partitions retain
all datasets, including offsets `[0]` and zero-length CellData.
Cut metadata layer_id/material_id/cell_kind is int32, elem_gid is int64 and
volume is float64. T and U are optional on cut, with the same names and types
as hex and a matching schema across nonempty ranks. Invalid lengths fail
collectively before writing. A geometry-only cut block omits both point fields.

The caller partitions the preparation mesh and builds rank-local point IDs.
`CutOptions::export_polyhedra` enables host `CutPolyhedra`; the solver evaluates
fields using each point's `point_parent_elem` and interleaved reference
`point_xi`. The mutable kernel overload remaps parent local IDs after removal.
Layer IDs are one-based first-occurrence order of layer names in the source
attribute table; material IDs come directly from the parent attribute record.
Retained voids have no clipped solid and do not export an empty polyhedron.
`ResultsStep::cut_as_hex` writes the caller-supplied parent hexes, retaining
cell_kind=1, and leaves cut empty. Otherwise all kind-1 parent cells are removed
from hex. Hex points are retained to preserve supplied field indexing.

This extends PR #35's writer; S2 must use `io::ResultsWriter`. The separate
`mesh/background/vtkhdf_writer.*` API remains a mesh preview writer.

`CutPolyhedra` host interface (no device-view changes):

| Fields | Type / layout |
|---|---|
| points, point_xi | Real, interleaved xyz |
| point_parent_elem | Local, source parent local element per point |
| face_conn, face_off | Index, local point rings and CSR offsets |
| poly_faces, poly_off | Index, local face IDs and CSR offsets |
| parent_elem_gid | Index, parent global identity per cell |
| body, layer_id, material_id, cell_kind | Local (int32), per cell |
| volume, volfrac_ref | Real, signed-divergence volume and existing sub_volfrac |

Vertex canonicalization is local to each cell, using Euclidean distance with
physical snap `max(snap_phi, 32*epsilon*max(cell dimensions))`. Faces smaller
than snap squared are discarded; fewer than four faces or nonpositive signed
volume is not exported. Existing quadrature and sub_volfrac remain unchanged.
Point IDs never refer to the background node array. Faces are never shared.

Coordinates, T and U are float64 SI arrays. U has three interleaved components;
the solver supplies the exact eight Q2 vertex values (edge/face/interior DOFs
are omitted). T is scalar Kelvin. Cell layer_id/material_id/cell_kind are int32;
optional elem_gid is int64 (dense Morton column index times global nz plus k).
Connectivity is int64 and rank-local, VTK_HEXAHEDRON order. Counts contain one
entry per rank; concatenated Offsets restart at zero for every partition,
including empty partitions. Point/field lengths and IDs are checked collectively.

Parallel HDF5 uses MPI-IO and collective dataset writes; empty rank selections
use H5Sselect_none. With serial HDF5, MPI_Gatherv collects each array on rank 0,
which writes the same partition layout. This fallback costs rank 0 memory
proportional to global output size; MPI byte counts are bounded by INT_MAX.

`finalize()` writes `manifest.json.tmp` in the run directory, closes it, then
renames it to `manifest.json`. Existing readers see a complete old or new
manifest. Steps are published only after their HDF5 temporary files close and
rename successfully. The manifest uses `chipcae.results/1.0`, units SI, relative
step paths, field descriptors, four blocks, stackup.json, and summary entries.
The input chipcae.stack 0.2 JSON is copied verbatim as stackup.json; the caller
must validate it against schema/stack-0.2.schema.json. The legacy ResultManifest
and ResultWriter APIs remain available unchanged.
Step VTKHDF files omit HDF5 object timestamps and are byte-identical for identical input.

Every published step requires solver summaries warpage_pv (m), T_max (K), and
U_mag_max (m). warpage_pv must come from the solver's full Q2 field with the
best-fit plane removed; it cannot be reconstructed faithfully from this vertex
output. sigma_vm is reserved in the manifest and absent from step data.

Specification: https://docs.vtk.org/en/latest/vtk_file_formats/vtkhdf_file_format/vtkhdf_specifications.html
The target reader baseline is VTK 9.7.2 with independent outward faces.
Manifest field descriptors include exact dtype strings; `partitions.per_step`
lists the communicator size for each step, with `solver_fixed_per_run=true`.
The `result_summary` readback tool requires a `partitions` object; absence fails
with exit code 14 (`INPUT_INVALID`), reporting `partitions: required object`.
An explicit null retains `partitions: expected object` with the same exit code.
It validates these fields and cross-checks the selected step's `per_step` value
against its VTKHDF partition array lengths.
When present, `CellData/copper_fraction` (cells,) and
`CellData/conductivity_diag` (cells,3) in hex, cut, and eb_surface must have the
specified shapes, float64 dtype, and finite values; validation failure exits 14,
and absent fields are skipped.
The keys remain schema_version, steps[].n, fields[].location/components and
U_mag_max; aliases are not emitted. After `set_mesh` is called, `finalize` emits
`mesh` with exactly five JSON integer keys (`nx0`, `ny0`, `L`, `padded_cells`,
`nz`) and the string `mesh_sha256`. Without a call to `set_mesh`, `mesh` is
omitted.

`add_summary` accepts an optional method string. S1 warpage_pv uses exactly:
`top surface (z=max) Q2 nodes; least-squares plane w=a+bx+cy removed; PV=max-min residual`.

`CHIPCAE_RESULTS_FAULT_INJECTION` defaults OFF. Only builds with both this
option and `CHIPCAE_BUILD_TESTS=ON` compile the CHIPCAE_RESULTS_FAIL and
CHIPCAE_RESULTS_FAIL_RANK reads and fault behavior. Production builds ignore
both variables. CI explicitly enables the option for results fault tests;
ordinary test builds keep it off and check that variables have no effect.

### Generate S1 (binary output stays outside git)

```bash
source /workspace/prototypes/p1-mfem-thinlayer/env.sh
cmake -S . -B /workspace/build-o1 -DCHIPCAE_ENABLE_HDF5=ON \
  -DCHIPCAE_ENABLE_MPI=ON -DHDF5_ROOT=/workspace/hdf5-mpi
cmake --build /workspace/build-o1 -j4
NP=2 S1_RUN=/workspace/samples/s1b O1_BUILD=/workspace/build-o1 tools/samples/make_s1.sh
# Optional: NP=2 S1_RUN=/workspace/samples/s1b-np2 tools/samples/make_s1.sh
```

The script copies P1 source into a disposable directory, applies the committed
p1-export.patch there, builds CPU MFEM, and solves the uncut trilayer at p=2,
n=8, nz=1 per layer, dT=-100 K. It exports exact vertex DOFs and the original
Q2 best-fit-plane top-surface PV. The S1 reference temperature is 293.15 K,
so output T=193.15 K. U_mag_max is the maximum norm over Q2 element nodes.
The patch exports stackup.json from the same solver layer definitions, using
chipcae.stack 0.2; s1.stack.json is the equivalent checked-in test fixture. Output defaults to /workspace/samples/s1b/;
the script refuses to overwrite an existing path. For root OpenMPI execution
set OMPI_ALLOW_RUN_AS_ROOT=1 and OMPI_ALLOW_RUN_AS_ROOT_CONFIRM=1 as required
by the local MPI installation.

CTest runs independent h5py structure/dtype/empty-partition/manifest checks,
and vtkHDFReader checks when Python vtk is installed (`pip install h5py vtk`).
Missing optional Python packages are reported as skipped readback checks.

## 产品运行统计

`chipcae-solve` 在运行目录发布可选的 `io_stats.json`，供普通消费者读取 I/O
统计。它采用固定 schema `chipcae.io_stats/1.0`，包含下表八个字段（schema
加七项统计）。消费者只需读取文件，无需初始化 MPI 或调用集体写 API。

### 字段与统计口径

表中源码路径均相对仓库根目录。`IoStats` 指
`io/include/chipcae/io/vtkhdf_results.hpp` 中的 `ResultsWriter::IoStats`；
`reduce_io_stats` 和 `format_io_stats_json` 均在 `io/src/io_stats_export.cpp`，
其声明和导出结构在 `io/include/chipcae/io/io_stats_export.hpp`。

| 字段 | 类型、单位及含义 | 源码依据 |
| --- | --- | --- |
| `schema` | 字符串，固定为 `chipcae.io_stats/1.0`。 | `io/src/io_stats_export.cpp`：`format_io_stats_json` |
| `ranks` | 整数，参与统计的 rank 数；单进程为 1。 | `io/src/io_stats_export.cpp`：`reduce_io_stats`、`format_io_stats_json` |
| `write_step_seconds` | 秒，每个 rank 在此写者生命周期内成功 `write_step()` 的耗时累计，再取各 rank 最大值。 | `io/include/chipcae/io/vtkhdf_results.hpp`：`IoStats`；`io/src/io_stats_export.cpp`：`reduce_io_stats` |
| `finalize_seconds` | 秒，每个 rank 最近一次成功 `finalize()` 的耗时，再取各 rank 最大值；不是累计值。 | `io/include/chipcae/io/vtkhdf_results.hpp`：`IoStats`；`io/src/io_stats_export.cpp`：`reduce_io_stats` |
| `last_write_step_seconds` | 秒，每个 rank 最近一次成功 `write_step()` 的耗时，再取各 rank 最大值。 | `io/include/chipcae/io/vtkhdf_results.hpp`：`IoStats`；`io/src/io_stats_export.cpp`：`reduce_io_stats` |
| `write_step_count` | 整数，成功写步调用次数，取 rank 0 的值；rank 间不一致时告警。 | `io/include/chipcae/io/vtkhdf_results.hpp`：`IoStats`；`io/src/io_stats_export.cpp`：`reduce_io_stats` |
| `bytes_written` | 整数字节数，成功写步文件大小累计，加最近一次成功发布的 manifest 大小；各 rank 正常相同，规约实现取最大值，不一致时告警。 | `io/include/chipcae/io/vtkhdf_results.hpp`：`IoStats`；`io/src/io_stats_export.cpp`：`reduce_io_stats` |
| `peak_rss_bytes` | 整数字节数，成功 finalize 时采集的整个进程峰值 RSS，再取各 rank 最大值；不是 I/O 增量内存，也不是各进程内存总和。 | `io/include/chipcae/io/vtkhdf_results.hpp`：`IoStats`；`io/src/io_stats_export.cpp`：`reduce_io_stats` |

本地统计的成功调用更新点是 `io/src/vtkhdf_results.cpp`：
`ResultsWriter::write_step` 在约 892–900 行更新字节、累计耗时、最近耗时及次数；
`ResultsWriter::finalize` 在约 1036–1041 行更新最新 manifest 字节、进程峰值 RSS
和最近 finalize 耗时。`ResultsWriter::set_mesh`（约 264 行）内部也调用
`finalize()`，因此也会更新 finalize 统计；后续成功 finalize 会覆盖该次耗时。

`bytes_written` 不乘 `ranks`，不等于整个运行目录的大小；它不包含
`io_stats.json`、`stackup.json`、事件文件或日志，也不累计多次发布的旧 manifest。
三项时间各自独立取最大值，可能来自不同 rank；不能据此推导精确求解耗时或
整体运行耗时。进程峰值 RSS 也不能直接当作结果写出的额外内存。

### 产品发布位置与结果判断

以下三处都依次执行写步、添加摘要、成功 `finalize()`，随后调用
`write_io_stats_json(output, writer.io_stats())`：

| 产品族 | 仓库相对源码位置（finalize → 导出） |
| --- | --- |
| `fem_vem` | `apps/chipcae-solve/src/fvm_pipeline.cpp:1220` → `:1221` |
| `fvm` | `apps/chipcae-solve/src/fvm_pipeline.cpp:1306` → `:1307` |
| `fem` | `apps/chipcae-solve/src/pipeline.cpp:1400` → `:1401` |

所有参与 rank 都调用辅助函数；已初始化的多 rank `MPI_COMM_WORLD` 上该函数为
集体调用。仅 rank 0 在运行目录写 `io_stats.json.tmp`，关闭临时文件后通过
rename 发布 `io_stats.json`（`io/src/io_stats_export.cpp` 的 `publish`、
`write_io_stats_json`）。三个产品调用点都仅由 rank 0 打印规约或发布告警。
普通消费者直接打开最终的 `io_stats.json`，不要调用这些写出接口。

导出失败只在这些调用点告警，不改变该处求解退出逻辑；随后仍继续
`OutputAvailable` 结果通知、completed 状态和 `KernelExit` 完成事件。
这并不承诺后续通知、哈希等操作不会另行失败。

`io_stats.json` 不进入 manifest。缺失统计或存在统计，都不足以单独判定求解成功
或失败。应结合进程退出码、完成/错误事件、manifest 引用的结果文件和正常读回
检查判断；manifest 存在本身也不充分，因为 `set_mesh()` 可以在物理求解之前
发布尚无结果步的 manifest。

### Python 标准库读取示例

将代码保存为自己的消费者脚本，例如 `read_io_stats.py`，通过
`python3 read_io_stats.py <既有运行目录>` 指定目录。代码只打开该目录下的
`io_stats.json`，不遍历目录、不写文件、不启动求解，也不初始化 MPI。
它先验证结构与 schema，再检查字段，最后打印七项统计及单位；失败时不补零。
数值检查沿用冻结 1.0 checker 的类型、有限非负、rank 下限及时间关系规则；
其中 `1e-12` 是既有规则，不是新增容差或性能门。

```python
import argparse
import json
import math
from pathlib import Path
import sys

SCHEMA = "chipcae.io_stats/1.0"
FIELDS = {
    "ranks": (int, "个 rank"),
    "write_step_seconds": (float, "秒"),
    "finalize_seconds": (float, "秒"),
    "last_write_step_seconds": (float, "秒"),
    "write_step_count": (int, "次成功写步"),
    "bytes_written": (int, "字节"),
    "peak_rss_bytes": (int, "字节"),
}


def fail(message):
    print(message, file=sys.stderr)
    return 1


def main():
    parser = argparse.ArgumentParser(description="读取既有运行目录的 I/O 统计")
    parser.add_argument("run_dir", type=Path, help="用户指定的既有运行目录")
    args = parser.parse_args()
    path = args.run_dir / "io_stats.json"
    try:
        text = path.read_text(encoding="utf-8")
    except FileNotFoundError:
        return fail(f"缺失文件：{path}；请确认目录、版本及最终发布点，并另查求解结果")
    except UnicodeDecodeError as exc:
        return fail(f"UTF-8 编码错误：{path}；字节位置 {exc.start}：{exc.reason}")
    except OSError as exc:
        return fail(f"无法读取文件：{path}；{exc}")
    if not text.strip():
        return fail(f"空文件或仅空白：{path}；不属于正常完整发布，请保留原文件排查")
    try:
        data = json.loads(text)
    except json.JSONDecodeError as exc:
        return fail(f"坏 JSON：{path}；行 {exc.lineno}，列 {exc.colno}：{exc.msg}")
    if not isinstance(data, dict):
        return fail("顶层必须是 JSON 对象")
    if "schema" not in data:
        return fail("缺少字段：schema")
    if data["schema"] != SCHEMA:
        return fail(f"未知 schema：{data['schema']!r}；停止按 {SCHEMA} 解释")
    missing = sorted(set(FIELDS) - set(data))
    if missing:
        return fail("缺少字段：" + ", ".join(missing))
    extra = sorted(set(data) - (set(FIELDS) | {"schema"}))
    if extra:
        return fail("1.0 未知字段：" + ", ".join(extra))
    for key, (kind, unit) in FIELDS.items():
        value = data[key]
        if isinstance(value, bool):
            return fail(f"非法字段 {key}：布尔值不能作为数值")
        if kind is int and not isinstance(value, int):
            return fail(f"非法字段 {key}：需要整数")
        if kind is float and not isinstance(value, (int, float)):
            return fail(f"非法字段 {key}：需要数值")
        try:
            finite = math.isfinite(value)
        except OverflowError:
            return fail(f"非法字段 {key}：数值超出有限性检查范围")
        if not finite or value < 0:
            return fail(f"非法字段 {key}：需要有限非负数值")
    if data["ranks"] < 1:
        return fail("非法字段 ranks：至少为 1")
    if (data["write_step_count"] > 0 and
            data["last_write_step_seconds"] > data["write_step_seconds"] + 1e-12):
        return fail("非法时间关系：last_write_step_seconds 超过 write_step_seconds + 1e-12")
    for key, (kind, unit) in FIELDS.items():
        print(f"{key}: {data[key]} {unit}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
```

合成示例（仅用于说明格式，非实测数据）：

```json
{"schema": "chipcae.io_stats/1.0", "ranks": 2, "write_step_seconds": 0.25, "finalize_seconds": 0.02, "last_write_step_seconds": 0.25, "write_step_count": 1, "bytes_written": 4096, "peak_rss_bytes": 1048576}
```

合成示例的打印结果（非实测）：

```text
ranks: 2 个 rank
write_step_seconds: 0.25 秒
finalize_seconds: 0.02 秒
last_write_step_seconds: 0.25 秒
write_step_count: 1 次成功写步
bytes_written: 4096 字节
peak_rss_bytes: 1048576 字节
```

### 故障排查

| 情况 | 消费者诊断与排查动作 |
| --- | --- |
| 缺文件 | 确认传入目录、生产该目录的产品版本，以及是否已到达最终统计发布点；检查 rank 0 标准错误中的发布告警。另行核实退出码、事件及结果读回，不把缺统计当作求解结论。 |
| 空文件或仅空白 | 不属于正常完整发布。保留原文件，检查复制、截断、外部改写及发布告警；不要自动填入空对象或零值。 |
| 坏 JSON / 编码错误 | 报告 JSON 行列或 UTF-8 错误字节位置，检查文件来源及传输完整性；不自动修复原文件。其他读取错误单独报告路径与系统错误。 |
| 未知 schema | 报告实际值，查对应生产版本或更新消费者；停止按 1.0 解释，不强行套用字段语义。 |
| 缺字段 / 非法字段 | 明确报告字段名；缺失值保持未知，不补零、不猜测。完整性检查通过也不等于求解通过。 |

产品发布失败的固定告警前缀为（末尾包含一个空格）：
`chipcae-solve: warning: io_stats.json export failed: `。
其后为辅助函数返回的错误；未能提供错误详情时使用 `error details unavailable`。
以下是 `io/src/io_stats_export.cpp` 中 `publish` 的固定错误原文：

| 错误原文 | 排查方向 |
| --- | --- |
| `io_stats.json: cannot open temporary file` | 检查运行目录权限、临时路径是否被目录等对象占用。 |
| `io_stats.json: cannot write temporary file` | 检查磁盘空间、配额和文件系统写入错误。 |
| `io_stats.json: cannot close temporary file` | 检查关闭时报告的写入错误及存储状态。 |
| `io_stats.json: cannot publish temporary file: ` | 此固定前缀末尾有空格，后接系统错误消息；检查 rename 的源、目标及目录状态。 |

规约不一致时的告警正文分别为
`io_stats.json write_step_count differs across ranks; using rank 0` 和
`io_stats.json bytes_written differs across ranks; using maximum`，产品在前面加
`chipcae-solve: warning: `。它们说明统计输入存在不一致，应核对生产端各 rank
调用；不要将字节再按 rank 求和。排查期间保留原始文件与标准错误记录。
