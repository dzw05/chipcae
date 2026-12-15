# D01 Linux 桌面引导

独立 CMake ≥3.20 / C++20 / AUTOMOC 工程，不接入根构建。默认启用
`CHIPCAE_BUILD_TESTS`。输出、PNG、CTest 日志均在调用者构建目录。

```bash
micromamba create -p <prefix> --file desktop/env/desktop-linux.lock.yml
export CMAKE_PREFIX_PATH="<prefix>"
export PATH="$CMAKE_PREFIX_PATH/bin:$PATH"
cmake -S desktop -B build-desktop -G Ninja -DCMAKE_PREFIX_PATH="$CMAKE_PREFIX_PATH"
cmake --build build-desktop --parallel 2
QT_QPA_PLATFORM=offscreen ctest --test-dir build-desktop --no-tests=error --output-on-failure
# 有 Mesa EGL ICD 时（本机常见）：无 DISPLAY 的离屏 EGL
env -u DISPLAY QT_QPA_PLATFORM=offscreen VTK_DEFAULT_OPENGL_WINDOW=vtkEGLRenderWindow \
  ctest --test-dir build-desktop --no-tests=error -R 'desktop_.*(window|render|capture|chart)' --output-on-failure
# GitHub ubuntu-latest 无 /dev/dri，vtkEGLRenderWindow 无法初始化设备。
# Desktop job 用 Xvfb + Mesa llvmpipe + vtkXOpenGLRenderWindow 做真实软件渲染，不算 skip。
xvfb-run -a env LIBGL_ALWAYS_SOFTWARE=1 VTK_DEFAULT_OPENGL_WINDOW=vtkXOpenGLRenderWindow \
  ctest --test-dir build-desktop --no-tests=error --output-on-failure -R desktop_render_smoke
# 真正嵌入 Qt OpenGL：在 X11 桌面运行，或用 Xvfb/Mesa
QT_QPA_PLATFORM=xcb xvfb-run -a build-desktop/desktop_window_smoke --present
build-desktop/chipcae-desktop
```

Qt offscreen 测试只构造真实 MainWindow/QVTK 控件并运行事件循环，不显示控件；
它不证明 Qt OpenGL 可用。独立 render 测试按 `VTK_DEFAULT_OPENGL_WINDOW`
选择 `vtkEGLRenderWindow`（默认，无 DISPLAY）或 `vtkXOpenGLRenderWindow`
（CI / Xvfb），渲染几何并重读 `desktop-render.png`，检查 320×240 和非恒定像素。
先查 SupportsOpenGL 再 Render，避免 EGL 初始化失败后段错误；GL 失败不跳过。
`--present` 为额外 X11 嵌入冒烟；手工旋转/缩放仍需有交互桌面的人复核。

## SDK 锁与探测

安装时将上面的 <prefix> 替换为所选目录。
`env/desktop-linux.lock.yml` 是原生 environment YAML，来自
`micromamba env export -p <prefix>`，移除了本机 name/prefix。
channels 为 conda-forge，dependencies 逐包固定 `name=version=build`，
适用于 linux-64，不包含 jsoncons conda 包。使用 YAML 是为了兼容 micromamba
对 .yml 扩展名的解析；包 URL 和 SHA256 另存于 sdk.json。
通过 PATH 选择 SDK 编译器，通过 CMAKE_PREFIX_PATH 查找包；也可传
`-DCHIPCAE_SDK_PREFIX=<prefix>` 或同名环境变量指定包查找前缀。
首次配置前仍需设置 PATH。

配置要求 GNU 15.3.0，并通过编译探测确认 libstdc++ C++11 ABI。
不比较编译器绝对路径，已删除逐文件 SDK 哈希校验（安装重定位会改变文件）。
锁固定 Qt 6.12.0、VTK 9.7.2 和 Protobuf CMake 35.1.0（conda 包 7.35.1）。
`env/desktop-linux.sdk.json` 仅为包版本/SHA256 与历史探测旁证，不参与配置。
`env/record_sdk.py <prefix>` 可在有意升级并完成复验后重新导出锁和包元数据。

