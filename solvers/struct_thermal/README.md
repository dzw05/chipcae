# 结构化稳态导热核 `cc_struct_tpfa/1`

主线使用 `CHIPCAE_ENABLE_KOKKOS=ON`，链接目标 `chipcae::struct_thermal`。Kokkos
默认执行空间决定后端。独立构建仅依赖 C++20、仓内公共头和 Kokkos 4.3 以上版本。

```sh
cmake -S solvers/struct_thermal -B build-thermal -DCMAKE_BUILD_TYPE=Release -DKokkos_DIR="$Kokkos_DIR"
cmake --build build-thermal -j2
ctest --test-dir build-thermal -j1 -L '^struct_thermal$' --output-on-failure
```

完整仓库同时启用带 PETSc 的 MFEM 时会增加规则分层 HMM 对照。只有这个对照目标
依赖旧求解器。可选 `CHIPCAE_STRUCT_THERMAL_BENCHMARKS=ON` 注册 GNU time
整进程测试，标签为 `struct_bench`，会在构建目录写原生二进制文件。

## 调用

调用者负责 Kokkos 生命周期。温度均用 K，长度用 m，导热率用 W/(m·K)，对流系数
用 W/(m²·K)，源盒输入总功率 W。下例在一个已有 Kokkos 会话内运行。

```cpp
#include "chipcae/solvers/struct_thermal/thermal.hpp"

auto example() {
    namespace st = chipcae::solvers::struct_thermal;
    st::Problem p;
    p.x = p.y = {0, .001, .002};
    p.z = {0, 8e-6, 24e-6};
    p.materials = {{st::Tensor::scalar, {.6}}, {st::Tensor::diag3, {150, 90, 1.2}}};
    p.material = {0, 1, 0, 1, 0, 1, 0, 1};
    p.sources = {{{.0007, .0008, 8e-6}, {.0012, .0013, 24e-6}, .1}};
    return st::solve(p);
}
```

三条轴是严格递增的面坐标。材料索引按 `c=(i*ny+j)*nz+k` 排列，CV 与自由度
同号。标量只读第一项。斜线的正负方向无法用对角张量区分，上游必须标明方向性
未表达并安排局部精算或升级。面内全张量 `inplane2_kz` 返回 `UNSUPPORTED`。
上游负责铜结构等效与去重。此版本使用全域共形正交网格。

每个源盒完全位于域内，功率均匀分布，重叠按输入顺序累加。`loads` 保持相同
索引。几何功率一阶矩用交体质心，离散载荷一阶矩用格心。可通过 `intersection`
和 `face` 流式读取明细。失败时丢弃已收到的部分记录。成功时绝对格心温度为
`reference_K + rise[c]`，逐片峰值若取所属格最大值应标明 `read_method=cell_max`。

## 重放与并行边界

保存输入及 `Result` 即可重建方程。正向面依次为 `gx,gy,gz`，负向面读相邻格的
正向项。内部导通为面积除以两个半格的面比热阻之和。行按 −x、+x、−y、+y、
−z、+z 累加 `G*(rise[c]-rise[neighbor])`。外面邻值取零，侧面导通为零，
底面读 `bottom[i*ny+j]`，顶面 `gz` 已串入对流热阻。右端为 `source_W` 加上
顶格的 `gz*(ambient_K-bottom_K)`。验收使用重新应用原方程的相对二范数残差。
热核账重新恢复每个面的温度并分别计算两侧外流，逐格和全域均按流出减注入记账。

`Options::blocks={bx,by,1}` 保留完整 z 线。块号为 `ix*by+iy`，块内 z 最快，
每维两端各一层幽灵格。红黑着色使用全局列坐标。粗格归首个细格所在块，
空粗块仍可通过幽灵格接收延拓值。双线性传递拆成两次单层邻域操作，限制为
延拓的转置。粗层横向跨面路径串入两侧内部半段热阻，再并联合成，厚向直接并联。

`communication.hpp` 的两个接口在主机调度，设备核只操作本地 View。
`HaloExchange` 绑定各层分块，更新边及角点，物理边界不交换。交换列包含
z 两端的槽，底端槽可携带定温导通。`GlobalReduction` 负责有序求和及按全局
索引汇集互斥的输出片段。单进程默认按全局列号分组，每组固定 64 项逐级求和。
未来多进程版应保持同一规约树并处理设备同步。当前输入和回传核账使用全域宿主
数组，超大规模分布式 I/O 还需对接分片读取、汇集和流式写出。

## 命令行与连续改版

构建目标为 `struct_thermal`。以下在构建产物所在目录运行。输入、温度场都是
空白分隔的文本。程序把逐片 CSV 写到标准输出，诊断写到标准错误，失败返回非零。
两版均给出 A、B 两片，只有 A 发热。B 也参与比较。

