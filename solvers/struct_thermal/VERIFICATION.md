# 结构化热求解器验证报告

基线为 `solve/struct-thermal-n1` 的 `46f4fb1d`，离散为 `cc_struct_tpfa/1`。
铜映射提交 `dd7add13` 未合入，按其头文件字段接收数据。未复制映射实现，
未在此工作树运行 ECAD 映射。输入约定和可运行的改版示例见 [README](README.md)。

## 异常输入

原热核只用有符号整数的索引范围限制带幽灵格的分配。实际要同时容纳多组细层
向量以及粗层数组，粗层即使没有本地格也保留幽灵层。例如 8×8×30000 格分成
8×8 块，实际格数 192 万，细层即有 17281152 槽。按每层 7 个双精度数组、细层
另 5 个数组估算，仅四层这些数组就超过 3 GB。该数字是容量推算。验证没有
解除限额尝试耗尽内存。基线还会接受 2147483647 次迭代预算，新回归先在此失败。

现在在创建网格前检查维数乘积、分块、全层槽数、各表长度和源盒交叠总数。
新增 64×64×432 格、16×16 块用例，细层 3999744 槽可过，累计 9008538 槽被拒绝。
独立命令行先校验参数和文本长度，禁止无界读入。非法输入经错误返回或非零退出。
回归也覆盖截断、越界、NaN、重复片名、重叠片、方向计数不符、超长词和未知算子。

|异常场景|GNU time 整进程峰值 KiB|结果|
|---|---:|---|
|网格维数 18446744073709551615|5064|退出 2|
|材料数 4294967295|4920|退出 2|
|基准尺寸 2147483647|4500|退出 2|
|C++ 上限用例组，含调用方输入|18632|全部按预期拒绝，测试进程退出 0|

以上为最终单独重跑数据。每个测量进程设 5 s、65536 KiB 回归门限。最后将
源盒数用例改用全新有效源盒，避免测试同时触发越域拒绝。两后端重跑上限用例
通过，OpenMP 重跑异常峰值测试通过。

## 同离散算子比较

机器为 Linux x86-64，Intel Xeon，8 个逻辑 CPU，GCC 14.2、Release、Kokkos 4.7.1
OpenMP，双精度。固定 1 个子域，xy 域 2 mm × 2 mm，25 层非均匀 z，
中间五层厚 16 μm，其余厚 8 μm。相同五种材料、偏离网格的 0.1 W 热源盒、
底温及环境温度 300 K、顶面 h=20 W/(m²·K)、侧面绝热。

三个算子使用同一套 GMG V 循环、红黑 z 线平滑、PCG 零初值及有序归约。
迭代残差相对二范数达 1e-12 或达到 120 次时重算原方程，真残差要求 ≤3e-10。
核账要求逐格误差 <1e-8 W、全局收支和总注入差均 <1e-9 W。无矩阵只在外层
按需计算通量，预条件及核账仍持有共享面导通。整进程测量包含这些成本。

每一项由 GNU time 启动独立进程，墙时包含 Kokkos 生命周期、生成问题、装配、
求解、核账、基准全量二进制写盘及退出。没有复用上次解或层次，也未清空系统
文件缓存。表内是最后一次全组运行的单次值，共享机器的秒数会波动。

|格数|线程|共享面 s / KiB|显式 ELL7 s / KiB|按需通量 s / KiB|
|---|---:|---:|---:|---:|
|200×200×25|1|1.86 / 148368|2.16 / 234264|2.40 / 156920|
|200×200×25|2|1.17 / 148280|1.24 / 234396|1.44 / 157016|
|200×200×25|4|1.04 / 148408|0.98 / 234260|1.02 / 157016|
|400×250×25|4|2.67 / 373788|4.88 / 588580|3.23 / 395332|

100 万格所有测量均低于 1,000,000,000 字节。4 线程下按需通量比显式矩阵
少约 33% 峰值 RSS。共享面法内存更低，保留为默认。单次墙时不用于断定性能排名。

|格数|迭代数|显式真残差|按需真残差|两者最大温升差 K|最大内面通量差 W|
|---|---:|---:|---:|---:|---:|
|100 万|34|1.409e-11|1.262e-11|7.477e-10|1.910e-15|
|250 万|42|3.208e-11|3.043e-11|1.555e-9|4.202e-15|

4 线程基准文件中导通、右端及源场相同，按需温升与共享面温升逐格相同。
内面按正向共享热导乘相邻温升差复算。100 万格时每种算子的 1、2、4 线程
完整基准文件 SHA-256 一致。小网格另测非均匀三轴、混合材料和多块幽灵格。

## 回归及复现

|范围|结果|
|---|---|
|OpenMP 热核、入口及旧 FVM|24/24|
|Serial 热核、入口及旧 FVM|24/24|
|OpenMP 整进程、峰值与一致性|15/15|

两后端各含 17 项结构化测试和 7 项旧 FVM 测试。旧 `solve_fvm_thermal` 内部
102/102，另有旧双进程回归。分层 HMM 对照最大格温差均为 5.6844e-14 K。
扩大范围时首次遗漏构建 `solve_fvm_thermal_pc_select` 对应目标，补建后全组通过。
两层映射用例按厚度和 kz 独立推得温升为 1 K、3 K。产品用例同时验证原热点
降温、新峰升温、零功耗邻片升温、旧点缺失及方向性警告。

沿用两个已配置的 Release 构建目录，分别指定对应的 Kokkos 安装。
完整仓库启用原有 MFEM/PETSc 对照，OpenMP 配置另开
`CHIPCAE_STRUCT_THERMAL_BENCHMARKS=ON`。下列变量表示这两个构建目录。
测试均经队列包装命令执行。

```sh
export OMP_NUM_THREADS=1 OMP_PROC_BIND=false OPENBLAS_NUM_THREADS=1
for b in "$openmp" "$serial"; do
  cmake --build "$b" -j2 --target struct_thermal struct_thermal_bench \
    test_struct_operators test_struct_thermal test_struct_mapping test_struct_limits \
    test_struct_hmm chipcae_test_fvm_thermal chipcae_test_fvm_thermal_cut \
    chipcae_test_fvm_thermal_concave chipcae_test_fvm_temperature_map \
    chipcae_test_fvm_grid_partial_shared_face chipcae_test_solve_fvm_thermal_pc_select
  (ulimit -v 3145728
   ctest --test-dir "$b" -j1 -R '^(struct_thermal_|solve_fvm_(thermal|temperature_map|grid_partial_shared_face))' -V --output-on-failure)
done
(ulimit -v 3145728
 ctest --test-dir "$openmp" -j1 -L '^struct_bench$' -V --output-on-failure)
```

`ldd` 核对两后端的 `struct_thermal` 和 `struct_thermal_bench`，均无 MPI。
旧回归目标保留原依赖。算子使用默认执行空间、View 和 Kokkos 设备核，未在
GPU 实机验证。本轮范围为结构化热模块及旧 FVM 热相关测试，未跑全仓无关模块。

RESULT: PASS