jsoncons 1.4.0 头文件、原有相对路径 CMake config 和 Boost Software License 1.0
文本位于 `third_party/jsoncons/`，CMake 固定从此 vendor 目录查找。
实测 draft 2020-12 的 prefixItems、items:false、allOf 配合
unevaluatedProperties:false，合法/非法实例均断言；这不是完整官方 schema 测试套件认证。

直接链接的 Qt 模块为 Core、Gui、Widgets、OpenGLWidgets；自动依赖 OpenGL、
Linux 平台支持/DBus（ldd 实测）。这些模块按 LGPL-3.0-only（或商业许可）使用，
动态链接；发布仍须附 Qt 对应许可证、源码获取/重链接所需材料。无 Qt Charts/Qt GRPC。
VTK Charts 使用 VTK BSD-3-Clause。

## 复用接口

`cmake/ProtocolGeneration.cmake` 的 `chipcae_generate_protocol()` 导出
`chipcae_desktop_protocol` 静态 target，公开 generated include 根和 libprotobuf。
从仓库 protocol 根生成 run.v1/jobs.v1，依赖二者及 timestamp/duration 输入；
well-known 实现由匹配的 libprotobuf 提供，不重复生成。D11/D12 链此 target 即可，
不生成 gRPC。protoc 使用同一 Protobuf 包导出 target，包版本由 environment SDK 锁固定。

`workers/PreviewWorker.hpp`：Qt 所属线程内 `start(program, QStringList argv)`，
不经 shell；忙时返回 false。stdout/stderr 为独立 QByteArray 行信号（保留原字节，
去 LF/CRLF），跨 read 半行缓存，退出前发出尾部无换行片段，然后 finished。
启动/运行错误单独发 errorOccurred；FailedToStart 依 Qt 约定没有 finished。
`cancel(ms)` 先 terminate 后定时 kill，析构回收子进程。调用者自行判断 JSONL、
数字退出码、错误去重和取消状态；不在此 worker 内解释协议。不限制行长，调用者应
仅运行可信预览工具。测试覆盖分流、拆行、末尾片段、启动失败、取消和 worker 重用。

## 修复后验收记录（2026-11-17）

全新 Ninja configure/build 成功，parallel=2；全量 CTest 5/5、无 DISPLAY
且 offscreen/EGL 的 window/render 2/2，均无 skip。
构建文件确认 jsoncons include 来自仓库 vendor，不使用外部 jsoncons 前缀。
许可证策略和 clang-format dry-run（包括 vendor；vendor 保留上游格式）通过。
工作树 desktop 文件不再包含原本的两处本机 SDK/jsoncons 绝对路径。

锁文件的 micromamba create --file 安装 dry-run 成功，计划安装 283 个包；
此次没有执行完整重装。原生 explicit 导出在当前 micromamba 下因 .yml
扩展名被按 YAML 解析而失败，因此最终采用逐包 version=build 的 environment YAML。

协议兼容检查失败：当前 origin/main 已含错误码 11 MATERIAL_ID_DUPLICATE，
本分支 HEAD 的 protocol/errors.yaml 只有 1–10，工作树该文件与 HEAD 一致。
这是已有基线差异；本次限定只修改 desktop，未改协议或放宽检查。
CMake 的 VulkanHeaders/ZLIB/PNG/freetype 有可选探测提示，构建和 PNG 渲染测试通过。
人工交互旋转/缩放不在本次自动验收范围内。

### CaseDocument (D06)

`chipcae::desktop::CaseDocument` keeps the original jsoncons tree (including `x-`
extensions). `load` resolves case-relative stack/material refs and stack-relative
external refs, checks supplied SHA-256 hashes and rejects directory traversal,
including symlink escapes. Failed loads keep the current document intact.
`validate()` uses the official case/stack schemas plus library ID, layer target,
and material reference checks. Library entries use string IDs; they are not
embedded into stack layers. Material property constitutive validation remains
with the solver's material validator.

