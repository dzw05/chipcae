# N9 薄层对称正定性：六组耗时与中断归因

2026-12-17，M3-LS；仅诊断原 `solve_vem_thin_amg_sym_spd`，不代签节点。

## 判定与来源

本次无探针基线：**passed**，CTest `passed`，返回码 `0`，CTest 墙钟 **390.13 s**。
诊断副跑：**passed**，CTest `passed`，返回码 `0`，墙钟 **393.91 s**。

**已有证据整理与结构校验完成；全部细分测量的完整性为否。** 函数进出探针不可用，装配、回调复制、谱与 LU 的子阶段没有精确边界。原门是否通过由原 CTest、返回码、完整六组/十二分支/反例、无跳过、≤600 s、已记录资源无越限且现有目标样本内存字段完整共同判定，与 JSON 合法、Python 单测通过、报告整理完成分开。

开工 HEAD `e66ca97f2573f3d32498f64ea6f32263771f0f76`，初始工作树干净；其父提交和锁定 `origin/main` 均为 `b079ce13b2260ced653a47e01f996f6150592297`，#436 `198d421ca1bb` 可达。开工提交仅增加本目录测试和占位函数。采集时仅本目录 Python 文件有文档工具变更；产品、夹具及注册源在运行前后哈希一致。提交中的 evidence 记录采集时 HEAD，最终交付 SHA 写入仓外任务日志，避免自引用。

`evidence.json` 现在是评审摘要：根记录是 baseline，`diagnostic_summary` 单独保存副跑的数值与判定，两跑不混合。六组/十二分支的 reason、步数、归一化 KSP 与真残差、层数、算子复杂度、setup/solve 秒数和各点 RSS 原值均保留；资源记录保留 RSS、VmHWM 的末样本、采样最大值及历史峰值与缺测说明。`gate` 是原采集判定，读取它不能替代本地原文校验。索引为 `(run_id,pid,process_start,case_index,pc,stage,invocation)`；缺失数值仍是 `null`，下表的“—”表示未观测。

完整 `diagnostic`、`unavailable_measurements`、`historical`、`stages`、`comparison`、`loaded_libraries`、`artifact_manifest` 移入仓外同名 JSON；`group_details.json` 保存精简前的组记录与重复诊断原文，`revision_details.json` 保存三次修订的完整细节。摘要保留对照结论和三次修订的政策、否决规则及限制，完整分段和历史记录按原运行归属读取。`raw_evidence` 逐文件记录相对名、字节数和 SHA-256；`evidence-original.json` 保存精简前完整文件的逐字节副本，原 SHA-256 为 `703e29bd597302541dbeda25008c553a30330bcac9e9e7f4001b529ae9b00647`。原始日志、JSONL、进程映射、构建及环境文件仍留在仓外。

## 构建、库和资源条件

复用前一测试提交生成的 Release 构建，重新配置并构建指定 `chipcae_test_vem_thin_amg -j2`，两步均返回 0（目标无须重编译）。配置保留 PieceUnion 保存参考及比较 SHA 前置参数，该无关测试未执行。CMake 4.5.0、GCC 14.2.0、`-O3 -DNDEBUG`；采集 Python 3.12.16，离线解析另以 3.13.5 检查。PETSc 3.24.3、MFEM 4.10.0（MPI/PETSc/LAPACK/MUMPS 构建特性）、HDF5 1.14.6；构建特性不证明本次实际 LU 后端。

原 UCX/OpenBLAS 预检返回 0：工具环境 OpenMPI 5.0.11、UCX 1.22.0，BLAS/LAPACK 统一到预检核实的 OpenBLAS 0.3.34 实体。实际 maps 中的库名、来源类别与 SHA-256 见 JSON；有 MUMPS 动态库不等于本次一定采用 MUMPS。未制造混库对照。线程变量均为 `OPENBLAS_NUM_THREADS=1 OMP_NUM_THREADS=1`；观测任务数可能包含运行时辅助线程，不能据此推断数值求解使用多线程。

二进制 SHA-256：`05fb2f4a230e37242d04b066e23e14966b779ffd5bd14a49cb65a35dc6f9d623`。预检脚本 SHA-256：`656c57c99fadb04d14b90c5a574834d772ee28e3b74b31c11f82c2f89a443c59`。原注册发现恰好一项，参数 `sym_spd`，标签 `module;numerical;owner:M3;solve`，TIMEOUT **600**，未修改。

配置/构建的 load 与 MemAvailable（KiB）：

| 步骤 | 执行前 load / MemAvailable | 返回后 load / MemAvailable | 返回码 |
| --- | --- | --- | --- |
| configure | 1.61 / 9248672 | 2.04 / 8953856 | 0 |
| build | 2.04 / 8953856 | 2.04 / 8963020 | 0 |

shim 摘录确认配置、构建及基线 `waited=0s`；配置后的样本也在构建前复查。排队后的 ctest/目标进程首次发现时另查资源；100 ms 轮询只能给启动观察上界，不能保证在求解器第一条指令前拦截，原产品守卫仍有效。

| 运行 | 排队及启动观察上界 s | host load 范围 | 最小 MemAvailable KiB | host 最大采样间隔 s | 目标 RSS 末样本 / 样本最大 / lifetime HWM MiB | 最大任务数 |
| --- | --- | --- | --- | --- | --- | --- |
| baseline | 0.100958 | 2.75–4.68 | 6581660 | 0.160803 | — / — / — | — |
| diagnostic | 0.100957 | 1.69–5.05 | 7065948 | 0.106825 | 287.972656 / 596.238281 / 601.148438 | 3 |


基线没有周期性目标 RSS/HWM 探针，保留初始和一次后续 maps/status 快照；两跑共用 host 资源监视及进程发现。副跑每 100 ms 请求采集 `/proc` RSS、VmHWM、任务数、load、MemAvailable 与进程身份，JSONL 逐条立即 flush，实际最大间隔见 JSON。这里“末样本”是退出前最后观测，不能称为已退出进程的实时 RSS。样本 RSS 最大值仅为真峰下界；VmHWM 与原 stdout 的所有 `rss_*`、`case_peak_rss_mib` 均是进程 lifetime 高水位，不是某组或某阶段独立峰。load≤6、MemAvailable≥4194304 KiB、峰值≤4096 MiB 均取包含边界。外部拦截与原守卫分别记录，不杀排队进程。

资源判定修订：离线 `summarize` 与诊断派发前的基线复核均读取同一运行目录的 `host.jsonl` 和 `samples.jsonl`。任一已记录的 load>6、MemAvailable<4194304 KiB 或目标 RSS/VmHWM>4096 MiB 均否决 `gate.passed`，即使稍后样本恢复正常、原 CTest Passed 且返回 0；原 CTest 结果和返回码仍独立保留，报告门分类为 `resource_interception`。host 记录覆盖提交到 CTest 退出（含排队），两条采样流分别计算间隔，不合并为目标内存样本。两跑离线重算分别核验 3877、3910 条 host 记录，`resources.within_limits=true` 只表示现有观测没有越限，不证明连续资源合格；基线的目标 RSS/HWM 仍为 null。缺少全部采样时保留原门判据和测量缺口，不把未知资源认定为已测合格。

