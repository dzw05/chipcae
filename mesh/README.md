# mesh

cut-cell 网格和分层六面体网格生成。

Cut-cell 从第一天起按“一个单元可含多个控制体”定义，每个控制体带有 region、material 和 body 编号，以支持多材料共轭传热和薄壁结构。底座在 Kokkos 与 MPI 上自研：MVP 只做均匀网格或静态加密，动态 AMR 放到后续版本。

分层六面体网格面向封装翘曲的有限元分析。本模块不引入外部网格库作为依赖。

## nx/ny 与 cell_budget

`GridOptions::nx` / `ny` 是每个特征线区间的最少单元数，不是全板的总列数。
[`tensor_grid.cpp:363–384`](background/src/tensor_grid.cpp#L363-L384) 的 `plan_axes`
用最短特征区间除以相应轴的最少单元数来确定全轴目标步长；`1 < max_ratio < 2`
时还会进一步缩小目标步长。每个区间的单元数向上取整，因此实际单元宽度可以略有不同。
窄条带会加密整个轴，直接把全板分辨率数值填入 nx/ny 会大幅放大网格。

预算检查使用稠密的 X 区间数 × Y 区间数 × nz，即使空层区域过滤后实际输出的单元更少，
也仍按这个稠密规模检查 `cell_budget`。以下是合成基板、带孔加强圈和倒角八边形盖板经
`merge_parts → build_tensor_grid` 的**实测值**，由 `asm_mesh_chain` 回归测试锁定。
基板为 56 × 44 × 1 mm，加强圈和盖板各厚 0.5 mm；所有层的 `n_elem_min` 相同。
选项为 `levels=1`、`ranks=1`、`max_ratio=2`、`snap_tol=1e-14`、`cell_budget=50000`。
单元数和 pending 数均在切割前记录。

所有层 `n_elem_min=1`，nz=3：

| nx × ny | 实测 X × Y 区间数 | 稠密 X × Y × nz | 实测输出单元数 | 实测 pending_cut 数 | 结果 |
|---|---|---:|---:|---:|---|
| 1 × 1 | 14 × 25 | 1050 | 808 | 350 | 成功 |
| 2 × 2 | 26 × 48 | 3744 | 2867 | 1248 | 成功 |
| 4 × 4 | 48 × 92 | 13248 | 10123 | 4410 | 成功 |
| 8 × 8 | 92 × 180 | 49680 | 37915 | 16526 | 成功 |
| 56 × 44 | 630 × 972 | 1837080 | — | — | HIERARCHY_INVALID |

所有层 `n_elem_min=2`，nz=6（相当于求解默认的 `min_elems_per_layer=2`）：

| nx × ny | 实测 X × Y 区间数 | 稠密 X × Y × nz | 实测输出单元数 | 结果 |
|---|---|---:|---:|---|
| 1 × 1 | 14 × 25 | 2100 | 1616 | 成功 |
| 2 × 2 | 26 × 48 | 7488 | 5734 | 成功 |
| 4 × 4 | 48 × 92 | 26496 | 20246 | 成功 |
| 8 × 8 | 92 × 180 | 99360 | — | HIERARCHY_INVALID |
| 56 × 44 | 630 × 972 | 3674160 | — | HIERARCHY_INVALID |

在已测试档位中，nz=3 时 n=1、2、4、8 均可行，nz=6 时 n=1、2、4 可行；
56 × 44 在两种 nz 下都不可行。这些范围只针对上述合成栈与预算，不是其他几何的通用上限。
失败档的 `hierarchy_candidates` 首行为 L=0、上述 X/Y 区间数、`feasible=false`。
当前错误路径为 `HIERARCHY_INVALID`，消息为
`hierarchy padding violates budget or max_ratio`，不带实际列数、nz 或预算数字。

`GridOptions::kz_min` 是逐层 z 胞数的只读下限检查，缺省为 1（不核对）。大于 1 时，
库先按层序检查 `n_elem_min`，生成后再用 `layer_divisions(stack, mesh)` 复核实际计数；
不会自动抬高或降低层数。`layer_divisions` 从完整节点列的 `node_layer[k+1]` 计数，
按 stack 层序返回；要求各列一致、层号有效且单调、每层均出现。void 层压缩节点后，
用保留的 `node_gid` 恢复 z 平面索引；完全缺失的 void 平面按生成的 z 轴和层顶位置补齐，
不回显 `n_elem_min`。支持 builder 的 void 节点压缩，应在后续切割前调用。
其耗时为 O(node_layer.size() + nz + 层数)，额外存储为 O(nz + 层数)。

首个不足的层返回 `layers/kz_min: KZ_BELOW_MIN layer=1 kz=2 min=4`（示例），
preview 退出 14。非法下限（小于 1）返回 `grid: invalid options`。
检查顺序为选项、symmetry/outline/名称、kz 下限、预算及后续规划。
为遵循这一顺序，同时含非法选项与非法 symmetry 的输入现在先报选项错误。
默认的成功网格、预算与层数分配不变。

当 `kz_min > 1` 时，预算或 padding 错误在原消息后追加数字，例如：
`hierarchy padding violates budget or max_ratio [kz_min=2 nz=2 nx=18 ny=18 dense_cells=648 cell_budget=600]`。
前置和 xy 细化错误使用请求 nx/ny，padding 使用当时两轴的区间数，最终预算使用实际区间数；
nz 为输入层数之和。显示用的 uint64 加法、乘法溢出时写 `overflow`，不参与拒绝判定。
界面比错误追加层名、实际比较的下层末胞 dz / 上层首胞 dz、ratio 与 max_ratio，
精度为 17 位。`kz_min=1` 保留原错误文本。

调用方须显式配置层数与预算。生产 kz8 可用 `min_elems_per_layer=8`、`kz_min=4`、
`cell_budget=400000`；验证 kz4/8/16 对应预算 200000/400000/800000。
网格不感知 physics；M3 应只在 `fvm.solid` 路径传当前方法登记的下限，其他路径传 1，
并由编排固定各档 levels。`cell_budget` 缺省仍为 50000，`max_ratio` 缺省仍为 2。
实板 Cu/BT 界面比约 2.12246，须显式给合适的 max_ratio，增加 kz 不改变该比值。

2026-11-27 实测（Release，JSONCONS/HDF5/MPI ON，Linux x86_64，主机
`grok-bot-vm-509543457`）：15 层 Cu/BT 实板，nx=56、ny=44、levels=0、max_ratio=100。
本次四档均 PASS；各档启动前 MemAvailable 为 4712876–5230544 kB，
load1 为 5.02–5.58。实板输入与原始日志留在仓库外。

| 显式每层胞数 | kz_min | np | cell_budget | nz | 实测 cell_count | 实测 padded_cells | 实测墙钟 s | 实测峰值 MiB |
|---|---|---|---|---|---|---|---|---|
| 4 | 4 | 1 | 200000 | 60 | 184320 | 33840 | 2.204 | 137.008 |
| 8（生产） | 4 | 1 | 400000 | 120 | 368640 | 67680 | 2.882 | 262.137 |
| 16（验证 2P） | 4 | 1 | 800000 | 240 | 737280 | 135360 | 4.396 | 478.289 |
| 4 | 4 | 2 | 200000 | 60 | 184320 | 33840 | 2.246 | 274.160（两 rank 峰值之和） |
| 1（历史配置） | 未传 | 1 | 50000 | 15 | 46080 | 8460 | 1.698 | 56.434 |

测量包含 load/mesh/cut/write 全过程，不含求解。MPI 单 rank 最大值为 138.238 MiB；
共享页可能在峰值之和中重复计入。四档均低于 15360 MiB 硬门；这不能代替弹性求解阶段测量。
实际网格为补齐后的 64×48 列，胞数与 nz 成正比；nx/ny 不是这个最终列数。
历史配置启动前 MemAvailable 为 4695028 kB。一次更早的重测因 MemAvailable 约 1.6 GiB
而返回 SKIP（未启动 preview）；内存恢复后才取得本表结果。

写卡时同一实板的历史实测（2026-11-27，非本次运行）：缺省预算 50000、显式 kz4
因预算拒绝；预算 200000 的 kz4 成功（184320 胞，140724 KiB，2.49 s）；
预算 400000 的 kz8 成功（368640 胞，270300 KiB，4.13 s）。
max_ratio=2 的 kz4 因层间约 2.12 的比值拒绝，不能靠提高 kz 消除。

2026-12-03 恢复实施后实测（相同 Release 配置、主机和输入；基线
`d1ba2f4e5a279685fda972b298da5478a5312f7a`）：

| 显式每层胞数 | np | nz | 实测 cell_count | 实测 padded_cells | 实测墙钟 s | 实测峰值 MiB |
|---|---|---|---|---|---|---|
| 4 | 1 | 60 | 184320 | 33840 | 2.231 | 136.539 |
| 8（生产） | 1 | 120 | 368640 | 67680 | 3.082 | 261.668 |
| 16（验证 2P） | 1 | 240 | 737280 | 135360 | 4.704 | 477.555 |
| 4 | 2 | 60 | 184320 | 33840 | 2.422 | 272.832（两 rank 峰值之和） |
| 1（历史配置，未传 kz_min） | 1 | 15 | 46080 | 8460 | 1.775 | 56.121 |

四次带下限的实板测量均 PASS，`kz_min=4`，预算依次为
200000、400000、800000、200000；启动前 MemAvailable 为 6506788–8044644 kB，
load1 为 15.095–15.452。MPI 单 rank 峰值最大为 137.887 MiB。
历史配置启动前 MemAvailable 为 6470520 kB；其 46080 胞与写卡时口径一致。
本次重新采集的默认 preview SHA、键序、nz、胞数和 stderr 与先前基线完全一致，
验收中的数值和逐字节断言均保留。

2026-12-03 再次恢复时，以独立 Release 构建的
`76159edf264e806520b86a692f42aa0fd5d707d0` 重新采集基线；上述默认输出及
padding 临界预算 383 均未改变，四组基线与当前实现的 stdout、stderr、退出码逐字节一致。
相同主机和配置的本轮实测如下（各次启动前 MemAvailable 为 8555724–9122108 kB，
load1 为 4.685–4.919，四次均 PASS）：

| 显式每层胞数 | np | nz | 实测 cell_count | 实测 padded_cells | 实测墙钟 s | 实测峰值 MiB |
|---|---|---|---|---|---|---|
| 4 | 1 | 60 | 184320 | 33840 | 2.195 | 136.914 |
| 8（生产） | 1 | 120 | 368640 | 67680 | 2.907 | 261.988 |
| 16（验证 2P） | 1 | 240 | 737280 | 135360 | 4.306 | 477.988 |
| 4 | 2 | 60 | 184320 | 33840 | 2.312 | 272.895（两 rank 峰值之和） |

MPI 单 rank 峰值最大为 137.957 MiB。未传下限或抬高选项的历史配置仍为 nz=15、
46080 胞、8460 个 padded_cells，实测 1.721 s、56.750 MiB；启动前
MemAvailable 为 9012564 kB。所有本轮实测均低于 15360 MiB。

### 自动选层的粗层方程数上限

`GridOptions::coarse_eq_cap` 缺省为 50000，接受非零 `std::size_t`，作为
`select_levels` 的 `n_cap`。自动选层时优先选择粗层方程数不超过上限的最小合格层级；
若没有满足者，规则 2 选择最大合格层级，并报告
`coarse equations exceed n_cap: L=.. C_L=.. N_L=.. n_cap=..` warning。
显式指定 `levels != 0` 时，正上限不影响结果；零值始终返回 `grid: invalid options`。
它与限制稠密网格单元数的 `cell_budget` 相互独立，不改变单元预算。

### 厚度方向三档序列

包含 `chipcae/mesh/background/thickness_levels.hpp` 后，可用
`plan_thickness_levels(production, options, kz_min)` 规划每层 P/2、P、2P，
再用 `for_each_thickness_level` 逐档访问网格。只沿厚度加密，r=2；运行顺序为
P/2 → 2P → P，返回报告按 level 0、1、2 排列。每档回调结束即释放网格，
报告在可修改网格的回调之前计算；visitor 的 `true`、`false` 都继续，错误立即原样返回。
带 `Polyset` 的重载将同一份几何传给每档构建。

生产输入应已设置各层 P。P 必须为偶数且 P/2 ≥ 函数参数 `kz_min`；首个违例返回
`path=THICKNESS_CONVERGENCE_INVALID_LEVELS`、`reason=layer=<i> P=<n> min=<m>`。
函数参数必须为正，`GridOptions::kz_min` 则独立作为各档构建的下限原样传递，
不会自动抬高层数。两者不同时，各自的校验都生效。

预算按 kz/P 缩放为 ceil(B/2)、B、2B，溢出或建网格失败均返回错误，不降低分辨率。
面内 `levels` 钉住：显式值直接沿用；自动值用生产档的候选层级、z 胞数、ranks 和
`coarse_eq_cap` 选出，三档共用。显式层级的规划通过首档的上游规划验证输入，
后续档的预算由各自构建校验。各档保留相同的面内轴与层界面。

均匀厚度加密的收敛分析使用 `grading == 1`。非 1 的 grading 不拒绝，计划报告
`grading_unity=false` 和首个层下标，仍按计划建三档。报告包含实际逐层分割数、轴宽范围、
保留/空/稠密胞数、未切割背景体积与预算；三档总胞数为生产档的 3.5 倍。
生产档保留胞数为正时 `cost_ratio` 为 3.5；全空叠层仍逐档调用 visitor，
三档保留胞数和总胞数均为零，此时 `cost_ratio` 定义为 0，避免零除。
这与 preview 的 `--min-elems-per-layer`（逐层取 max 的下限）作用不同。
GCI 公式、求解编排和 preview 序列选项由下游实现。

preview 现提供 `--thickness-levels KZMIN`（[1, INT_MAX] 的整数），复用上述库入口，
不设置 `GridOptions::kz_min`。先按 `--min-elems-per-layer M` 对各层取
`P = max(n_elem_min, M)`，再检查 P 为偶数且 P/2 ≥ KZMIN；不自动抬高或降低 P。
它与 `--kz-min`、`--surface` 互斥，仅支持单 MPI rank，其他网格、polyset、
轮廓及事件选项可组合。`--cell-budget B` 指生产预算，三档由库按 ceil(B/2)、B、2B
分配。执行顺序为 level 0 → 2 → 1；生产档写原 `-o` stem，辅助档写
`<stem>-lv0`、`<stem>-lv2`，每档均有 `.vtkhdf` 与 `.eb.vtkhdf` 伴随文件。
输出与事件路径（含 canonical 别名）须不同；辅助档失败不写生产档，已写文件保留。
不带选项时输出不变；带选项时成功摘要仍取生产档，仅在全部现有业务键之后追加
`thickness_levels`、`cost_ratio`，message 对象和顶层顺序一致（顶层仍以 `message` 收尾）。
若有 `opening_area_m2`，它仍紧随 `copper_area_m2`，两个新键在它之后。
`thickness_levels` 是按 level 0/1/2 排列的三个逐层 kz 整数数组；`cost_ratio` 是
切割前库报告的总胞数与生产胞数之比，标准非空序列写 JSON number `3.5`，
全空序列沿用库约定写 `0`。preview 不实现 GCI 公式或求解侧编排。