`toJson`, `applyJson`, JSON-Pointer `setValue`, `changed`, `dirtyChanged`, and
`beginEdit`/`editStarted` are the narrow D05/D11 hooks. There is no undo stack.
`contentHash()` is lowercase SHA-256 of the last successfully loaded/saved case
bytes; it does not change on edits. `meshOptions()` supplies max_ratio=2,
cell_budget=50000 and levels=0 without changing the JSON. Saving writes explicit
max_ratio/cell_budget defaults; nx/ny remain omitted when automatic.
`finalizeMeshForSubmit()` requires explicit levels >= 1 and does not infer ranks
or launch preview. Call it before saving a submission snapshot.

Saving atomically replaces the case and writes a uniquely named sibling assets
folder with stack/material snapshots and copied external refs. Relative case refs
and existing hashes are updated. This also makes Save As portable without
modifying source inputs. Previous asset folders are retained; a failed save may
leave an unreferenced folder, but never partially replaces the original case.
Run profiles have separate load/apply/save APIs and are never inserted into the
case or included in its dirty flag/hash. UI camera/selection state is not stored
in case JSON.

`MeshDigest::fromJson` parses the official integer fields, optional
`npoints`/`ncells`, and `mesh_sha256`; equality compares all fields. D10 must
extract these fields and implement file hashing using the schema's exact byte
ordering. The schemas are copied into the build directory by CMake; packaging
must relocate these resources and their lookup for an installed application.

## 结果查看与故障恢复