2026-12-18 缺字段修订：任一现有目标样本缺少 `rss_kib` 或 `vmhwm_kib`（含显式 null）时，不再按零比较。`incomplete_target_memory` 保留时间戳与缺失字段，`unavailable_reason` 说明缺口；没有已知越限时 `within_limits=null`，`gate.passed=false`，原 CTest 通过时报告分类为 `incomplete`。后续完整样本或合格 host 样本不能抹去缺口；若还存在已知越限，仍优先保留 `within_limits=false` 与 `resource_interception`。校验器同样拒绝有目标样本但内存未知的伪造绿色报告。这里区分“没有启用目标内存采样”和“已采集的目标样本缺字段”；基线本来无目标采样的限制仍单列，不由 host 补成目标内存证据。

2026-12-18 shim 真实路径修订：此前只核对父目录名为 `shim`，会接受其他位置的同名目录。新采集器先对 PATH 选中的 `cmake` 和 `ctest` 分别执行严格符号链接解析，要求真实文件的父目录等于 box 指定的固定共享槽根目录（代码中的 `QUEUE_SHIM_DIR`）；`SHIM_DIR` 或 PATH 中的同名目录不能替代这个根。合法工具指向该目录内 `_slot.sh` 的链接仍可使用。两个工具都通过后才允许执行命令，调用仍用普通命令名，采集器不修改 PATH。失败返回 2，不派发工具或测试，`queue_shims.verified=false`，原 CTest 返回码保持 null；离线归因为 `infrastructure_failure`，`gate.passed=false`。即使一个合成输入另带 Passed/rc=0，核验失败仍否决绿色，校验器也拒绝伪造通过。原资源越限及目标内存缺字段否决规则保持。

原始 `run.json` 记录选中路径、真实路径、包装器 SHA-256 与失败原因，并始终保存可哈希的 `queue-shims.json`（包括首命令前被拒绝的情况）；公开摘要对路径脱敏。旧两跑未记录这一新增检查，离线摘要将 `queue_shims` 留 null 并附原因，保留原 CTest 和旧判据结果，不声称已按新采集器重新取证。本轮无新数值运行，细分测量完整性仍为否。

## baseline 六组计时与数值记录

所有组的原网格都是 48×16×8，`dx=dy=1,dz=1/AR`，Prism1、η=1、ν=0.3，偶/奇层 E=2e6 / 2e6×反差，α=1e-5 / 2e-5，热容 1，温差 100，原三点约束。下表保留完整固定组序；汇总差是相邻汇总之间的区间，包含前组清理和本组工作，不能冒充 fixture 构造时间。

| 组 | AR | E 反差 | 累计 s | 汇总区间 s | symmetry s | spectrum s | LU s | 进程峰 MiB |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 0 | 3.3 | 1 | 24.269796 | 24.269796 | 0.031267 | 0.906499 | 7.198103 | 588.597656 |
| 1 | 3.3 | 47000 | 58.665912 | 34.396116 | 0.034084 | 0.984768 | 7.184092 | 588.597656 |
| 2 | 33 | 1 | 130.929437 | 72.263525 | 0.026803 | 0.734813 | 6.668979 | 588.597656 |
| 3 | 33 | 47000 | 205.036386 | 74.106948 | 0.032937 | 0.921441 | 6.699565 | 588.597656 |
| 4 | 83 | 1 | 288.051906 | 83.015520 | 0.028866 | 0.911573 | 6.754538 | 588.597656 |
| 5 | 83 | 47000 | 388.596208 | 100.544302 | 0.032083 | 0.966352 | 6.830530 | 588.597656 |


| 组/PC | reason/步数 | KSP 归一化残差 | 真残差 | LU 解误差 | 层数/复杂度 | setup s | solve s | 装配/建立/求解后的 lifetime HWM MiB |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 0/gamg | 2/96 | 1.03761e-17 | 5.89685e-12 | 1.43420e-11 | 4/1.149673 | 0.279987 | 0.544316 | 216.969/248.020/248.020 |
| 0/boomeramg | 2/83 | 1.34131e-17 | 4.79240e-12 | 9.97415e-12 | -1/-1.000000 | 1.564795 | 10.355197 | 469.793/588.598/588.598 |
| 1/gamg | -3/1000 | 2.82014e-21 | 9.99500e-12 | — | 4/1.140808 | 0.278085 | 6.321480 | 588.598/588.598/588.598 |
| 1/boomeramg | 2/233 | 6.13912e-22 | 7.32168e-13 | 3.86546e-10 | -1/-1.000000 | 0.677336 | 15.827043 | 588.598/588.598/588.598 |
| 2/gamg | -3/1000 | 1.60819e-14 | 1.73367e-07 | — | 4/1.169758 | 0.259460 | 4.666113 | 588.598/588.598/588.598 |
| 2/boomeramg | -3/1000 | 1.31761e-12 | 6.13551e-06 | — | -1/-1.000000 | 0.634176 | 56.194244 | 588.598/588.598/588.598 |
| 3/gamg | -3/1000 | 5.32199e-19 | 2.64867e-08 | — | 4/1.141378 | 0.272613 | 5.930665 | 588.598/588.598/588.598 |
| 3/boomeramg | 2/664 | 1.90863e-22 | 1.85680e-12 | 1.99590e-09 | -1/-1.000000 | 0.774080 | 56.402989 | 588.598/588.598/588.598 |
| 4/gamg | -3/1000 | 9.78787e-13 | 3.74295e-05 | — | 4/1.152900 | 0.268681 | 5.590007 | 588.598/588.598/588.598 |
| 4/boomeramg | -3/1000 | 2.12047e-16 | 1.05970e-09 | — | -1/-1.000000 | 0.807375 | 65.591079 | 588.598/588.598/588.598 |
| 5/gamg | -3/1000 | 1.72021e-18 | 2.25871e-07 | — | 4/1.141664 | 0.273320 | 5.784711 | 588.598/588.598/588.598 |
| 5/boomeramg | -3/1000 | 2.37339e-19 | 1.90663e-09 | — | -1/-1.000000 | 0.780339 | 82.766397 | 588.598/588.598/588.598 |

负 reason 是原产品允许记录的未收敛，不能覆盖外层 CTest 判定。BoomerAMG 的层数/复杂度 `-1` 按原值保留，表示未提供；未输出解误差时保留 null，不能补成零。第二支的矩阵/RHS 相等检查、与同一 LU 的比较在控制流中单列，没有独立计时。

