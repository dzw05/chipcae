# Offline ECAD trace projection

`screen-trace-real` imports authorized artwork, projects metal and records evidence.
It never starts a thermal solve. All runs keep `eligible=false`, real-board and
`screen_sources` status UNVERIFIED. The runner publishes no executable screening
capability. Copper volume and connectivity still need independent verification,
a threshold ruling where applicable and method-specific dual signoff.

## Build and run

Use a reviewed mainline tree containing `map_traces`. Before linking, check its
review, actual merge commit, mapper header SHA-256 and library origin. The
in-flight mapper branch is a read-only interface reference. Missing development
files or a background target without the mapper stop configuration. No stub
or fallback algorithm is provided.

```sh
cmake -S mesh/background/screen_real_trace -B build/c1218-trace-real -DCHIPCAE_BUILD_TESTS=ON
cmake --build build/c1218-trace-real -j2
ctest --test-dir build/c1218-trace-real --output-on-failure --no-tests=error -R '^screen_trace_real$'
build/c1218-trace-real/screen-trace-real --manifest "$SCREEN_BOARD_MANIFEST" --output build/c1218-trace-real/real
```

Standalone configuration uses the containing repository by default. Set
`CHIPCAE_TRACE_ROOT` to select a compatible checkout and `CMAKE_PREFIX_PATH`
for jsoncons and ECAD dependencies. The source build uses the repository's
Clipper2, static miniz and Expat discovery. An integrating parent can supply
`chipcae_mesh_background`, `chipcae_stack`, `chipcae::geometry_ecad` and
`jsoncons` before `add_subdirectory`. A development package selected by
`chipcae_DIR` must export those targets. Set `CHIPCAE_TRACE_INCLUDE`,
`CHIPCAE_TRACE_IO_INCLUDE` and `CHIPCAE_TRACE_STACK_SCHEMA` to matching
development files if outside the tree. An executable-only package is insufficient.
The build directory records header provenance and the resolved library path
in `mapper-<configuration>.txt`. Retain the linked library's digest with the
build log. The CLI uses POSIX file APIs. The RSS test requires GNU time and Linux procfs.

## Local manifest

[manifest-v1.schema.json](manifest-v1.schema.json) describes a complete request.
The reader additionally checks duplicate keys, references, finite binary64
values and ECAD consistency. [fixtures/generate.py](fixtures/generate.py)
generates synthetic examples. From the repository root, create a fresh one with

```sh
python3 -B - <<'PY'
import json, sys
from pathlib import Path
sys.path.insert(0, "mesh/background/screen_real_trace/fixtures")
import generate
directory = Path("build/c1218-trace-real/example")
data = generate.board(directory, "ring")
(directory / "manifest.json").write_text(json.dumps(data), encoding="utf-8")
PY
```

* Supply one IPC XML file or an ODB++ ZIP as the original. For directory jobs,
  package the job into a single archive and retain its exact bytes. The fixture
  uses sorted member names, fixed ZIP timestamps and stored members. The raw
  layout hash covers the complete original, including archive metadata.
* Resolve file paths against the manifest directory. The board owner supplies
  the authorization document and trusted manifest. The runner checks the
  nonempty document's length and SHA-256 before opening artwork. Human review
  of the authorization's scope remains external. References must name distinct
  files with unique case-sensitive logical names. Keep real inputs and output
  directories outside public source control.
* The two import product names are distinct relative basenames. The reader
  consumes private snapshots of verified bytes and regenerates both products.
  The stack references the polyset by name and digest. Layer order and source
  thickness must agree with the manifest. For planar copper layers the stated
  copper thickness equals the layer thickness. Dielectrics specify zero even
  where a vertical barrel crosses them. Material IDs refer to mapped base or
  inclusion roles. Supply positive constant scalar conductivity for each.
* Preserve layer and connection order. Supply a connection source even for an
  empty list. Imported circular vias match the importer's unique ID, endpoints,
  position, outer diameter, radial wall thickness and barrel metal. Their rings
  stay exclusively in the polyset. Supplemental rings use micrometres on the
  exported DBU lattice and nonzero winding, with reversed winding for holes.
  The mapper unions separate features across inclusive endpoint spans in either
  direction. Unsupported features, unresolved ownership and mixed inclusion
  metals in one layer cannot be silently approximated.
* Grid axes are strictly increasing in metres. Include zero, every stack
  interface and the top in z. The structured cell limit is one million.
  Supported outputs are scalar and diag3. The optional recovery file identifies
  an existing rule and supplies no result field.