```sh
cat >old.in <<'CASE'
3 1 1
0 1 2 3
0 1
0 1
scalar 1
1 1 1
0 0 0
0
0 0 0
300 300 2
1
0 0 0 1 1 1 18
2
A 0 0 0 2 1 1 1
B 2 0 0 3 1 1 2
CASE
sed 's/^0 0 0 1 1 1 18$/1 0 0 2 1 1 22.5/' old.in >new.in
./struct_thermal solve old.in old.field matrix-free >old.csv
./struct_thermal solve new.in new.field matrix-free >new.csv
./struct_thermal compare old.field new.field A >changes.csv
```

### 输入顺序

|顺序|字段|约定|
|---|---|---|
|1|nx ny nz|正整数格数，N 为三者之积|
|2|x、y、z|依次为 nx+1、ny+1、nz+1 个格面坐标，单位 m|
|3|kind M|全表选择 `scalar` 或 `diag3`，后接材料数|
|4|M 组三元组|依次为 kx ky kz，单位 W/(m·K)，标量三项相同|
|5|N 个 material|零基表下标，顺序为 `(i*ny+j)*nz+k`|
|6|direction_count、N 个 direction|非零格数及逐格无符号字节，手工材料可填全零|
|7|bottom_K ambient_K h|底面定温、顶面环境温度和对流系数，四侧绝热|
|8|源盒数、每盒 7 个数|xmin ymin zmin xmax ymax zmax W，允许无源及重叠|
|9|片数、每片 8 项|die_id i0 j0 k0 i1 j1 k1 report_cell|

每片是非空、互不重叠的格索引半开盒，未标片的格仍参与求解。ID 采用 ASCII
字母、数字、点、短横或下划线，区分大小写，重复报错，输出按 ID 字典序。
原报点是片内的零基全局格号。峰值遍历全片，完全并列取最小格号，位置为格心。
温度场保留 17 位有效数字，依次写 `cc_struct_tpfa/1-K-v2`、第 1 和第 2 项、
第 7 项、源盒总功率 W、全域方向标记格数、第 9 项（每片末尾追加该片标记格数）
和 N 个绝对格温。全域计数包括片外标记。旧版场缺少工况，需用原输入重跑
`solve`。求解成功时标准错误列出真残差、迭代数、全局收支误差及最大逐格误差。

比较要求两版片 ID 集合相同，第三个位置参数是关注片 ID。每片并列输出旧峰及位置、
旧峰原址现温和变化、新峰及位置、峰值差、旧报点两版温度及变化。差值按新版
减旧版计。跨网格时按旧格心的物理坐标在新版同名片查包含格，界面归正侧，
找不到则写 `POINT_MISSING`。跨网格差值可能包含离散误差。示例中 A 原热点
下降 3.5 K，新峰移到 x=1.5 m 且峰温上升 0.25 K，B 升温 1 K。
比较时 CSV 逐行列出两版总功率和逐片方向标记格数。任一版含方向标记时，
标准错误警告并给出两版全域计数。底温、环境温度、h 任一输入值不同，默认
报错退出且不输出 CSV。显式加 `--allow-boundary-mismatch` 可带警告继续，
此时温差包含边界变化。只改功率可直接比较。

除关注片外均作为邻片候选。缺少旧峰或原报点在新版同名片上的读数时，
`affected_neighbor=UNKNOWN`。两点齐全时，峰值、旧峰原址、原报点中任一
温差绝对值超过阈值标记 1，否则为 0。关注片固定为 0。默认阈值 1e-6 K，
可用 `--threshold-K 0.5` 等非负有限值设置，CSV 的 `threshold_K` 记录实际值。
阈值仅供筛选，不能用于归因或判断超温。

### 铜走线接口

按 `mesh/trace-mapping-v1` 的 `dd7add13` 公共头
`chipcae/mesh/background/trace_mapping.hpp` 交接。上游返回内存对象，未定义
磁盘文件。上述第 1 至 6 项是本入口对必要字段的文本约定。网格直接来自
`projection.grid`，材料表及投影索引保持原顺序。C++ 可直接借用映射结果的
字段构造独立的 Problem，无需在热核链接 ECAD。以下假定 m 是成功的 Mapping。

```cpp
#include "chipcae/solvers/struct_thermal/trace_adapter.hpp"

namespace st = chipcae::solvers::struct_thermal;
auto input = st::mapped_problem(m);
```

给调用方添加映射仓的 `mesh/background/include` 头文件路径。配置本模块时传
`-DCHIPCAE_TRACE_MAPPING_ROOT="$mapping_root"`，其中变量指向含 `mesh` 的仓库根目录。
`struct_thermal_trace_mapping` 用真实类型检查适配，无该头时 CTest 显示跳过。
`Problem::direction` 保留原始方向字节。