| 组 | 相对对称缺陷 | Ritz min / max | 奇异值 min / max | κ∞u | LU 残差前 / 后 | 扰动反例完成证据 |
| --- | --- | --- | --- | --- | --- | --- |
| 0 | 0.0000e+00 | 1.03133e+00 / 3.42469e+07 | 1.03133e+00 / 3.42469e+07 | 4.51457e-09 | 9.91164e-14 / 9.28103e-15 | complete |
| 1 | 0.0000e+00 | 1.44575e+06 / 8.29960e+11 | 1.44575e+06 / 8.29960e+11 | 1.08436e-04 | 2.96443e-14 / 3.29195e-15 | complete |
| 2 | 0.0000e+00 | 1.00150e+01 / 3.42309e+08 | 1.00150e+01 / 3.42309e+08 | 5.46053e-07 | 7.88682e-13 / 7.33871e-14 | complete |
| 3 | 0.0000e+00 | 1.74233e+07 / 8.29452e+12 | 1.74233e+07 / 8.29452e+12 | 9.53517e-04 | 2.83597e-13 / 2.60993e-14 | complete |
| 4 | 0.0000e+00 | 6.20355e+01 / 8.60955e+08 | 6.20355e+01 / 8.60955e+08 | 3.56631e-06 | 1.88490e-12 / 1.49499e-13 | complete |
| 5 | 0.0000e+00 | 4.42455e+07 / 2.08619e+13 | 4.42455e+07 / 2.08619e+13 | 2.37686e-03 | 6.60259e-13 / 6.53384e-14 | complete |


末尾无约束单元反例独立于组 5：完成状态 `complete`，原刚体模拒绝证据 `True`，平移核见证 `True`；末尾 spectrum `{"lambda_min": -39775.06860108274, "lambda_max": 5325262.371202945, "kappa_ritz": -133.88442958104622, "sigma_min": -39775.06860108274, "sigma_max": 5325262.371202945, "iterations": 8, "seconds": 7.1208e-05}`。suite PASS 加 `acceptance cases: 1 passed, 0 failed` 才证明末尾检查返回；单有第七条谱输出不能证明平移检查。

已测互不重叠外层计时及未归属墙钟排名：

| 阶段 | s | 占已观测整项墙钟 % |
| --- | --- | --- |
| boomeramg product_solve | 287.136948 | 73.600 |
| lu_reference | 41.335806 | 10.595 |
| gamg product_solve | 28.837291 | 7.392 |
| unattributed | 20.338149 | 5.213 |
| spectrum | 5.425445 | 1.391 |
| boomeramg pc_setup | 5.238101 | 1.343 |
| gamg pc_setup | 1.632147 | 0.418 |
| symmetry_norm | 0.186041 | 0.048 |
| unconstrained_spectrum | 0.000071 | 0.000 |

计时守恒：已归属 `369.791851 s` + 未归属 `20.338149 s` = 已观测 `390.130000 s`。初始化、清理、夹具、装配/复制/核验及原计时边界外工作均可能落在剩余项，不能把剩余项都算作装配。

各已测阶段占组间区间/整项墙钟的比例：

| 组 | 阶段 | s | 占本组间区间 % | 占整项墙钟 % |
| --- | --- | --- | --- | --- |
| 0 | gamg pc_setup | 0.279987 | 1.154 | 0.072 |
| 0 | gamg product_solve | 0.544316 | 2.243 | 0.140 |
| 0 | symmetry_norm | 0.031267 | 0.129 | 0.008 |
| 0 | spectrum | 0.906499 | 3.735 | 0.232 |
| 0 | lu_reference | 7.198103 | 29.659 | 1.845 |
| 0 | boomeramg pc_setup | 1.564795 | 6.447 | 0.401 |
| 0 | boomeramg product_solve | 10.355197 | 42.667 | 2.654 |
| 1 | gamg pc_setup | 0.278085 | 0.808 | 0.071 |
| 1 | gamg product_solve | 6.321480 | 18.378 | 1.620 |
| 1 | symmetry_norm | 0.034084 | 0.099 | 0.009 |
| 1 | spectrum | 0.984768 | 2.863 | 0.252 |
| 1 | lu_reference | 7.184092 | 20.886 | 1.841 |
| 1 | boomeramg pc_setup | 0.677336 | 1.969 | 0.174 |
| 1 | boomeramg product_solve | 15.827043 | 46.014 | 4.057 |
| 2 | gamg pc_setup | 0.259460 | 0.359 | 0.067 |
| 2 | gamg product_solve | 4.666113 | 6.457 | 1.196 |
| 2 | symmetry_norm | 0.026803 | 0.037 | 0.007 |
| 2 | spectrum | 0.734813 | 1.017 | 0.188 |
| 2 | lu_reference | 6.668979 | 9.229 | 1.709 |
| 2 | boomeramg pc_setup | 0.634176 | 0.878 | 0.163 |
| 2 | boomeramg product_solve | 56.194244 | 77.763 | 14.404 |
| 3 | gamg pc_setup | 0.272613 | 0.368 | 0.070 |
| 3 | gamg product_solve | 5.930665 | 8.003 | 1.520 |
| 3 | symmetry_norm | 0.032937 | 0.044 | 0.008 |
| 3 | spectrum | 0.921441 | 1.243 | 0.236 |
| 3 | lu_reference | 6.699565 | 9.040 | 1.717 |
| 3 | boomeramg pc_setup | 0.774080 | 1.045 | 0.198 |
| 3 | boomeramg product_solve | 56.402989 | 76.110 | 14.457 |
| 4 | gamg pc_setup | 0.268681 | 0.324 | 0.069 |
| 4 | gamg product_solve | 5.590007 | 6.734 | 1.433 |
| 4 | symmetry_norm | 0.028866 | 0.035 | 0.007 |
| 4 | spectrum | 0.911573 | 1.098 | 0.234 |
| 4 | lu_reference | 6.754538 | 8.136 | 1.731 |
| 4 | boomeramg pc_setup | 0.807375 | 0.973 | 0.207 |
| 4 | boomeramg product_solve | 65.591079 | 79.011 | 16.813 |
| 5 | gamg pc_setup | 0.273320 | 0.272 | 0.070 |
| 5 | gamg product_solve | 5.784711 | 5.753 | 1.483 |
| 5 | symmetry_norm | 0.032083 | 0.032 | 0.008 |
| 5 | spectrum | 0.966352 | 0.961 | 0.248 |
| 5 | lu_reference | 6.830530 | 6.794 | 1.751 |
| 5 | boomeramg pc_setup | 0.780339 | 0.776 | 0.200 |
| 5 | boomeramg product_solve | 82.766397 | 82.318 | 21.215 |


## diagnostic 六组计时与数值记录

所有组的原网格都是 48×16×8，`dx=dy=1,dz=1/AR`，Prism1、η=1、ν=0.3，偶/奇层 E=2e6 / 2e6×反差，α=1e-5 / 2e-5，热容 1，温差 100，原三点约束。下表保留完整固定组序；汇总差是相邻汇总之间的区间，包含前组清理和本组工作，不能冒充 fixture 构造时间。

