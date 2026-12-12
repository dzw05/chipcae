# PR482 粗层 LU 实板分辨率 Mac 实测：证据分支（只含输入与驱动，不含产品代码）

授权：Zhiwei 2026-12-12 20:27（Asia/Shanghai）「可以 mac 实测」；20:30 批准新增工作流 .github/workflows/mac-pr482-coarse-lu.yml、走只改 .github 的 PR、CI 全绿后合入、再在 Mac 跑一次。

## 内容
- `inputs/`：盒子 64×48 试跑的合成输入，12 个文件，原样复制自
  tasks/logs/solve-ls-femvem-pmg-colagg-product-evidence/real-plane-64x48/inputs/，
  与盒子试跑 provenance.json（ruling-delivery-real-plane-64x48）里记录的 sha256 逐个核对，0 个不一致。
  case.json：aligned_cartesian_cut，nx=64，ny=48，levels=0；热 fvm.conduction + 力学 fem_vem.solid，preconditioner=pmg_colagg，rtol=1e-12；profile_r1.json 为 ranks=1（np1）。
- `mac/coarse_metrics.cpp`：Mac 版粗层 LU 指标钩子（盒子版是 LD_PRELOAD；这里用 dyld 的 __DATA,__interpose，经 DYLD_INSERT_LIBRARIES 注入）。观测对象与输出字段与盒子版相同（前缀 vem_ 且 PC 为 LU 的 KSPSetUp：n、nnz、factor_nnz、setup_s 等）。
- `mac/run_monitored_mac.py`：Mac 版监控驱动（盒子版读 /proc，这里用 vm_stat、ps、wait4 的 ru_maxrss；macOS 上 ru_maxrss 单位是字节）。
- `mac/run.sh`：一次性运行脚本，无重试。命令与盒子试跑相同：`chipcae-solve --case case.json --profile profile_r1.json --out <目录>`，环境 OMP_NUM_THREADS=1、OPENBLAS_NUM_THREADS=1、PETSC_OPTIONS="-info :ksp"。
- `mac/summarize.py`：只摘录不判定，生成 summary.md（粗层 n/nnz/factor_nnz/factor 秒、峰值 RSS、热场 FVM_THERMAL_EXIT 含 rho_double（Dot2）、力学 KSP 收敛行等），原始日志另行上传。
- `SHA256SUMS`：上述输入与驱动文件的哈希，run.sh 开跑前用 shasum -a 256 -c 校验，不一致就不开跑（退出码 98）。

## 门与停线（与盒子版一致，只换平台取数方式）
- 开跑前：1 分钟负载 ≤ 6 且可用内存 ≥ 4 GiB；最多等 600 s，等不到则停线、不开跑（退出码 99）。
- 运行中：任一进程 RSS ≥ 15360 MiB（简报写明的真实板峰值门）或可用内存 < 4 GiB，立即终止并停线。
- 不换小网格、不改参数、不择优重跑；失败也只记录原始日志，由线性求解器验收。
- 其余既有门（真残差 ≤ 1e-12、max_iter 500 等）仍由产品与验收脚本执行，本驱动不做放宽。

## 与盒子版的已知差异（均为平台适配，需线性求解器复核）
1. 注入方式：LD_PRELOAD+dlsym → DYLD_INSERT_LIBRARIES+__interpose。
2. 内存取数：/proc/meminfo、/proc/<pid>/status → vm_stat（free+inactive+speculative+purgeable）、ps -axo rss；峰值另取 wait4 ru_maxrss。macOS 的“可用内存”口径与 Linux 的 MemAvailable 不同，4 GiB 下限是按同数值沿用。
3. 钩子里当前驻留内存改用 mach task_info。
4. 盒子试跑 PETSc/MPI 是 3.24.3 自编，Mac 用 chipcae-env 前缀里的 PETSc；版本与差异由运行记录里的 provenance-sha256.txt 与 host.txt 留证。

## 自测情况（盒子上，非 Mac）
- 监控驱动：用假 vm_stat 在 Linux 上跑通正常退出与超门停线两条路径（ru_maxrss 的字节单位只有 Mac 上才能核实）。
- 钩子：在盒子的 PETSc 头文件下用 g++ -Wall -Wextra -Wpedantic -fsyntax-only 通过（mach 头用占位桩）；**未在 Mac 上编译或运行，dylib 注入是否对 chipcae-solve 生效未验证**，首次 Mac 运行才是真实验证。