## Output and checks

Exit 0 means the projection was written or an identical verified run was
replayed. Exit 77 records missing artwork, authorization or connection evidence
with the responsible party and no projection. Other failures report the field
and reason on stderr. Run directories are immutable. Use a new directory for
changed input. The writer compares prior files and the sealed evidence, retaining
the original timings on replay.

`evidence.json` and `evidence.sha256` bind source references, ordered inputs,
import products, risks, costs and typed little-endian binary files. The six
cell arrays have C shape [ny,nx,nz]. The material table holds three components
per zero-based material ID. Axes and volumes use metres and cubic metres.
Native trace-mapping/1 signatures describe the mapper's own order.

For each structural node, hash the RFC 8785 UTF-8 encoding of
`["trace-<node>","screen-c14n/1",{"depends_on":[...],"data":...}]` with SHA-256.
Layout binds the original digest to source, layers, connection source and
connections. Equivalent binds layout and material-map digests to materials in
UTF-8 ID order and representation. Projection binds equivalent to array shapes,
types, storage order, lengths and digests. Recovery binds projection and rule
digests to an empty object. Absent recovery stays null with a missing record.

The aggregate runs the same CLI for fixtures and negative cases, checks
independent cell and layer integrals and records per-process costs in
`trace-real-costs.jsonl`. The million-cell case measures launch through exit,
including raw artwork, mapping and writing. Report synthetic errors separately
from formal numerical and authorized-board acceptance.

## Integration verification record (2026-12-20)

The resumed branch contains reviewed mapper mainline merge
`c0a8d9224274f29f4c39b844f0bf5038bd33acda` (PR #548).
The merged header SHA-256 is
`817731cd08807b097f5da6c1af35024100985de017dbd404ff403764e5174de4`;
the mapper source SHA-256 is
`9dd04e49f1904b81cbefddc5fe9af8483774c31d1b947280b3db59b2ca1cb84d`.
The earlier missing-header blocker is superseded.

At integration HEAD `0665442a62ce1de091d7585e94c68980a0e3c84f`, Release
standalone and external `add_subdirectory` configurations succeeded with an
explicit jsoncons prefix. The shim-dispatched BF1 build failed during remote
configuration: the worker set `FETCHCONTENT_FULLY_DISCONNECTED=ON` without
providing the miniz target required by `geometry/ecad/CMakeLists.txt`.
No compilation, linking, CTest or performance measurement ran on that worker;
linked-library provenance and all projection assertions remain unverified.
The dependency must be supplied by the build environment before further
verification. This configuration result does not establish functional success.

## 离线配置与实接续验

上段保留首次失败记录。该次派发的选项缺少 `CHIPCAE_ENABLE_ECAD` 与
`CHIPCAE_ENABLE_JSONCONS`。此前只在函数内赋值，读取缓存的构建器无法判断
需要哪些离线包。独立源码配置现在默认将两项写为 `BOOL=ON`。可通过
`CMAKE_PREFIX_PATH` 指定 jsoncons 安装前缀。断网时应另外提供仓库依赖脚本
所需的 miniz、Clipper2 与 Expat 包或对应的 `FETCHCONTENT_SOURCE_DIR_*`
源码目录。父项目已提供目标时直接链接，委托本叶构建依赖时保留父项目设置，
显式关闭所需依赖会使源码配置失败。

在包含上述合入提交的 `543faca0` 上，显式开启两项后，盒子 Release 构建和
原聚合均返回 0，合成功能 55/55。链接命令和 CLI 符号表确认调用
`chipcae::mesh::trace::map_traces`，本次源码构建的
`deps/mesh/background/libchipcae_mesh_background.a` SHA-256 为
`3ba2b642b7f221d6db5c4e182be996934400c028ea4fb492dad17ffaf42d828a`。
库摘要与工具链相关，后续每次聚合在测试日志中另记实际库路径和摘要。

独立积分检查直接读取合成 IPC XML、ODB++ ZIP 中的矩形、孔和层厚，按清单
连接的起止层加入补柱。以原件边界和网格线分区，用有理数逐块累计并集体积，
与输出的逐格体积分数和逐层体积核对。该方法只覆盖这些合成矩形用例。
独立单配置构建目录中的 `./screen-trace-bench` 单独执行同一个百万格合成投影，
记录 GNU time 高水位和进程树 RSS/PSS。测试和跑分均不执行热解。
铜体积、跨层、连通性与真板验收仍为 UNVERIFIED，保留 `eligible=false`。