| 组 | AR | E 反差 | 累计 s | 汇总区间 s | symmetry s | spectrum s | LU s | 进程峰 MiB |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 0 | 3.3 | 1 | 22.402322 | 22.402322 | 0.031980 | 0.836075 | 6.728461 | 601.148438 |
| 1 | 3.3 | 47000 | 55.003161 | 32.600840 | 0.031035 | 0.894968 | 7.018628 | 601.148438 |
| 2 | 33 | 1 | 122.205219 | 67.202058 | 0.029892 | 0.695754 | 6.731344 | 601.148438 |
| 3 | 33 | 47000 | 197.355762 | 75.150543 | 0.031055 | 0.839186 | 7.144480 | 601.148438 |
| 4 | 83 | 1 | 290.053696 | 92.697934 | 0.035396 | 0.870684 | 6.896144 | 601.148438 |
| 5 | 83 | 47000 | 392.389656 | 102.335960 | 0.030225 | 0.911828 | 6.858116 | 601.148438 |


| 组/PC | reason/步数 | KSP 归一化残差 | 真残差 | LU 解误差 | 层数/复杂度 | setup s | solve s | 装配/建立/求解后的 lifetime HWM MiB |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 0/gamg | 2/96 | 1.03761e-17 | 5.89685e-12 | 1.43420e-11 | 4/1.149673 | 0.275657 | 0.519618 | 217.402/248.777/248.777 |
| 0/boomeramg | 2/83 | 1.34131e-17 | 4.79240e-12 | 9.97415e-12 | -1/-1.000000 | 1.404783 | 9.394925 | 481.656/601.148/601.148 |
| 1/gamg | -3/1000 | 2.82014e-21 | 9.99500e-12 | — | 4/1.140808 | 0.276080 | 5.465332 | 601.148/601.148/601.148 |
| 1/boomeramg | 2/233 | 6.13912e-22 | 7.32168e-13 | 3.86546e-10 | -1/-1.000000 | 0.678039 | 15.091484 | 601.148/601.148/601.148 |
| 2/gamg | -3/1000 | 1.60819e-14 | 1.73367e-07 | — | 4/1.169758 | 0.253407 | 4.508419 | 601.148/601.148/601.148 |
| 2/boomeramg | -3/1000 | 1.31761e-12 | 6.13551e-06 | — | -1/-1.000000 | 0.627775 | 51.318597 | 601.148/601.148/601.148 |
| 3/gamg | -3/1000 | 5.32199e-19 | 2.64867e-08 | — | 4/1.141378 | 0.273975 | 5.344437 | 601.148/601.148/601.148 |
| 3/boomeramg | 2/664 | 1.90863e-22 | 1.85680e-12 | 1.99590e-09 | -1/-1.000000 | 0.776523 | 57.608683 | 601.148/601.148/601.148 |
| 4/gamg | -3/1000 | 9.78787e-13 | 3.74295e-05 | — | 4/1.152900 | 0.274131 | 5.333823 | 601.148/601.148/601.148 |
| 4/boomeramg | -3/1000 | 2.12047e-16 | 1.05970e-09 | — | -1/-1.000000 | 0.826944 | 75.314274 | 601.148/601.148/601.148 |
| 5/gamg | -3/1000 | 1.72021e-18 | 2.25871e-07 | — | 4/1.141664 | 0.274575 | 5.627444 | 601.148/601.148/601.148 |
| 5/boomeramg | -3/1000 | 2.37339e-19 | 1.90663e-09 | — | -1/-1.000000 | 0.768434 | 84.755983 | 601.148/601.148/601.148 |

负 reason 是原产品允许记录的未收敛，不能覆盖外层 CTest 判定。BoomerAMG 的层数/复杂度 `-1` 按原值保留，表示未提供；未输出解误差时保留 null，不能补成零。第二支的矩阵/RHS 相等检查、与同一 LU 的比较在控制流中单列，没有独立计时。

| 组 | 相对对称缺陷 | Ritz min / max | 奇异值 min / max | κ∞u | LU 残差前 / 后 | 扰动反例完成证据 |
| --- | --- | --- | --- | --- | --- | --- |
| 0 | 0.0000e+00 | 1.03133e+00 / 3.42469e+07 | 1.03133e+00 / 3.42469e+07 | 4.51457e-09 | 9.91164e-14 / 9.28103e-15 | complete |
| 1 | 0.0000e+00 | 1.44575e+06 / 8.29960e+11 | 1.44575e+06 / 8.29960e+11 | 1.08436e-04 | 2.96443e-14 / 3.29195e-15 | complete |
| 2 | 0.0000e+00 | 1.00150e+01 / 3.42309e+08 | 1.00150e+01 / 3.42309e+08 | 5.46053e-07 | 7.88682e-13 / 7.33871e-14 | complete |
| 3 | 0.0000e+00 | 1.74233e+07 / 8.29452e+12 | 1.74233e+07 / 8.29452e+12 | 9.53517e-04 | 2.83597e-13 / 2.60993e-14 | complete |
| 4 | 0.0000e+00 | 6.20355e+01 / 8.60955e+08 | 6.20355e+01 / 8.60955e+08 | 3.56631e-06 | 1.88490e-12 / 1.49499e-13 | complete |
| 5 | 0.0000e+00 | 4.42455e+07 / 2.08619e+13 | 4.42455e+07 / 2.08619e+13 | 2.37686e-03 | 6.60259e-13 / 6.53384e-14 | complete |


末尾无约束单元反例独立于组 5：完成状态 `complete`，原刚体模拒绝证据 `True`，平移核见证 `True`；末尾 spectrum `{"lambda_min": -39775.06860108274, "lambda_max": 5325262.371202945, "kappa_ritz": -133.88442958104622, "sigma_min": -39775.06860108274, "sigma_max": 5325262.371202945, "iterations": 8, "seconds": 6.3007e-05}`。suite PASS 加 `acceptance cases: 1 passed, 0 failed` 才证明末尾检查返回；单有第七条谱输出不能证明平移检查。

已测互不重叠外层计时及未归属墙钟排名：

| 阶段 | s | 占已观测整项墙钟 % |
| --- | --- | --- |
| boomeramg product_solve | 293.483946 | 74.505 |
| lu_reference | 41.377174 | 10.504 |
| gamg product_solve | 26.799074 | 6.803 |
| unattributed | 20.301343 | 5.154 |
| boomeramg pc_setup | 5.082498 | 1.290 |
| spectrum | 5.048496 | 1.282 |
| gamg pc_setup | 1.627825 | 0.413 |
| symmetry_norm | 0.189582 | 0.048 |
| unconstrained_spectrum | 0.000063 | 0.000 |

计时守恒：已归属 `373.608657 s` + 未归属 `20.301343 s` = 已观测 `393.910000 s`。初始化、清理、夹具、装配/复制/核验及原计时边界外工作均可能落在剩余项，不能把剩余项都算作装配。

各已测阶段占组间区间/整项墙钟的比例：