本节记录当前源码可证实的行为与恢复建议，不新增接口或验收标准。
2026-12-15（UTC+8）只读核对：本地工作基线为
`c2b815f81b8d8ff4c5758e3f1e87347f5a3abcbf`，本地 `origin/main` 与远端 main 均为
`4cb2398165ce3d88dd9c8ed3f941255332c5b090`。
[两提交的比较](https://github.com/dzw05/chipcae/compare/c2b815f81b8d8ff4c5758e3f1e87347f5a3abcbf...4cb2398165ce3d88dd9c8ed3f941255332c5b090)
仅含一个 mesh 相关提交，desktop 文件未变；以下源码引用使用文件路径与符号定位。
实际交互、权限失败和渲染效果均**未实跑核实**；本节不表示 FVM 桌面、真实板或 Mac
已经验收。前文 2026-11-17 的历史测试记录保留原日期，不是本次测试通过证据。

### 四个入口：操作、可见结果与下一步

1. **菜单 `Open Results…`**
   - **操作**：选择结果包内的 `manifest.json`。
   - **可见结果**：会话打开、首步加载及网格摘要确认成功后，替换结果视图并显示
     `Result controls`。打开或首步加载失败时，警告框显示 `openResultsErrorText`
     中的具体原因，旧结果视图保留；不要把旧图当作新包已打开的证据。
   - **失败后下一步**：按下表确认包路径、清单和步文件；修复或重新取得完整结果包后，
     再从菜单选择清单。取消文件选择不会调用打开流程。网格摘要对话框的 Cancel
     也会保留旧视图，但属于用户取消，不能据此认定结果损坏，也不弹结果打开失败警告。
   - **源码依据**：[MainWindow::MainWindow 的菜单处理](src/MainWindow.cpp)、
     [MainWindow::openResultsPath](src/MainWindow.cpp)；摘要确认在替换旧视图之前。

2. **作业完成自动打开（含失败时预计算兜底）**
   - **操作**：提交作业并观察运行监控；`monitorRun` 在首次处理终态时，若状态为
     `JOB_STATE_COMPLETED`，尝试打开作业结果目录内的 `manifest.json`。
   - **可见结果**：成功后显示结果视图与控件；失败原因保存于该监控面板，并持续附在
     后续刷新的监控状态行。若作业为 `JOB_STATE_FAILED`，仅在已配置的预计算目录非空
     且存在 `manifest.json` 时尝试兜底；成功后显示失败兜底横幅，失败且原因非空时附加
     `预计算兜底未能打开：` 和具体原因，同时保留求解失败原因。
     未配置兜底目录或缺少清单时，不保证出现该前缀；网格摘要 Cancel 的空原因也不追加。
   - **失败后下一步**：先看运行日志和状态行中的求解、打开原因，确认现场结果或预计算包
     是否完整。文件修复后从 `Open Results…` 重开；首次终态处理已有 `opened` 守卫，
     不承诺监控自动重试。
   - **源码依据**：[MainWindow::monitorRun](src/MainWindow.cpp)，
     其中首次终态及兜底分支由 `opened` 守卫，
     监控状态行在同一函数内持续附加打开失败原因；
     [MainWindow::sourceBannerText](src/MainWindow.cpp) 定义兜底横幅。

3. **结果面板“步”**
   - **操作**：在 `Result controls` 的“步”下拉框选择清单中的步号 `n`，不是数组下标。
   - **可见结果**：成功后更新该步结果；失败时，`stepFailureLabel` 显示可自动换行的
     具体原因，加载失败会清空结果几何，不能继续依赖原步画面。切回可用步后，
     失败标签清空并隐藏。
   - **失败后下一步**：可先切回已能加载的步；等待求解完成或重新取得完整结果包后，
     从菜单重开。切步使用会话已读入的清单，不承诺自动刷新后来发布的 `manifest.json`，
     因此仅在磁盘上更新 `complete` 后切步未必能恢复。
   - **源码依据**：[ResultControls::ResultControls 的步号接线与失败标签处理](viewer/ResultControls.cpp)、
     [ResultView::loadStep 的清理分支](viewer/ResultView.cpp)。

4. **“导出 PNG”**
   - **操作**：已打开结果后，点击面板“导出 PNG”，在“导出截图”中选择目标路径。
     MainWindow 的接线会为没有后缀的路径追加 `.png`；取消选择时不导出。
   - **可见结果**：捕获链成功时写出带当前来源水印信息的 PNG；当前按钮没有明确的
     导出失败反馈，不能将没有报错当作成功。
   - **失败后下一步**：检查目标文件是否存在、大小是否大于零，并尝试打开。
     已有同名文件可能是旧截图，存在且非空不能单独证明本次导出成功；建议选新的文件名，
     若未生成可打开的新图，检查目标目录及写入权限，再选择可写位置重试。
     权限失败及重试交互**未实跑核实**。
   - **源码依据**：[ResultControls::ResultControls 的 PNG 默认处理器](viewer/ResultControls.cpp)、
     [MainWindow::openResultsPath 的 PNG 按钮重接](src/MainWindow.cpp)、
     [MainWindow::captureResults](src/MainWindow.cpp)、
     [writeCapturedPng](provenance/Provenance.cpp)。

### 错误原文与恢复决策（源码结论）

打开顺序为 `ResultSession::open` 校验会话与清单，再加载清单首项的 `n`；
合法但空的 `steps` 在加载前被 MainWindow 拒绝。`ResultSession::loadStep`
定位 `n` 后依次检查 `complete`、步文件是否存在、非空 `checksum` 的 SHA-256 匹配，
再做 VTKHDF 预检和读取；同一步有多个问题时按这个顺序返回。
依据：[ResultSession::open](io/ResultSession.cpp)、
[MainWindow::openResultsPath](src/MainWindow.cpp)、
[ResultSession::loadStep](io/ResultSession.cpp)。

首步和切步失败均优先采用 `view.error()`；为空时才把 warning
`step file missing; waiting for publication` 或
`step incomplete; waiting for publication` 映射为中文，仍无对应原因则用 `原因未知`。
首次打开检查会话末条 warning；面板切步先记下 warning 数量，只检查本次新增的末条
warning，避免误用旧 warning。下表的 `%1` 会替换为清单中的 `n`（十进制），不是数组下标。
依据：[MainWindow::openResultsPath 的首步原因选择](src/MainWindow.cpp)、
[ResultControls::ResultControls 的切步原因选择](viewer/ResultControls.cpp)。

| 条件 | 产品现有错误原文（保留占位符） | 恢复动作与源码依据 |
| --- | --- | --- |
| 结果目录不存在 | `无法打开结果：结果目录不存在` | 确认结果包路径和父目录；[ResultSession::open 的目录检查](io/ResultSession.cpp)、[MainWindow::openResultsPath 的中文映射](src/MainWindow.cpp)。 |
| 目录中缺清单 | `无法打开结果：目录中没有 manifest.json` | 确认选中正确结果包且包含清单；[ResultSession::open 的缺清单分支](io/ResultSession.cpp)、[MainWindow::openResultsPath 的中文映射](src/MainWindow.cpp)。 |
| 非法 JSON（包括零字节清单） | `无法打开结果：manifest.json 不是合法 JSON` | 重新取得可完整解析的结果包；[ResultSession::open 的 JSON 检查](io/ResultSession.cpp)、[MainWindow::openResultsPath 的中文映射](src/MainWindow.cpp)。 |
| 合法清单且 `steps` 为空 | `无法打开结果：清单中没有任何结果步（steps 为空），求解可能未完成或已失败，请查看运行日志` | 查看运行日志，等求解完成后重开；[MainWindow::openResultsPath 的空步检查](src/MainWindow.cpp)。 |
| `complete=false` | `无法载入第 %1 步结果：该步尚未写完（complete=false），请等求解结束后再打开` | 等求解完成后从菜单重开；[ResultSession::loadStep 的 complete 检查](io/ResultSession.cpp)、[ResultControls::ResultControls 的 warning 映射](viewer/ResultControls.cpp)。 |
| 步文件不存在 | `无法载入第 %1 步结果：该步的 VTKHDF 文件不存在，求解可能未完成或已失败` | 确认清单 `file` 对应文件，检查日志，等求解完成或取得完整包后重开；[ResultSession::loadStep 的文件检查](io/ResultSession.cpp)、[ResultControls::ResultControls 的 warning 映射](viewer/ResultControls.cpp)。 |
| 非空 `checksum` 不匹配 | `无法载入第 %1 步结果：step checksum mismatch` | 重新取得文件与清单完整且匹配的结果包；[ResultSession::loadStep 的校验和检查](io/ResultSession.cpp)、[ResultView::loadStep 的错误传递](viewer/ResultView.cpp)。 |
| 无具体错误且无可映射 warning | `无法载入第 %1 步结果：原因未知` | 检查运行日志与结果包，保留错误现场供排查，不据此推定单一原因；[ResultControls::ResultControls 的兜底原因](viewer/ResultControls.cpp)。 |
| 缺少 `steps` / `fields` 或二者不是数组 | `无法打开结果：manifest requires steps and fields arrays` | 取得格式完整的结果包；[ResultSession::open 的数组检查](io/ResultSession.cpp)、[MainWindow::openResultsPath 的错误前缀](src/MainWindow.cpp)。 |

不要手改 `complete` 或校验和来绕过检查。零字节清单、合法空 `steps`、缺少
`steps` / `fields` 是三种不同分支；缺字段沿用现有英文原因，并不自动归入“无结果步”。
其他 VTKHDF 预检或读取错误也可能沿用英文 `view.error()`，本表不穷举全部错误。

同一路径成功重开仍会新建会话，重建结果视图和控件，并读取当前磁盘清单；
不是复用旧视图或保证后台刷新。失败时旧视图保留与切步失败时几何清空是两个入口的不同
行为。依据：[MainWindow::openResultsPath 的新建会话、视图和控件替换](src/MainWindow.cpp)、
[ResultView::loadStep 的切步清理](viewer/ResultView.cpp)。

### 来源标识与 PNG 的可观测边界

以下映射来自 [Provenance::read / label / watermark](provenance/Provenance.cpp)，
来源文件为结果包中的 `provenance.json`，已识别的 `schema` 为 `chipcae.provenance/0.1`。
[MainWindow::sourceBadgeText / sourceBannerText](src/MainWindow.cpp) 的来源标识与
[MainWindow::provenanceWatermark / captureResults](src/MainWindow.cpp) 的捕获链使用这些返回值。

| `source` | 来源标识（`label()`） | MainWindow PNG 水印（`watermark()`） |
| --- | --- | --- |
| `mock` | `MOCK 模拟数据` | `MOCK` |
| `precomputed` | `预计算结果` | `预计算` |
| `real` | `真实计算` | 空字符串 |
| 缺失或未知（含文件不可读或 schema 未识别） | `来源未知` | `MOCK` |

来源未知时的 `MOCK` 是该捕获链的兜底水印，不能据此认定数据确实来自 mock。
[writeCapturedPng](provenance/Provenance.cpp) 先调用 `view.capture(path)`，
对非空水印再绘制文字，并写入键为 `chipcae.watermark` 的 PNG `tEXt` 文本字段；
`real` 不绘制水印文字，成功导出的该字段值为空。这里描述的是来源标注行为，
不是对结果真实性的独立验证。

导出提示缺口仍在：
[ResultControls::ResultControls 的 PNG 默认处理器](viewer/ResultControls.cpp)直接调用
`view.capture(path)` 并丢弃 bool。MainWindow 创建控件后会断开这个处理器，
在 [MainWindow::openResultsPath 的 PNG 按钮重接](src/MainWindow.cpp)中调用
`captureResults(path)`；
后者调用 `writeCapturedPng`，但按钮处理器同样丢弃 bool。因此只修默认处理器不能覆盖
当前 MainWindow 实际按钮链，也不能声称当前已有导出失败提示。上述文件存在、大小和
可打开检查是用户排查建议，不能替代本次捕获成功的明确反馈。

### 历史证据、后续建议与未核实项

以下为 2026-12-15（UTC+8）经 GitHub 连接器只读查询的最新状态快照；每个 PR 仅列一次。
PR 合并与其历史测试记录不等于本次运行通过。

| PR | 已合入内容 / 证据用途 | `state` | `merged` | 完整合并提交 SHA |
| --- | --- | --- | --- | --- |
| [#438](https://github.com/dzw05/chipcae/pull/438) | 打开失败的可读原因 | `closed` | `true` | `2a6d71979fa026752d302cad8de4fe6f1358f8f1` |
| [#451](https://github.com/dzw05/chipcae/pull/451) | 自动打开失败原因持续显示 | `closed` | `true` | `2da2daa6e1b1eef63615a0bd77bf1649b81ff21c` |
| [#460](https://github.com/dzw05/chipcae/pull/460) | PNG 按钮接入来源水印捕获链 | `closed` | `true` | `16a2207a2b81ad0158911fc8c9e051d4693d58f0` |
| [#463](https://github.com/dzw05/chipcae/pull/463) | 切步失败标签及恢复清理 | `closed` | `true` | `7c1ca98c20f161efdfff96fab20ecd77cea237bd` |
| [#501](https://github.com/dzw05/chipcae/pull/501) | 本节工作基线定位（求解配置提交） | `closed` | `true` | `c2b815f81b8d8ff4c5758e3f1e87347f5a3abcbf` |

只读参照既有断言：[window_wire_test.cpp](tests/window_wire_test.cpp) 覆盖打开错误、
旧视图保留、网格摘要取消、按钮水印和重复打开；
[window_submit_test.cpp](tests/window_submit_test.cpp) 覆盖完成自动打开失败及失败兜底原因；
[viewer_test.cpp](tests/viewer_test.cpp) 覆盖切步失败、几何清理及成功切回后的标签隐藏。
这些是源码证据，本节没有新增或修改自动化测试，也没有将其写成本次 CTest 通过。

**后续实现候选（仅建议）**：处理 MainWindow 实际“导出 PNG”按钮捕获链的 false
返回，范围围绕该按钮的失败反馈与重试。复现前提为已打开合成结果、选择无法写入的
目标；建议验收现象为明确失败反馈且可继续重试，成功导出与取消选择不误报。
这里不预设错误文案，不创建新卡，不改现有实现。

**未实跑核实**：菜单和对话框实际交互、监控状态行实际显示、文件发布后的恢复操作、
写入权限失败、PNG 渲染及水印视觉效果；FVM 桌面、真实板和 Mac 验收均未实跑核实。
以上恢复动作是基于源码的操作建议，不是已经执行过的交互或平台验证记录。
