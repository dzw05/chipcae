# 结构化稳态热改版比较验证报告

本次复核覆盖路线图 §2 的稳态改版比较和 §4.1、§4.2 的结构化求解与铜映射接入。
首版为 `46f4fb1d`，第二步为 `4bb28f19`。本次修订沿用离散 `cc_struct_tpfa/1`，
只升级本模块的温度场文本格式。用法见 [README](README.md)。

## 铜映射接入（MUST 1）

通过 `CHIPCAE_TRACE_MAPPING_ROOT` 指定映射仓，用真实 `trace_mapping.hpp`
编译可选适配头 `trace_adapter.hpp`。映射分支在工作期间从 `dd7add13` 前进到
`86910db8`，实测头文件与 `dd7add13` 的 Git 对象一致，均为
`892c84278421376ebdea63147dfa6668b434506e`。未改动该工作树。

`tests/trace_mapping.cpp` 构造真实 `trace::Mapping`，三轴格数分别为 2、3、4，
放入反序编号的 24 种不同对角张量。逐格检查材料索引、kx、ky、kz、三向米制
格宽和方向字节，再用独立的半格热阻算式核对求解器的 72 个正向面热导，
数值容差为绝对 1e-16 加相对 1e-12。未发现格序、轴向或单位差异。
原适配函数只校验方向计数，本次在 `Problem::direction` 保留逐格字节。
另测错误计数和不支持的全张量。测试使用合成数据，没有运行 ECAD 几何投影。

OpenMP 的 CTest 实际输出摘录如下。

```text
55: trace::Mapping 2x3x4 cells=24 order=(i*ny+j)*nz+k lengths=m diag3=kx,ky,kz faces=W/K direction_count=2 flags[2]=1 flags[17]=128 PASS
10/28 Test  #55: struct_thermal_trace_mapping .........   Passed    0.00 sec
```

独立配置不传映射路径并设置 `CMAKE_DISABLE_FIND_PACKAGE_Python3=ON`，
实测 CTest 输出 `SKIP: trace_mapping.hpp unavailable. Set CHIPCAE_TRACE_MAPPING_ROOT`
及 `***Skipped`。CMake 同时发出 Python 解释器缺失警告。此负向检查单独运行。

## 改版工况和邻片（MUST 2、SHOULD 2、8）

`struct_thermal_product` 在独立进程间保存和读取 `cc_struct_tpfa/1-K-v2`。
旧场缺少工况和方向记录，程序拒绝并提示重新求解。测试覆盖以下行为。

- 仅旧版带标记、仅新版带标记、标记落在两片之外时，均在标准错误警告
  “方向性未表达、需局部精算或升级”，列出两版全域计数。CSV 逐片列出两版
  标记数，片外标记不会计入任一片。全域与分片计数矛盾时拒绝。
- 分别将底温从 300 改为 301 K、环境温度从 300 改为 301 K、h 从 2 改为
  3 W/(m²·K)，均默认非零退出，报告 `boundary mismatch` 和两组参数，
  不产生比较 CSV。显式加 `--allow-boundary-mismatch` 时带警告放行。
- 18 W 改为 22.5 W 可直接比较，CSV 列出两版功率。三格手算例的 A 原热点
  降温 3.5 K，新峰升温 0.25 K，零功耗邻片 B 升温 1 K。B 的邻片标记在
  默认 1e-6 K 和显式 1.5 K 阈值下分别为 1 和 0，输出记录所用阈值。
  邻片取样缺点时标为 `UNKNOWN`。旧点归属判定保持原样。
- `solve` 标准错误报告真残差、迭代数、全局收支和最大逐格误差。场温保留
  17 位有效数字。边界比较核对的是原始输入值，按完整精度回读。

## 容量与热核账（SHOULD 4、5、6）

默认 250 万格、细层 400 万槽、全层 900 万槽。C++ 的 `Options::max_cells`
和命令行的 `--max-cells` 可显式提高容量，按原比例扩大槽预算，维数乘法和
带幽灵格的索引仍预先检查。8×8×30000 格、8×8 块触发细层限制，
64×64×432 格、16×16 块触发累计限制。读表前仍核验剩余长度。