| 组 | 阶段 | s | 占本组间区间 % | 占整项墙钟 % |
| --- | --- | --- | --- | --- |
| 0 | gamg pc_setup | 0.275657 | 1.230 | 0.070 |
| 0 | gamg product_solve | 0.519618 | 2.319 | 0.132 |
| 0 | symmetry_norm | 0.031980 | 0.143 | 0.008 |
| 0 | spectrum | 0.836075 | 3.732 | 0.212 |
| 0 | lu_reference | 6.728461 | 30.035 | 1.708 |
| 0 | boomeramg pc_setup | 1.404783 | 6.271 | 0.357 |
| 0 | boomeramg product_solve | 9.394925 | 41.937 | 2.385 |
| 1 | gamg pc_setup | 0.276080 | 0.847 | 0.070 |
| 1 | gamg product_solve | 5.465332 | 16.764 | 1.387 |
| 1 | symmetry_norm | 0.031035 | 0.095 | 0.008 |
| 1 | spectrum | 0.894968 | 2.745 | 0.227 |
| 1 | lu_reference | 7.018628 | 21.529 | 1.782 |
| 1 | boomeramg pc_setup | 0.678039 | 2.080 | 0.172 |
| 1 | boomeramg product_solve | 15.091484 | 46.292 | 3.831 |
| 2 | gamg pc_setup | 0.253407 | 0.377 | 0.064 |
| 2 | gamg product_solve | 4.508419 | 6.709 | 1.145 |
| 2 | symmetry_norm | 0.029892 | 0.044 | 0.008 |
| 2 | spectrum | 0.695754 | 1.035 | 0.177 |
| 2 | lu_reference | 6.731344 | 10.017 | 1.709 |
| 2 | boomeramg pc_setup | 0.627775 | 0.934 | 0.159 |
| 2 | boomeramg product_solve | 51.318597 | 76.365 | 13.028 |
| 3 | gamg pc_setup | 0.273975 | 0.365 | 0.070 |
| 3 | gamg product_solve | 5.344437 | 7.112 | 1.357 |
| 3 | symmetry_norm | 0.031055 | 0.041 | 0.008 |
| 3 | spectrum | 0.839186 | 1.117 | 0.213 |
| 3 | lu_reference | 7.144480 | 9.507 | 1.814 |
| 3 | boomeramg pc_setup | 0.776523 | 1.033 | 0.197 |
| 3 | boomeramg product_solve | 57.608683 | 76.658 | 14.625 |
| 4 | gamg pc_setup | 0.274131 | 0.296 | 0.070 |
| 4 | gamg product_solve | 5.333823 | 5.754 | 1.354 |
| 4 | symmetry_norm | 0.035396 | 0.038 | 0.009 |
| 4 | spectrum | 0.870684 | 0.939 | 0.221 |
| 4 | lu_reference | 6.896144 | 7.439 | 1.751 |
| 4 | boomeramg pc_setup | 0.826944 | 0.892 | 0.210 |
| 4 | boomeramg product_solve | 75.314274 | 81.247 | 19.120 |
| 5 | gamg pc_setup | 0.274575 | 0.268 | 0.070 |
| 5 | gamg product_solve | 5.627444 | 5.499 | 1.429 |
| 5 | symmetry_norm | 0.030225 | 0.030 | 0.008 |
| 5 | spectrum | 0.911828 | 0.891 | 0.231 |
| 5 | lu_reference | 6.858116 | 6.702 | 1.741 |
| 5 | boomeramg pc_setup | 0.768434 | 0.751 | 0.195 |
| 5 | boomeramg product_solve | 84.755983 | 82.821 | 21.517 |


## 边界、细分缺口及原数值门

`product_thermoelastic.cpp:621–1068` 入口至装配回调包含几何、热映射、局部/全局装配、约束和近零空间准备；`Observation::operator()` 在装配回调复制矩阵/RHS，在求解回调复制解并独立核验残差/层次。原 `KSPSetUp` / `KSPSolve` 的 `setup_s` / `solve_s` 优先采用。第一支 AMG 文本在 LU 返回后才输出，不能按日志接收顺序把它误放在 LU 之后执行。

| 未单独观测的阶段 | 已知边界/完成证据 | 耗时、样本与不确定性 |
| --- | --- | --- |
| fixture 与两支产品准备/装配、Observation 两次复制及核验 | 夹具输出→产品入口→assembly callback→setup→solve→solution callback；仅控制流可证返回 | 各子段 null，资源不能按缓冲 stdout 对齐 |
| symmetry 后的扫描、单项扰动重装配、拒绝 | symmetry 输出计时在断言及反例之前结束；后续谱记录证明 symmetry 返回 | 不把 symmetry_s 当反例总耗时；三个子段 null |
| 谱 CG、特征值、奇异值、剩余开销 | 原 spectrum_s 包含全部；约束矩阵 min Ritz >0 仍只是估计 | 四个子段 null，不重复加到外层谱时间 |
| LU setup/分解、首次解、残差、逆范数转置/正向解与保护、三次精化 | 原 LU 外层 seconds；保留 κ∞u 及前后残差 | 各子段 null；实际后端、n、nnz、填充 null，不从库名猜后端 |
| 第二支 MatEqual/VecEqual、记录核验与 LU 解比较 | 在第二条 AMG 输出之前先核对同一矩阵/RHS；suite 完成证明所有原断言执行 | 独立计时 null；负 reason 的 LU 解误差可能原本不输出 |
| 初始化、清理、最终无约束夹具/拒绝/平移见证 | 最终单元谱独立，suite trailer 证明末尾返回 | 只有末尾谱有原计时，其余 null，未归属时间不强行分摊 |


未找到 perf、bpftrace、gdb、ltrace，`perf_event_paranoid=2`，没有安装探针或改产品；精确函数边界跟踪未获得。可用外部事件时解析器要求 entry/return、父子 span、单调时钟和进程/线程身份，只累加 exclusive duration；未返回保留 elapsed 下界、completion duration=null。嵌套 8 s/3 s 加外部 2 s 的测试结果为 10 s，而不是 13 s。

原断言保持权威：对称缺陷≤1e-10；有限正约束 Ritz 最小值；有限 κ∞u<1；三次精化后真残差≤1e-12；成功 AMG 真残差≤1e-7；有条件触发的 LU 解误差≤1e-6；原两种无约束见证全部保留。TIMEOUT 600 与源码累计 1200 s 守卫并存，后者不能延长前者。

## 基线与副跑对照

同一二进制 `True`、同一已解析依赖哈希 `True`，匹配 12 个 PC 记录，其中 12 个记录的 reason、步数、残差、层数/复杂度及有输出的 LU 解误差逐字段相同。两跑完整原始数值均在 JSON 保留。
观测墙钟差 `3.780000 s`（`0.969%`）；这是探针与共享环境变化共同影响下的偏差，纯探针开销不可辨识，因此其估计值为 null。

| 组/PC | setup 差 s | solve 差 s | 数值字段相同 |
| --- | --- | --- | --- |
| 0/gamg | -0.004330 | -0.024698 | True |
| 0/boomeramg | -0.160012 | -0.960272 | True |
| 1/gamg | -0.002005 | -0.856147 | True |
| 1/boomeramg | 0.000703 | -0.735559 | True |
| 2/gamg | -0.006053 | -0.157694 | True |
| 2/boomeramg | -0.006401 | -4.875647 | True |
| 3/gamg | 0.001362 | -0.586228 | True |
| 3/boomeramg | 0.002443 | 1.205694 | True |
| 4/gamg | 0.005449 | -0.256183 | True |
| 4/boomeramg | 0.019568 | 9.723195 | True |
| 5/gamg | 0.001254 | -0.157266 | True |
| 5/boomeramg | -0.011905 | 1.989587 | True |

