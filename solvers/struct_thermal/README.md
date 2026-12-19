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