调用方先检查返回值，再补入功率和边界。接口核对 direction 非零数，命令行在
有标记时显示“方向性未表达、需局部精算或升级”。C++ 调用方应展示
`m.direction_warning()`，保留逐格标记并自行核对上游签名。热核不重算等效导热，
不根据铜占比推断连通性。全张量拒绝。

### 输入和内存边界

- 每份文件上限 512 MiB，每个词最多 96 字节。读表前检查数量及剩余字节，
  数值必须完整可解析且有限，缺项、多项、非法编号均报错。
- 格数和材料数默认各至多 250 万，块数至多 256，z 不切分。包括幽灵格在内，
  最细层至多 400 万槽，全层累计至多 900 万槽。细长网格或过密分块可能先触及
  槽数限制。`Options::max_cells` 及 `solve`、`compare`、基准程序末尾的
  `--max-cells N` 可显式提高上限，映射时把相同上限作为 `mapped_problem` 末参数。
  调高时细层及累计槽限随之按 1.6 和 3.6 倍格数增长。N 不得超过有符号
  int 上限的四分之一。请按机器实际内存选值。每层预检按 `(nx+2*bx)*(ny+2*by)*(nz+2)` 计入空粗块。
- 最多 4096 片、10 万源盒、2500 万源盒与格的交点记录、1 万次 PCG 迭代。
  C++ 调用方已自行分配的输入、回调自留数据和外部通信实现由调用方管理。
- 入口选项 `stencil`（默认）、`sparse`、`matrix-free` 对应
  `Options::op` 的 `Operator::stencil`、`sparse`、`matrix_free`。
  后两者分别使用显式七项 ELLPACK 稀疏行和按格面坐标、材料索引即时计算的
  六面通量。只切换外层 PCG 的乘积和真残差重算。GMG 预条件器、面导通核账
  和回放仍保留共用的面系数。详见[验证报告](VERIFICATION.md)。

### 基准复核

```sh
./struct_thermal_bench 800 500 1 ten-million.bin stencil --max-cells 10000000
./struct_thermal_bench 200 200 1 high-power.bin stencil --power-W 100
```

基准默认 0.1 W，固定 25 层。输出 `median_apply_s` 为外层 PCG 每次方向向量
乘积的耗时中位数，`operator_bytes` 为细层算子数据字节数。计时仅在基准开启。
`tests/compare_operators.py` 可接收基准程序路径运行小算例，也可接收两份或更多
基准二进制文件，用第一份作参考逐格、逐面比较。默认测试含百万格 100 W 核账，
Linux 的异常输入峰值测试用 Bash 自设 3 GiB 虚拟内存上限并用 GNU time 计量。

### 分阶段计时

基准默认使用 `--timing coarse`，成功时在标准错误上追加一行 JSON。标准输出回执
和二进制内容沿用原格式。`--timing fine` 增加逐层、逐步明细，`--timing off`
关闭新增计时。原有方向乘积和回执时钟始终保留。以下在 OpenMP 下运行，显式设置
绑定策略以免运行库的绑定提示混入 JSON。

```sh
OMP_PROC_BIND=false OMP_NUM_THREADS=4 ./struct_thermal_bench 200 200 1 /dev/null stencil --timing fine 2>timing.json
```

- `rows` 按阶段、网格层和归约树深度汇总调用次数与耗时（秒）。网格层从 0
  开始，−1 表示全局阶段，尺寸取最细网格。细计时的 `samples` 按调用顺序给出
  `[步号, 秒]`，0 表示迭代外，更新步从 1 开始，最后一次验收在更新步数加 1。
  `checks` 统计真残差检查，`restarts` 统计未通过后继续求解的次数。
- `solve` 含 `pcg`，后者含 `hierarchy`、普通步 `step` 和最终验收 `accept`。
  最细层的网格和场在组装前的 `fine_setup` 中分配，其 `build` 只含因式分解。
  粗层 `build` 含该层网格、场、串并联聚合和因式分解。
- `v_cycle` 包含各层 `cycle_self`，后者扣除了递归子层。下行和上行的滤波
  分列为 `filter_down`、`filter_up`。各级 `tree`、列和及标量回读都在对应的
  归约时间内。父子项不能重复相加。`*_gap_s` 是父项扣除互斥子项后的差额。
- `levels` 给出有效列数和每场含幽灵格的槽数。细计时还统计各网格整个生命周期的
  halo 更新调用、非空复制调用和所复制的列数。单块时复制数为零。
- 使用主机单调时钟，沿用原有方向乘积的同步边界。异步后端的派发耗时不能当作
  设备完成时间。JSON 汇总和写出在回执之后，整进程开销需用外部墙钟测量。