谱、对称性及 LU 的原数值也逐组比较；下表只列非零变化，完整零值和原值在 JSON。此处只报告浮点差，不新增或替代原数值门。

| 组 | 字段 | 基线 | 副跑 | 绝对差 | 相对差 |
| --- | --- | --- | --- | --- | --- |
| 2 | lu.kappa_inf | 4.9184078074022093e+09 | 4.9184078074022112e+09 | 1.9073e-06 | 3.8780e-16 |
| 2 | lu.kappa_u | 5.4605295922740652e-07 | 5.4605295922740673e-07 | 2.1176e-22 | 3.8780e-16 |
| 4 | lu.kappa_inf | 3.2122496720954098e+10 | 3.2122496720954090e+10 | -7.6294e-06 | -2.3751e-16 |
| 4 | lu.kappa_u | 3.5663135468049331e-06 | 3.5663135468049323e-06 | -8.4703e-22 | -2.3751e-16 |


## 材料反差、AR 与历史比较

baseline 固定 AR 的反差比较（solve_s，47000/1；缺支保留未知）：

| AR | PC | 反差1 s | 反差47000 s | 耗时比 |
| --- | --- | --- | --- | --- |
| 3.3 | gamg | 0.544316 | 6.321480 | 11.614 |
| 3.3 | boomeramg | 10.355197 | 15.827043 | 1.528 |
| 33 | gamg | 4.666113 | 5.930665 | 1.271 |
| 33 | boomeramg | 56.194244 | 56.402989 | 1.004 |
| 83 | gamg | 5.590007 | 5.784711 | 1.035 |
| 83 | boomeramg | 65.591079 | 82.766397 | 1.262 |

固定反差，AR=3.3→33→83 的每步 solve_s/iterations（仅为包含 PC 应用的实测均值，不能推出复杂度阶）：

| 反差 | PC | AR3.3 s/步 | AR33 s/步 | AR83 s/步 |
| --- | --- | --- | --- | --- |
| 1 | gamg | 0.005670 | 0.004666 | 0.005590 |
| 1 | boomeramg | 0.124761 | 0.056194 | 0.065591 |
| 47000 | gamg | 0.006321 | 0.005931 | 0.005785 |
| 47000 | boomeramg | 0.067927 | 0.084944 | 0.082766 |


diagnostic 固定 AR 的反差比较（solve_s，47000/1；缺支保留未知）：

| AR | PC | 反差1 s | 反差47000 s | 耗时比 |
| --- | --- | --- | --- | --- |
| 3.3 | gamg | 0.519618 | 5.465332 | 10.518 |
| 3.3 | boomeramg | 9.394925 | 15.091484 | 1.606 |
| 33 | gamg | 4.508419 | 5.344437 | 1.185 |
| 33 | boomeramg | 51.318597 | 57.608683 | 1.123 |
| 83 | gamg | 5.333823 | 5.627444 | 1.055 |
| 83 | boomeramg | 75.314274 | 84.755983 | 1.125 |

固定反差，AR=3.3→33→83 的每步 solve_s/iterations（仅为包含 PC 应用的实测均值，不能推出复杂度阶）：

| 反差 | PC | AR3.3 s/步 | AR33 s/步 | AR83 s/步 |
| --- | --- | --- | --- | --- |
| 1 | gamg | 0.005413 | 0.004508 | 0.005334 |
| 1 | boomeramg | 0.113192 | 0.051319 | 0.075314 |
| 47000 | gamg | 0.005465 | 0.005344 | 0.005627 |
| 47000 | boomeramg | 0.064770 | 0.086760 | 0.084756 |


历史超时：五组累计 **500.711522485 s**，原 CTest 明报 **Timeout 600.16 s**；第六组只见 symmetry。后续扰动反例、谱、LU、两支 AMG、末尾无约束反例都可能处于尚未刷新区间，没有 entry/return，活跃阶段为 null，谱/LU 耗时为 null。不能将 `600.16−500.711522485` 当作第六组 fixture 或 LU 耗时。

历史 478.62 s：第六组已输出谱、LU、两支 AMG，随后明确 `STOP resource gate: load exceeds 6`，是**资源拦截**，不是超时。六次 BoomerAMG solve_s 合计 **375.492272281 s**，占 **78.4531%**。该次第六条汇总和最终反例未观测，缺失不会被相邻汇总差补齐。

| 组 | 历史超时累计 s | 历史资源拦截累计 s | 历史资源拦截 Boomer solve_s |
| --- | --- | --- | --- |
| 0 | 31.930070 | 24.258920 | 11.171700 |
| 1 | 77.602299 | 60.323194 | 18.185715 |
| 2 | 273.874280 | 141.042307 | 65.060396 |
| 3 | 380.207362 | 234.840040 | 75.762539 |
| 4 | 500.711522 | 341.534822 | 88.844197 |
| 5 | — | — | 116.467726 |


本次完整基线比历史资源拦截观察墙钟短 `88.490000 s`；六个 Boomer 求解标量之和减少 `88.355324 s`。两次运行终点不同（一个完成 suite、一个被资源拦截），环境也非单因素对照；这两个差不能解释为探针开销或某次库修复带来的收益。

现有最大实测贡献提示先测量/审查 BoomerAMG 求解及其 PC 应用，再按本报告排名考虑 LU 与准备阶段。固定网格不能推断随自由度规模的增长阶；AR 改变谱和迭代，反差改变收敛状态，不能只看秒数判断装配复杂度。n/nnz/填充不可得，尚不能据此区分填充、带宽或局部算子成本。

本次基线观测超预算下界 `max(0,wall−600)=0.000000 s`；若完整通过则本次没有已观测的预算节省需求。历史超时的同一表达式仅为 **0.16 s** 的观测越界界限，未完成工作使真正需要节省的时间未知；绝不能宣称只省 0.16 s 即可转绿。478.62 s 的负载拦截也不能靠“距离 600 s 尚余 121.38 s”判通过。若未来完整运行观测墙钟为 W、只优化某段 T，则至少需省 `max(0,W−600)`，比例下界为该值/T；截断运行必须另加尚未观测工作的不确定性。

历史 UCX 修正后加载故障消失、统一 OpenBLAS 后铜层单跑 23.98 s 通过，仅支持各自的预检背景。历史和本次未形成薄层单因素对照；旧工具链、库版本、运行负载和线程观测不齐，不能宣称 MPI/UCX 或混 BLAS 导致/修复薄层超时。本次只报同一库输入下的时间与资源相关性。

## 重放与校验