默认集的异常输入测试自设 `ulimit -v 3145728`。GNU time 对每个进程保留
5 秒和 65536 KiB 峰值门限。下表为两后端实测 RSS，单位 KiB。

|场景|Serial|OpenMP|结果|
|---|---:|---:|---|
|超大网格维数|4300|4856|退出 2|
|超大材料数|4436|4988|退出 2|
|非法基准尺寸|3880|4436|退出 2|
|C++ 容量回归组|17088|18724|按预期拒绝非法请求，测试退出 0|

真残差仍要求 ≤3e-10，逐格误差 <1e-8 W、全局收支及总注入差的绝对值
均 <1e-9 W。两个后端各自运行 200×200×25 格、100 W 共享面用例，均迭代
34 次，真残差 1.29085e-11，注入 99.99999999999999 W，底面与顶面流出
97.91232329 W、2.08767671 W，最大逐格误差 6.67207e-13 W，全局收支
−1.60705e-14 W，无绝对门限误报。该算例把小尺寸绝热层基准的热源放大
1000 倍，峰温约 27928 K，仅用于核账压力测试，不能作为实际封装温度预测。

OpenMP 四线程另运行 800×500×25 格、0.1 W、共享面法，显式设置
`--max-cells 10000000`。实测 1000 万格、11 层、60 次迭代，真残差
1.26778e-10，全局收支 −2.49773e-17 W。未外推其他算子在该规模的内存需求。

## 同离散算子对照（SHOULD 1、8）

Linux x86-64、Intel Xeon，单块，2 mm × 2 mm，25 层非均匀 z，五种材料，
偏离网格的 0.1 W 热源盒。底温和环境均为 300 K，顶面 h 为 20 W/(m²·K)，
侧面绝热。各模式使用相同的 GMG V 循环、红黑 z 线平滑、PCG 零初值和有序归约。
迭代残差达 1e-12 或达到 120 次时由所选算子重算真残差。

每次外层 PCG 搜索方向乘积前后同步，取全部迭代的单次耗时中位数，
包含幽灵格更新，排除真残差重算、预条件和核账。字节数按求解时细层实际
View 存储跨度计，分别为三组含幽灵格的面热导、含填充的 ELL7 行、以及
轴坐标加材料编号、材料表和 h。不含公共向量、网格元数据、分配器和其他层。
GNU time 的整进程墙时和 RSS 包括初始化、装配、求解、核账、写盘和退出。
共享机器上单次测量仅供复核。

|格数|线程|算子|乘积中位数 ms|算子数据 B|整进程 s|峰值 KiB|
|---|---:|---|---:|---:|---:|---:|
|100 万|1|共享面|2.6146|26440992|1.90|148244|
|100 万|2|共享面|0.9911|26440992|1.20|148216|
|100 万|4|共享面|0.6239|26440992|0.95|148444|
|250 万|4|共享面|2.2911|65644992|2.92|373608|
|100 万|1|显式 ELL7|14.8429|88000000|2.73|234088|
|100 万|2|显式 ELL7|8.0124|88000000|1.48|234008|
|100 万|4|显式 ELL7|3.7982|88000000|1.03|234076|
|250 万|4|显式 ELL7|12.6386|220000000|4.53|588372|
|100 万|1|按需通量|21.4088|8817216|2.73|156844|
|100 万|2|按需通量|10.9692|8817216|1.63|156888|
|100 万|4|按需通量|5.9655|8817216|1.18|156888|
|250 万|4|按需通量|14.4589|21887216|3.32|395116|

在当前 GMG 架构下，三种模式都为预条件和核账保留共享面热导。按需通量自身
数据最少，共享面可复用已有系数，本次共享面整进程峰值最低，仍用作默认。
这一结论限于当前实现与测量条件。百万格全部测量均低于 1,000,000,000 字节。

`tests/compare_operators.py` 先核对网格、材料、导通、右端及源场完全一致，
再逐格比较温升，用正向面热导乘相邻两格温升差分别复算内面通量。脚本要求
最大温差 <1e-8 K、最大内面通量差 <1e-12 W。下表为四线程结果，参考为共享面。