从仓库根执行，依赖目录、仓外构建/输出和原预检由环境变量提供；`RAW_OUT` 必须在仓库外。`SHIM_DIR` 必须是 box 共享槽 shim 目录，保持其 PATH 第一位。所有构建/测试工具均用普通命令名。以下采集命令仅供另行复现，本次精简没有派发构建或数值采集。

```bash
set -eu
export PATH="${SHIM_DIR:?}:${TOOL_BIN:?}:$PATH"
export CMAKE_PREFIX_PATH="${JSONCONS_PREFIX:?}:${TOOLS_PREFIX:?}:${HDF5_PREFIX:?}"
export LD_LIBRARY_PATH="${PETSC_PREFIX:?}/lib:${TOOLS_PREFIX}/lib:${HDF5_PREFIX}/lib"
export LIBRARY_PATH="${TOOLS_PREFIX}/lib"
export OPENBLAS_NUM_THREADS=1 OMP_NUM_THREADS=1
export CHIPCAE_UCX_PREFLIGHT="${UCX_PREFLIGHT:?}"
b="${BUILD:?}"
out="${RAW_OUT:?}"
d=solvers/fem/docs/vem_thin_spd_profile
quiet_window() {
  awk 'NR==1 {exit !($1<=6)}' /proc/loadavg &&
  awk '/^MemAvailable:/ {ok=($2>=4194304)} END {exit !ok}' /proc/meminfo
}
quiet_window || exit 2
cmake -S . -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCHIPCAE_BUILD_TESTS=ON \
  -DCHIPCAE_ENABLE_MPI=ON -DCHIPCAE_ENABLE_HDF5=ON -DCHIPCAE_ENABLE_MFEM=ON \
  -DCHIPCAE_ENABLE_JSONCONS=ON -DMFEM_DIR="${MFEM_PREFIX:?}/lib/cmake/mfem" \
  -DHDF5_DIR="$HDF5_PREFIX/cmake" \
  -DCHIPCAE_REGION_UNION_CONVEX_REFERENCE="${REGION_REFERENCE:?}" \
  -DCHIPCAE_REGION_UNION_COMPARISON_BASE="${REGION_BASE_SHA:?}"
quiet_window || exit 2
cmake --build "$b" --target chipcae_test_vem_thin_amg -j2
quiet_window || exit 2
rc=0
python3 -B "$d/profile_run.py" collect --build "$b" --out "$out/baseline" --mode baseline || rc=$?
python3 -B "$d/profile_run.py" summarize --run "$out/baseline" --out "$out/baseline-summary.json"
# 不因失败自动重跑。原文核对成功、原门通过且资源合格时才派发副跑。
if python3 -B "$d/profile_run.py" verify --evidence "$out/baseline-summary.json" >"$out/baseline-verified.json" &&
   python3 - "$out/baseline-verified.json" <<'CHECK'
import json, sys
verdict = json.load(open(sys.argv[1]))
sys.exit(0 if verdict["valid"] and verdict["gate_passed"] else 1)
CHECK
then
  quiet_window || exit 2
  drc=0
  python3 -B "$d/profile_run.py" collect --build "$b" --out "$out/diagnostic" --mode diagnostic || drc=$?
  python3 -B "$d/profile_run.py" summarize --run "$out/diagnostic" --out "$out/diagnostic-summary.json"
fi
python3 -B "$d/test_profile_run.py"
python3 -m json.tool "$d/evidence.json" >/dev/null
git diff --check
test "$rc" -eq 0 || exit "$rc"
test "${drc:-0}" -eq 0 || exit "$drc"
```

采集器复用原预检；先 `ctest -N -V -R '^solve_vem_thin_amg_sym_spd$'` 并读取 JSON 注册，严格核对唯一测试、二进制/参数、标签、线程和 TIMEOUT。真实执行命令为：

```bash
ctest --test-dir "$b" -j1 -V --no-tests=error -R '^solve_vem_thin_amg_sym_spd$' --output-on-failure
```

`summarize` 可在 collect 非零后单独执行，输出返回码与结果不受总结命令的成功状态覆盖。每个输出目录必须不存在；诊断要求同级 `baseline/run.json` 已通过并复核该目录的资源记录，核对构建、库、预检、二进制与源哈希。JSONL 只容忍最后一条未完成记录，不丢弃已 flush 样本；重复、乱序、跨跑/PID/启动时间不匹配会报错。新采集的 host 行含 run_id；旧版未带身份的 host 行只按其所在 run 目录归属，不能将其拼入其他运行。外部 trace 可在仓外 `run.json` 的 trace 数组补充：kind=enter/return，span_id/parent_id，stage、tid、monotonic_ns 和上述完整身份键；不把 stdout 到达时间伪装成 trace。当前工具不会自动安装或注入追踪器。

`summarize` 默认写摘要，并把完整原始 JSON 和拆出的字段写到输出文件同级的 `<文件主名>-raw/`，可用 `--raw-dir` 指定仓外目录。写出严格限制摘要不超过 60000 字节，超限报错而不截断数值。已有文件内容不同会拒绝覆盖。仅整理现有证据时使用 `compact`，不执行求解器：

```bash
d=solvers/fem/docs/vem_thin_spd_profile
# RAW_EVIDENCE 指向本地归档目录，完整原始 evidence 已保存在其中。
python3 -B "$d/profile_run.py" compact \
  --input "${RAW_EVIDENCE:?}/evidence-original.json" \
  --out "$d/evidence.json" --raw-dir "$RAW_EVIDENCE"
python3 -B "$d/profile_run.py" verify \
  --evidence "$d/evidence.json" --raw-dir "$RAW_EVIDENCE"
python3 -m pytest "$d/test_profile_run.py" -q
python3 -m json.tool "$d/evidence.json" >/dev/null
```

`verify` 先用摘要检查原 600 s、返回码、完整性与资源否决条件，再核对所有本地文件的字节数和 SHA-256、拆出字段与完整原文的一致性，以及摘要全部保留值与原文的一致性。完整原文缺失、任一分拆文件缺失或哈希不符时，输出 `原始数据不可核`、`valid=false`、`gate_passed=false`，退出 1；不将摘要中保存的历史绿门当成此次验证通过。`validate_evidence(summary, raw_directory)` 同样必须找到并核对原文。结构校验 `valid=true` 也不替代原门：原门为红时 `gate_passed` 仍为 false。历史完整输入的原结构校验接口保持可用。


## 验证、偏离与交付边界

原先 40 项/52 处断言失败已转为通过，原断言未改、未删；此前补充 13 项注册漂移、proc/zombie、父子时间、脱敏、异常退出、校验与非有限失败值测试。上轮新增 6 项资源否决、恢复后保留越限、host/目标流隔离、host 运行身份/时序、离线 baseline 和校验器回归；先得到 13 处断言失败，修正后共 59 项，零失败、零跳过。非有限原始数值被保留为 null 加非有限原因，严格 `allow_nan=False`。未运行全量 CTest。clang-format 固定 23.1.5；改动没有 C/C++ 文件，`-i` 及 `--dry-run --Werror` 的改动文件列表为空，未把 Python 交给 C++ 格式器。

上轮在 `078e8ed85c232d9f8ff80443aec7244551d4ca5c` 上修正资源归因，未重跑数值测试，也未改写原始采样和日志。指定 Release 目标再次构建返回 0（无须重编译）；旧工件和采集时源码 SHA 保留，解析器/验收脚本 SHA、RED/GREEN 日志及两次离线摘要 SHA 记录于 `evidence.json` 的 `resource_gate_revision`。完整细分测量仍未完成，原两跑时间、数值和历史分类不变。

本轮从 `42582ba4` 继续修复缺内存字段的 MUST，新增 5 项回归，覆盖单个/两个字段缺失与 null、恢复后保留缺口、健康 host 不掩盖目标缺口、已知越限优先、校验器和离线读取 host。先复现 5 处断言失败及 4 处异常（旧实现对 null 比较抛错及缺新缺口字段），修复后 **64 项全部通过，零失败、零跳过**；原有 59 项测试保持不变。离线复核 72 项原工件哈希及三份冻结源哈希，两次原门判定、墙钟与数值均未改变；本轮工具、验收和摘要哈希另存 `missing_target_memory_revision`。构建派发前实测 load=6.68>6、MemAvailable=7939676 KiB，故本轮未派发 Release 构建或 CTest，未自动重试。相关测试选择器当前返回 `mesh_n8_thickness_cli_evidence`，也因同一次资源停手未派发；Python 验收不执行求解器，已独立完成。此轮仅离线修订，不声称新增数值执行或补齐细分测量。

shim 修订从合并后的 HEAD `a651481f6abf988fc291ea251aedb395c9853b05` 追加（初始工作树干净，未 rebase）。按 receiving-code-review 技能核对 DIAG-ACK 与实际 `_slot.sh` 链接后，新增 4 项测试：其他同名目录、目录外符号链接、合法 cmake 配合伪 ctest、核验失败及伪造绿门。前三项实际调用 collect/summarize，并确认伪工具没有执行、失败证据通过结构校验。最初新增测试得到 3 处断言失败；恢复旧父目录检查的变异验证也使全部三项采集回归失败。补充失败工件校验先复现 3 处断言失败，再保存独立核验工件。最终 **68 项全部通过，零错误、零跳过**，原有 64 项测试方法不变。Python 验收及这些合成拒绝测试均不启动求解器。

本轮派发前 load=27.42>6、MemAvailable=8560584 KiB；两个真实工具均解析至指定共享槽内的 `_slot.sh`。按同一次资源检查停止派发 Release 构建、相关 CTest 和原数值测试，未重试、未杀排队命令。相关选择器仍为 `^(mesh_n8_thickness_cli_evidence)$`，未派发全量 CTest。两跑仅重新离线总结，原 72 项工件和三份冻结源哈希复核；原门结果及 390.13/393.91 s 墙钟不变，不能算本轮运行。当前工具、RED/GREEN/变异日志、脱敏合成拒绝示例和离线摘要哈希记录在 `shim_path_revision`。clang-format 23.1.5 已核实；本轮无 C/C++ 文件，`-i` 和 `--dry-run --Werror` 无适用文件。新增固定 box 路径仅用于执行用户明确要求的共享槽信任根，文档与公开证据不披露私有路径。

相对原计划的偏离：首次诊断采集在派发测试前，因工具将同一完整 CTest 流重复解析而停止；保留 `diagnostic-parser-failure` 工件，新增回归测试后修正，原数值测试没有重复执行。复用已有 Release 构建而非另开构建目录，并保留现有 PieceUnion 配置前置条件；精确跟踪不可用，子阶段和分阶段资源对齐未完成；baseline 无周期性目标内存采样，借助原 HWM 字段、两次快照和 host 监视；离线解析/校验在基线期间继续完善，采集器 SHA 各自保留，两个程序运行的产品/注册/依赖输入保持独立锁定。排队后资源检查有轮询延迟，已明确上界；没有将该延迟或队列算入 CTest 墙钟。若基线未通过或资源停手，诊断不派发，这是 brief 停手规则的应用。未改产品、夹具、既有注册、数值阈值、预检或预算。

本次仅拆分 HEAD `2fff224bb1bd35d7ff7a18bad5b1beb69f4f2bdb` 上的既有 evidence，未重跑重型采集，未改变任何测量值或门值。摘要为 54944 字节。新增 6 项回归覆盖默认摘要写出、逐文件哈希/缺失否决、逐字节原文保存、摘要篡改否决和 60000 字节上限；测试使用合成输入，原有 68 项保留。历史三次修订的完整工具和验收清单改由本地 `revision_details.json` 保存。

关键工件 SHA-256（完整清单见本地 `artifact_manifest.json`，名称是仓外工件逻辑名）：

| 工件 | SHA-256 |
| --- | --- |
| acceptance.log | `9ef0f8549ff31d16150aa9aa136bba546a99221e26e1f5cf4f2cef2c10e79955` |
| baseline/ctest.log | `37cf53c30a3c35a1466abe128f31bac841fa1d0a03a42e9f1e4d28ebf7a14e71` |
| baseline/process-late.maps | `0704554e5b1d575e63710c5f526c31e11cd68166e81a717f6d824b78b906882e` |
| baseline/process.maps | `b356c358facb9fd3c3cf0ab598a0e483a04be2f29c35635376fd302dcd37d5a1` |
| baseline/run.json | `90fb3a93d0050a66f51e125f3f2f0f9009a0fe29d1e1af59e461e20f27f9f625` |
| diagnostic/ctest.log | `faf0dbb8670cdce42029397f92369ceb90e53b65efc3faee42cc8ab7b545bf21` |
| diagnostic/process.maps | `0d571cff5c58ffd227b88d5dbe8aa219ad3493bdf3195d1df9d9fb60178bb122` |
| diagnostic/run.json | `43d1fa3f0b3f4f0655fa61e68f3803b1447059b48e13f913bb07d310c2684f66` |
| diagnostic/samples.jsonl | `bb8a3d5ad7325939001be6d944953f1a995c6ef4d8bbb3187cbbe3add2e9663b` |
| historical-resource-excerpt.log | `5851e013e3d4cf3794b6c26c214b7d957e932d53d21f7eb0465fcd0f033f6efd` |
| historical-timeout-excerpt.log | `09dbe4b1c8294a96c418b00523b0aec18495e2130f46776173cc0237227e2500` |
| prepare.json | `6926b8d60140a39ddf7e264c9c005851ba4bf5ccb2b17391ca04b3193e2b8183` |
| shim-excerpt.log | `62249a59c08ff92131cded4e67699c8a40e0e0a08c284e5f4ba12e665a379c97` |


原始历史文件只在本地读取；历史 JSON 的 full-source 和 excerpt SHA 各自保留，没有把其他测试的 PASS 混作本项证据。公开报告不含机器名或私有绝对路径，不入库完整原始日志/映射。仍需 M3-LS 与首席决定是否在另一个资源窗口测得精确调用边界或开展后续优化，本卡不修改算法或原门。