|格数|显式最大温差 K|显式最大通量差 W|按需最大温差 K|按需最大通量差 W|
|---|---:|---:|---:|---:|
|100 万|7.47668594e-10|1.90993732e-15|0|0|
|250 万|1.55499791e-9|4.20185940e-15|0|0|

百万格各算子分别在 1、2、4 线程运行，完整二进制输出均在同一算子内逐字节一致。
计时信息只写标准输出。三个线程数各自对应以下相同的 SHA-256。

|算子|完整文件 SHA-256|
|---|---|
|共享面、按需通量|`0ee3f0f637917676317096484a852df184e1b26e69cb5c1ecba224630c30776e`|
|显式 ELL7|`4dc97312c4e9ef8ede7e83dfdda214703e8781b4a953f3ee8db0e2eb12a05a07`|

## 建议保留到后续评审（SHOULD 3、7）

- 建议先确认路线图 §2 对片移动的读点语义。可另列原坐标处的温度及现属片，
  同时保留同名片缺点标记。此次未改动旧点采样规则。
- 建议在 GPU 性能比较前验证按列分量连续的稀疏存储布局，并为多进程改用
  本地拥有行的分配方式。此次保留按全域格数分配的 ELL7 行，未做 GPU 验证。

## 回归与复现

沿用两套 Linux Release 构建，GCC 14.2、Kokkos 4.7.1、MFEM/PETSc，
OpenMP 配置开启 `CHIPCAE_STRUCT_THERMAL_BENCHMARKS`，Serial 关闭。
Serial 首次重链 HMM 时找不到 BLAS 和 LAPACK，核对发现只有 OpenMP 配置
带对应的库搜索路径。把已有库目录加入 Serial 构建进程的 `LIBRARY_PATH`
后重链。两版的产品入口及基准程序均经 `ldd` 核实无 MPI 依赖。

|验收范围|通过|失败|跳过|
|---|---:|---:|---:|
|Serial 结构化 21 项及旧 FVM 7 项|28|0|0|
|OpenMP 结构化 21 项及旧 FVM 7 项|28|0|0|
|OpenMP 性能及一致性|17|0|0|

两套 `solve_fvm_thermal` 内部均通过 102/102，旧双进程测试均通过。
两套 `struct_thermal_hmm` 分层对照最大格温差均为 5.684341886080801e-14 K。
本轮覆盖结构化热和相关旧 FVM 回归，未运行无关模块。冻结断言、golden、CI、
`.github` 与 schema 未改动。

以下在仓库根目录执行。变量分别表示现有两套构建目录、映射仓根目录及
BLAS/LAPACK 所在目录。构建和测试均使用队列包装命令。

```sh
export OMP_NUM_THREADS=1 OMP_PROC_BIND=false OPENBLAS_NUM_THREADS=1
for b in "$openmp" "$serial"; do
  if [ "$b" = "$serial" ]; then export LIBRARY_PATH="$blas_lib"; fi
  cmake -S . -B "$b" -DCHIPCAE_TRACE_MAPPING_ROOT="$mapping_root"
  cmake --build "$b" -j2 --target struct_thermal struct_thermal_bench \
    test_struct_operators test_struct_thermal test_struct_mapping test_struct_trace \
    test_struct_limits test_struct_hmm chipcae_test_fvm_thermal chipcae_test_fvm_thermal_cut \
    chipcae_test_fvm_thermal_concave chipcae_test_fvm_temperature_map \
    chipcae_test_fvm_grid_partial_shared_face chipcae_test_solve_fvm_thermal_pc_select
  (ulimit -v 3145728
   ctest --test-dir "$b" -j1 -R '^(struct_thermal_|solve_fvm_(thermal|temperature_map|grid_partial_shared_face))' -V --output-on-failure)
done
(ulimit -v 3145728
 ctest --test-dir "$openmp" -j1 -L '^struct_bench$' -V --output-on-failure)
```

RESULT: PASS
