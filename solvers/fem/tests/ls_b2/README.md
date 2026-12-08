# LS-B2 Q2 thin-layer benchmark

## Current implementation: revised B reference and refinement (2026-12-05)

实测状态：6 项 CTest 验收通过（含第 6 项 `solve_ls_b2_runner_acceptance`）。研究测量在 A 组 AR=33、t05l1
子运行耗时 600.02 秒时触发 brief 停手条件（观测峰值 RSS 954.45 MiB）。
本轮保留 60 项完整 A 子运行；第 61 项未生成 JSON，记缺失，剩余 A/B/C
不再开跑。完整三门结论、B 组内存斜率与 C 组填充拟合未完成。

The B gate is `pmg_colagg --variant colgmg_highar_ir`: three fixed Dot2
refinements, a double `MatMult` true residual ≤1e-12, total iterations ≤1000,
and displacement/PV differences ≤1e-6 against an independently computed
same-matrix LU solution with exactly three Dot2 refinements. This follows
Zhiwei's 2026-12-05 15:49 ruling. B's R1 and PV relative to the analytic
polynomial are observations. A/C correctness and every numerical threshold
retain the brief's values.

Small contains all eleven real runs. B `pbj` is 只记录、不作门 under Zhiwei's
08:39 ruling (`zhiwei-20261205-pbj-b`). Unrefined B `colgmg_highar` and B `lu`
are 只记录、不作门 under M3-LS [U-20261205-063], with distinct
`m3ls-u-20261205-063-colgmg-highar-b` and `m3ls-u-20261205-063-lu-b`
reasons. These three records still undergo complete schema/memory/counter
checks, accept only exits 0/5/6, and are never skipped. B GAMG/pbj observations
have `correct:null`; their residual, iteration, RSS and efficiency research
gates are still reported.

The driver implements Dot2 locally using TwoSum/TwoProd+FMA and public PETSc
APIs, as permitted by the brief, without private FVM headers. It follows the
same Ogita--Rump--Oishi formula as FVM `residual_dd.hpp` and is checked against
exact cancellation and product-roundoff fixtures in the RHS selftest.
The local implementation is shared by the LU reference and whole-column
corrections; it never replaces the protected double residual. LU starts from
zero independently, uses PETSc ND ordering without shift and reuses one factor
for exactly three corrections. Its third relative correction must be ≤1e-8
and its double residual ≤1e-12. The reference factor/KSP is destroyed before
setting up a whole-column hierarchy. Corrections reuse that component's KSP,
start from zero and consume the remaining 1000-step budget. Component options
remain at their defaults. Every refinement step reports both residuals, R1,
analytic PV, R2/PV, omega and per-step/cumulative iterations.

B LU references are restricted to ≤80,000 DOFs before JSON creation. The
8×6 kz1 and 16×12 kz1 reference/unrefined/refined triples are compulsory in
`--group-b`, independently of A method selection. They run first, serially,
with `suite=b_reference` and do not enter memory fits. Larger B sizes explicitly
report 未跑：LU 内存. The inverse norm estimator masks all constrained DOFs;
κ∞ and κ∞·2⁻⁵³ are observations. `peak_rss_mib` includes the reference phase;
`pc_setup` samples component setup after reference destruction. CTest serializes
the two LU-containing scripts, including under a parallel CTest wrapper.

Fresh results, final verification and any stop disposition are recorded below. Component E_count for the refined arm describes its initial component solve; cumulative LS-B2 efficiency includes all corrections.
Historical observations later in this document remain labelled as historical.

The benchmark's own reliable-restart loop uses the full remaining 1000-step
budget; stagnation does not impose an extra restart limit. The RHS selftest also
exercises this guard on a two-entry SPD diagonal using real CG, with a convergence
callback that reports a positive reason after each step. The explicit residual
guard rejects these iterates and reaches 1000 iterations and 999 restarts. This
does not change the whole-column component's default three-restart limit.

Research tables report each measured gate separately: a nonconverged run can
pass the RSS gate, and its efficiency gate is N/A. Correctness failure still
prevents total acceptance and selection for B. An invalid refinement record
stops the round before the next child, retaining its raw evidence.
The BAIJ block-size check is a fatal driver contract error, separate from
PETSc operations that genuinely report an unsupported matrix format.
Only a BAIJ exit 2 whose JSON error starts with `PETSC_ERR_SUP: ` is recorded
as `实测：PETSc 不支持`. The driver emits this marker only for PETSc's
`PETSC_ERR_SUP` error code and preserves the original error text after it.
Other exit-2 failures, including missing JSON, stop the round.
CTest also runs the runner's regression checks as `solve_ls_b2_runner_acceptance`,
in addition to the five numerical acceptance tests, for six acceptance CTests in total.
The benchmark and all six registrations live in the owning FEM module. Its
module-private `colgmg_highar.hpp` access follows `tests/colgmg_highar.cpp`; no
public interface is added. The runner and diagnostic scripts remain together.
The runner writes an atomic journal before and after each child, preserving
completed measurements if a session is interrupted. A resource-limit stop
records the elapsed time and observed peak RSS before ending the round.



<!-- LS-B2 CURRENT MEASUREMENTS BEGIN -->

## 实测：本轮 small 与验证

Release、PETSc 3.26.1、串行 MFEM、OMP_NUM_THREADS=1。small 每项一次，以下不是三次中位数。
6 个 CTest 全过（原 5 项数值验收计时保留：串行配置，68.58 s）；small 57.02 s。RHS 自检另核对满 1000 步 / 999 次重启。
第 6 项 `solve_ls_b2_runner_acceptance` 通过（30/30）；原测量时的 Runner 自检 29/29；诊断分析自检 4/4；46 项非法 CLI 全过。clang-format 23.1.5 与空白检查通过。
protected residual=1e-12、R2/PV=1e-6、1000 步、RSS=15360 MiB、E_solve=15 均未改。
B 精化运行的效率门仍如实判 FAIL，不把 small 正确性通过写成三门同过。

## LS-B2 synthetic benchmark

实测: raw child results and timing medians; missing runs remain failures.


### Runs

| suite/case/config | status | exits | gate_role | record_only_reason | converged | correct | ksp_reason | n_dof | nnz | iterations | restarts | true_rel_residual | omega_inf | digits | setup_seconds | solve_seconds | wu_seconds | wu_per_digit | setup_wu | peak_rss_mib | operator_complexity | energy_err_exact | energy_err_hs_estimate | r1_max_rel_err | pv_rel_err_exact | r2_max_rel_diff | r2_pv_rel_diff | error | repeatability |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'lu', None, 'aij', False) | 实测 | [0] | gate | N/A | PASS | PASS | 2 | 6075 | 950677 | 1 | 0 | 1.0401121e-13 | 3.6905653e-16 | 12.98292 | 0.3201373 | 0.008007073 | 0.001720691 | N/A | 186.05159 | 77.757812 | N/A | 3.9771723e-12 | N/A | 2.877717e-11 | 4.9133992e-11 | N/A | N/A | N/A | {'iterations': [1], 'max_difference': 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg', None, 'aij', False) | 实测 | [0] | gate | N/A | PASS | PASS | 2 | 6075 | 950677 | 149 | 0 | 7.5867263e-13 | 1.3348601e-15 | 12.119946 | 0.11418285 | 0.37841252 | 0.0004443985 | 70.257428 | 256.93797 | 86.964844 | 1.0071949 | 3.2385116e-12 | 0 | 2.2297189e-11 | 3.4118857e-11 | 6.753515e-12 | 1.5015136e-11 | N/A | {'iterations': [149], 'max_difference': 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | 实测 | [0] | gate | N/A | PASS | PASS | 2 | 6075 | 950677 | 80 | 0 | 8.7474145e-13 | 1.0943085e-15 | 12.05812 | 0.29095207 | 1.2697176 | 0.001759753 | 59.837825 | 165.33688 | 87.636719 | 1.1940722 | 3.4636387e-12 | 0 | 2.3688122e-11 | 3.5690201e-11 | 5.4091832e-12 | 1.3443792e-11 | N/A | {'iterations': [80], 'max_difference': 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | 实测 | [0] | gate | N/A | PASS | PASS | 2 | 6075 | 950677 | 53 | 0 | 2.6669067e-13 | 5.2672287e-16 | 12.573992 | 0.37423804 | 1.6463905 | 0.001417857 | 92.347945 | 263.94625 | 205.17969 | N/A | 3.4065407e-12 | 0 | 2.5594741e-11 | 3.92508e-11 | 3.8943754e-12 | 9.8831927e-12 | N/A | {'iterations': [53], 'max_difference': 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | 实测 | [0] | gate | N/A | PASS | PASS | 2 | 6075 | 950677 | 36 | 0 | 9.8980405e-13 | 1.4316341e-15 | 12.004451 | 0.038963012 | 0.28848529 | 0.0010247885 | 23.450232 | 38.02054 | 84.46875 | 1.1097923 | 3.5165935e-12 | 0 | 2.4920407e-11 | 3.6481866e-11 | 4.4690419e-12 | 1.2652127e-11 | N/A | {'iterations': [36], 'max_difference': 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | 实测 | [0] | gate | N/A | PASS | PASS | 2 | 6075 | 950677 | 37 | 0 | 5.4890323e-13 | 9.3238593e-16 | 12.260504 | 0.026754456 | 0.13755632 | 0.0004812805 | 23.3117 | 55.590152 | 84.25 | 1.1097923 | 3.1591514e-12 | 0 | 2.3364833e-11 | 3.4594802e-11 | 6.0262717e-12 | 1.4539191e-11 | N/A | {'iterations': [37], 'max_difference': 0} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'pbj', 'aij', False) | 实测 | [6] | record_only | zhiwei-20261205-pbj-b | FAIL | N/A | -3 | 5859 | 898413 | 1000 | 0 | 1.97573e-07 | 2.5725267e-10 | 6.7042724 | 0.037168213 | 7.4850334 | 0.000613136 | N/A | 60.619851 | 59.15625 | 1.119956 | 6.9997324e-06 | 1.3103033e-06 | 0.00030253569 | 0.00084694789 | N/A | N/A | N/A | {'iterations': [1000], 'max_difference': 0} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False) | 实测 | [0] | record_only | m3ls-u-20261205-063-colgmg-highar-b | PASS | PASS | 2 | 5859 | 898413 | 18 | 0 | 7.2490123e-13 | 2.0536569e-15 | 12.139721 | 0.037632537 | 0.16464054 | 0.00154437 | 8.7816619 | 24.367565 | 73.707031 | 1.0235738 | 2.7959995e-09 | 0 | 2.7551894e-06 | 1.8531248e-06 | 1.8823831e-07 | 2.4558792e-07 | N/A | {'iterations': [18], 'max_difference': 0} |
| ('small', 'B', 4, 3, 1, 167, 47, 'lu', None, 'aij', False) | 实测 | [0] | record_only | m3ls-u-20261205-063-lu-b | PASS | N/A | 4 | 5859 | 898413 | 4 | 0 | 3.5362648e-14 | 7.2175579e-17 | 13.451455 | 0.29857622 | 0.030953583 | 0.00151022 | N/A | 197.70379 | 73.441406 | N/A | 2.6356971e-09 | N/A | 2.5669508e-06 | 1.6075365e-06 | N/A | N/A | N/A | {'iterations': [4], 'max_difference': 0} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | 实测 | [0] | gate | N/A | PASS | PASS | 2 | 5859 | 898413 | 77 | 0 | 3.5362648e-14 | 7.2175579e-17 | 13.451455 | 0.037379603 | 0.6887774 | 0.0015012895 | 34.107129 | 24.898331 | 73.613281 | 1.0235738 | 2.6356971e-09 | 0 | 2.5669508e-06 | 1.6075365e-06 | 2.377519e-23 | 0 | N/A | {'iterations': [77], 'max_difference': 0} |

B pmg_colagg pbj: 只记录、不作门（small 中不作门）；研究三门照常列出。

B colgmg_highar: 只记录、不作门（M3-LS [U-20261205-063]：被测方法换成带精化的版本，不是放宽门）。
B lu: 只记录、不作门（M3-LS [U-20261205-063]：对照，坐实 LU 是否同样过不了 R1）。
B colgmg_highar_ir: 须过项，R2/PV 对同矩阵 LU 精化解 ≤1e-6（Zhiwei 2026-12-05 15:49）；R1/PV 对解析解只记录。

### B 组组装舍入下限

实测；组装舍入下限是组装与几何的属性，已转连续介质求解器（Zhiwei 2026-12-05 15:49）。不外推实板 κ。

| case/config | lu_ref_r1_max_rel_err | lu_ref_pv_rel_err | kappa_inf_est | kappa_u | lu_ref_last_correction_rel |
| --- | --- | --- | --- | --- | --- |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False) | 2.5669508e-06 | 1.6075365e-06 | 1.2766759e+11 | 1.417395e-05 | 9.3466537e-17 |
| ('small', 'B', 4, 3, 1, 167, 47, 'lu', None, 'aij', False) | 2.5669508e-06 | 1.6075365e-06 | 1.2766759e+11 | 1.417395e-05 | 9.3466537e-17 |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | 2.5669508e-06 | 1.6075365e-06 | 1.2766759e+11 | 1.417395e-05 | 9.3466537e-17 |

16×12 kz2、32×24 kz1、24×18 kz2：未跑：LU 内存超出运行安全上限 4096 MiB（16×12 kz2 已实测超限，其余推断）。

### B 组 R2/PV 门

| case/config | gate_role | r2_max_rel_diff | r2_pv_rel_diff | true_rel_residual | iterations | correct |
| --- | --- | --- | --- | --- | --- | --- |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False) | record_only | 1.8823831e-07 | 2.4558792e-07 | 7.2490123e-13 | 18 | PASS |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | gate | 2.377519e-23 | 0 | 3.5362648e-14 | 77 | PASS |

### IR log

| case/config | step | ksp_iterations | iterations | true_rel_residual | true_rel_residual_dot2 | r1_max_rel_err | pv_rel_err_exact | r2_max_rel_diff | r2_pv_rel_diff | omega_inf |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | 0 | 18 | 18 | 7.2490123e-13 | 7.2358477e-13 | 2.7551894e-06 | 1.8531248e-06 | 1.8823831e-07 | 2.4558792e-07 | 2.0536569e-15 |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | 1 | 23 | 41 | 3.3208673e-14 | 9.826396e-15 | 2.5669508e-06 | 1.6075365e-06 | 2.9916112e-15 | 5.9832282e-16 | 6.8106968e-17 |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | 2 | 18 | 59 | 3.5362648e-14 | 1.0383582e-14 | 2.5669508e-06 | 1.6075365e-06 | 1.1887595e-23 | 0 | 7.2175579e-17 |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | 3 | 18 | 77 | 3.5362648e-14 | 1.0383582e-14 | 2.5669508e-06 | 1.6075365e-06 | 2.377519e-23 | 0 | 7.2175579e-17 |

| whole-column run | component E_count (highar-alt gate; not an LS-B2 gate) |
| --- | --- |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False) | 11.332552 |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | 11.332552 |

### Three gates

Correctness is required before gates; unavailable A robustness baselines are N/A.
Memory PASS at these sizes: 过（本卡规模恒过；实板内存门以 K1/E8 为准）.

| case/config | a① | a② | a③ | b | c | 三门同过 |
| --- | --- | --- | --- | --- | --- | --- |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'lu', None, 'aij', False) | N/A | N/A | N/A | N/A | N/A | N/A |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg', None, 'aij', False) | PASS | N/A | N/A | PASS | FAIL | FAIL |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | PASS | N/A | N/A | PASS | FAIL | FAIL |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | PASS | N/A | N/A | PASS | FAIL | FAIL |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | PASS | N/A | N/A | PASS | FAIL | FAIL |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | PASS | N/A | N/A | PASS | FAIL | FAIL |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'pbj', 'aij', False) | FAIL | N/A | N/A | PASS | N/A | FAIL |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False) | PASS | N/A | N/A | PASS | PASS | N/A |
| ('small', 'B', 4, 3, 1, 167, 47, 'lu', None, 'aij', False) | N/A | N/A | N/A | N/A | N/A | N/A |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | PASS | N/A | N/A | PASS | FAIL | FAIL |

无方法三门同过

### A iteration robustness ratios

AR ratios use E ratio 1; contrast ratios use AR 33. High-contrast aspect-ratio sweeps were not prescribed.

| method | variant | baseline (AR,E) | target (AR,E) | N target/N base | ≤1.5 |
| --- | --- | --- | --- | --- | --- |
| gamg | N/A | (3.3, 1) | (33, 1) | N/A | N/A |
| gamg | N/A | (3.3, 1) | (167, 1) | N/A | N/A |
| gamg | N/A | (33, 1) | (33, 47000) | N/A | N/A |
| gamg_tuned | t01 | (3.3, 1) | (33, 1) | N/A | N/A |
| gamg_tuned | t01 | (3.3, 1) | (167, 1) | N/A | N/A |
| gamg_tuned | t01 | (33, 1) | (33, 47000) | N/A | N/A |
| gamg_tuned | t05 | (3.3, 1) | (33, 1) | N/A | N/A |
| gamg_tuned | t05 | (3.3, 1) | (167, 1) | N/A | N/A |
| gamg_tuned | t05 | (33, 1) | (33, 47000) | N/A | N/A |
| gamg_tuned | t01l1（实测，根因待确认） | (3.3, 1) | (33, 1) | N/A | N/A |
| gamg_tuned | t01l1（实测，根因待确认） | (3.3, 1) | (167, 1) | N/A | N/A |
| gamg_tuned | t01l1（实测，根因待确认） | (33, 1) | (33, 47000) | N/A | N/A |
| gamg_tuned | t05l1（实测，根因待确认） | (3.3, 1) | (33, 1) | N/A | N/A |
| gamg_tuned | t05l1（实测，根因待确认） | (3.3, 1) | (167, 1) | N/A | N/A |
| gamg_tuned | t05l1（实测，根因待确认） | (33, 1) | (33, 47000) | N/A | N/A |
| boomeramg | s05 | (3.3, 1) | (33, 1) | N/A | N/A |
| boomeramg | s05 | (3.3, 1) | (167, 1) | N/A | N/A |
| boomeramg | s05 | (33, 1) | (33, 47000) | N/A | N/A |
| boomeramg | s08 | (3.3, 1) | (33, 1) | N/A | N/A |
| boomeramg | s08 | (3.3, 1) | (167, 1) | N/A | N/A |
| boomeramg | s08 | (33, 1) | (33, 47000) | N/A | N/A |
| pmg_colagg | pbj | (3.3, 1) | (33, 1) | N/A | N/A |
| pmg_colagg | pbj | (3.3, 1) | (167, 1) | N/A | N/A |
| pmg_colagg | pbj | (33, 1) | (33, 47000) | N/A | N/A |
| pmg_colagg | sj | (3.3, 1) | (33, 1) | N/A | N/A |
| pmg_colagg | sj | (3.3, 1) | (167, 1) | N/A | N/A |
| pmg_colagg | sj | (33, 1) | (33, 47000) | N/A | N/A |

### Floors

| case/config | status | floor_measured_min | floor_last20_min | floor_last20_max | x_iterate_max_norm_inf | floor_theory | floor_kappa_bound | kappa_inf_est |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | 实测 | 9.8980405e-13 | 9.8980405e-13 | 1.0846455e-06 | 0.0027510585 | 1.4325624e-14 | N/A | N/A |

### Memory and AIJ/BAIJ

Raw PETSc bytes and formula estimates are separate; peak RSS includes every allocation in the child, including reference LU.

MatGetInfo/formula discrepancy >10%: ('small', 'A', 12, 4, 2, 3.3, 1, 'lu', None, 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg', None, 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('small', 'A', 12, 4, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'pbj', 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('small', 'B', 4, 3, 1, 167, 47, 'lu', None, 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False); raw values retained.

| case/config | memory component | bytes / bytes_per_dof / formula / checkpoints |
| --- | --- | --- |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'lu', None, 'aij', False) | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'lu', None, 'aij', False) | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'lu', None, 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'lu', None, 'aij', False) | pc_interp | null |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'lu', None, 'aij', False) | pc_levels | null |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'lu', None, 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'lu', None, 'aij', False) | rss_checkpoints | {"mesh_fes": 29532160, "mfem_assembled": 42733568, "mfem_released": 43716608, "pc_setup": 81936384, "petsc_copied": 55062528, "solve": 81936384} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg', None, 'aij', False) | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg', None, 'aij', False) | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg', None, 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg', None, 'aij', False) | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg', None, 'aij', False) | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg', None, 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg', None, 'aij', False) | rss_checkpoints | {"mesh_fes": 29601792, "mfem_assembled": 42754048, "mfem_released": 43737088, "pc_setup": 54386688, "petsc_copied": 55083008, "solve": 54386688} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | rss_checkpoints | {"mesh_fes": 29552640, "mfem_assembled": 42754048, "mfem_released": 43737088, "pc_setup": 54366208, "petsc_copied": 55083008, "solve": 54513664} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | pc_coarse_factor | null |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | pc_interp | null |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | pc_levels | null |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | rss_checkpoints | {"mesh_fes": 29675520, "mfem_assembled": 42754048, "mfem_released": 43737088, "pc_setup": 182427648, "petsc_copied": 55083008, "solve": 182431744} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | rss_checkpoints | {"mesh_fes": 29532160, "mfem_assembled": 42680320, "mfem_released": 43651072, "pc_setup": 51257344, "petsc_copied": 55009280, "solve": 51257344} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | rss_checkpoints | {"mesh_fes": 29675520, "mfem_assembled": 42762240, "mfem_released": 43745280, "pc_setup": 50999296, "petsc_copied": 55091200, "solve": 50999296} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'pbj', 'aij', False) | krylov | {"bytes": 281232, "bytes_per_dof": 48} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'pbj', 'aij', False) | mfem_sparse | {"bytes": 10804396, "bytes_per_dof": 1844.068271036013} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'pbj', 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'pbj', 'aij', False) | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'pbj', 'aij', False) | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'pbj', 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 10804396} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'pbj', 'aij', False) | rss_checkpoints | {"mesh_fes": 29638656, "mfem_assembled": 43016192, "mfem_released": 43999232, "pc_setup": 51470336, "petsc_copied": 54718464, "solve": 51470336} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False) | krylov | {"bytes": 281232, "bytes_per_dof": 48} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False) | mfem_sparse | {"bytes": 10804396, "bytes_per_dof": 1844.068271036013} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False) | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False) | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 10804396} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False) | rss_checkpoints | {"mesh_fes": 29646848, "mfem_assembled": 42958848, "mfem_released": 43941888, "pc_setup": 52453376, "petsc_copied": 54661120, "solve": 52568064} |
| ('small', 'B', 4, 3, 1, 167, 47, 'lu', None, 'aij', False) | krylov | {"bytes": 281232, "bytes_per_dof": 48} |
| ('small', 'B', 4, 3, 1, 167, 47, 'lu', None, 'aij', False) | mfem_sparse | {"bytes": 10804396, "bytes_per_dof": 1844.068271036013} |
| ('small', 'B', 4, 3, 1, 167, 47, 'lu', None, 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'B', 4, 3, 1, 167, 47, 'lu', None, 'aij', False) | pc_interp | null |
| ('small', 'B', 4, 3, 1, 167, 47, 'lu', None, 'aij', False) | pc_levels | null |
| ('small', 'B', 4, 3, 1, 167, 47, 'lu', None, 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 10804396} |
| ('small', 'B', 4, 3, 1, 167, 47, 'lu', None, 'aij', False) | rss_checkpoints | {"mesh_fes": 29634560, "mfem_assembled": 42946560, "mfem_released": 43929600, "pc_setup": 77496320, "petsc_copied": 54648832, "solve": 77619200} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | krylov | {"bytes": 281232, "bytes_per_dof": 48} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | mfem_sparse | {"bytes": 10804396, "bytes_per_dof": 1844.068271036013} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 10804396} |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | rss_checkpoints | {"mesh_fes": 29540352, "mfem_assembled": 42921984, "mfem_released": 43892736, "pc_setup": 52224000, "petsc_copied": 54624256, "solve": 52486144} |

| case/config | matrix bytes/DOF (MatGetInfo) | matrix formula bytes/DOF | PC bytes/DOF (MatGetInfo; null if unavailable) | peak RSS bytes/DOF |
| --- | --- | --- | --- | --- |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'lu', None, 'aij', False) | 0 | 1881.8812 | N/A | 13421.395 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg', None, 'aij', False) | 0 | 1881.8812 | 0 | 15010.576 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | 0 | 1881.8812 | 0 | 15126.545 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | 0 | 1881.8812 | N/A | 35415.061 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | 0 | 1881.8812 | 0 | 14579.737 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | 0 | 1881.8812 | 0 | 14541.98 |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'pbj', 'aij', False) | 0 | 1844.0683 | 0 | 10587.101 |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False) | 0 | 1844.0683 | 0 | 13191.231 |
| ('small', 'B', 4, 3, 1, 167, 47, 'lu', None, 'aij', False) | 0 | 1844.0683 | N/A | 13143.693 |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | 0 | 1844.0683 | 0 | 13174.453 |

### Per-level operations

| case/config | coarse_solve_calls | coarse_solve_seconds | interp_calls | interp_restrict_calls | interp_restrict_seconds | interp_seconds | level | n_rows | nnz | residual_calls | residual_seconds | restrict_calls | restrict_seconds | smooth_calls | smooth_matmult_calls | smooth_seconds |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg', None, 'aij', False) | 149 | 0.001180569 | N/A | N/A | N/A | N/A | 0 | 12 | 144 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg', None, 'aij', False) | N/A | N/A | N/A | 298 | 0.00040366 | N/A | 1 | 96 | 6696 | 149 | 0.000413101 | N/A | N/A | 298 | N/A | 0.002360535 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg', None, 'aij', False) | N/A | N/A | N/A | 298 | 0.016135226 | N/A | 2 | 6075 | 950677 | 149 | 0.068859362 | N/A | N/A | 298 | N/A | 0.21700169 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | 80 | 0.001105511 | N/A | N/A | N/A | N/A | 0 | 12 | 144 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 160 | 0.000260755 | N/A | 1 | 78 | 6084 | 80 | 0.000794672 | N/A | N/A | 160 | N/A | 0.004670064 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 160 | 0.003057696 | N/A | 2 | 588 | 178272 | 80 | 0.017206137 | N/A | N/A | 160 | N/A | 0.11234692 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 160 | 0.026522243 | N/A | 3 | 6075 | 950677 | 80 | 0.15302839 | N/A | N/A | 160 | N/A | 0.79500484 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | 36 | 0.004718031 | N/A | N/A | N/A | N/A | 0 | 650 | 48100 | 0 | 0 | N/A | N/A | 0 | 0 | 0 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | N/A | N/A | 36 | N/A | N/A | 7.3084e-05 | 1 | 975 | 56277 | 36 | 0.001280184 | 36 | 0.00010175 | 72 | 180 | 0.006622502 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | N/A | N/A | 36 | N/A | N/A | 0.000439745 | 2 | 6075 | 950677 | 36 | 0.038818257 | 36 | 0.000694365 | 72 | 180 | 0.19580381 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | 37 | 0.001794105 | N/A | N/A | N/A | N/A | 0 | 650 | 48100 | 0 | 0 | N/A | N/A | 0 | 0 | 0 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | N/A | N/A | 37 | N/A | N/A | 5.9169e-05 | 1 | 975 | 56277 | 37 | 0.000620382 | 37 | 8.6378e-05 | 74 | 185 | 0.00383998 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | N/A | N/A | 37 | N/A | N/A | 0.000441991 | 2 | 6075 | 950677 | 37 | 0.018089466 | 37 | 0.000627664 | 74 | 185 | 0.092669025 |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'pbj', 'aij', False) | 1001 | 0.17336671 | N/A | N/A | N/A | N/A | 0 | 940 | 53950 | 0 | 0 | N/A | N/A | 0 | 0 | 0 |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'pbj', 'aij', False) | N/A | N/A | 1001 | N/A | N/A | 0.001550186 | 1 | 960 | 53820 | 1001 | 0.0439946 | 1001 | 0.002092489 | 2002 | 5005 | 0.23610513 |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'pbj', 'aij', False) | N/A | N/A | 1001 | N/A | N/A | 0.011839066 | 2 | 5859 | 898413 | 1001 | 0.99106673 | 1001 | 0.017220463 | 2002 | 5005 | 4.997325 |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False) | 18 | N/A | N/A | N/A | N/A | N/A | 0 | 321 | 21179 | N/A | N/A | N/A | N/A | N/A | N/A | N/A |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False) | N/A | N/A | N/A | N/A | N/A | N/A | 1 | 5859 | 898413 | N/A | N/A | N/A | N/A | 36 | N/A | N/A |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | 77 | N/A | N/A | N/A | N/A | N/A | 0 | 321 | 21179 | N/A | N/A | N/A | N/A | N/A | N/A | N/A |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | N/A | N/A | N/A | N/A | N/A | N/A | 1 | 5859 | 898413 | N/A | N/A | N/A | N/A | 154 | N/A | N/A |

### pbj/sj and WU per iteration

The approximately 28-step budget is an estimate, not a gate. Scalar-diagonal sufficiency is determined only by the reported sj measurements.

| case/config | iterations | WU/iteration | 28-step estimate | fine calls | fine seconds | outer calls | outer seconds |
| --- | --- | --- | --- | --- | --- | --- | --- |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | 36 | 7.8196431 | FAIL | 252 | 0.26889348 | 36 | 0.038316968 |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | 37 | 7.7246811 | FAIL | 259 | 0.12623216 | 37 | 0.018163865 |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'pbj', 'aij', False) | 1000 | 12.207787 | FAIL | 7006 | 6.8715528 | 1000 | 0.97786107 |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False) | 18 | 5.922607 | PASS | N/A | N/A | N/A | N/A |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | 77 | 5.9583185 | FAIL | N/A | N/A | N/A | N/A |

inference (no WU′ substituted): `solve_seconds′ = solve_seconds − fine_matmult_seconds + fine_matmult_calls·WU′`; `E_solve′ = solve_seconds′/(WU′·digits)`.

### B memory fits

inference: intercept c0 and slope c1 in bytes/DOF; compare 3–5 KB/DOF and 7.7 KB/DOF estimates. Extrapolations require K1/E8 Mac measurement.

| config | component | c0 bytes | c1 bytes/DOF | inference kz1 bytes | inference kz2 bytes |
| --- | --- | --- | --- | --- | --- |

### C coarse LU fill

| coarse_n | coarse_nnz | coarse_columns | coarse_factor_nnz | coarse_factor_bytes | coarse_factor_seconds |
| --- | --- | --- | --- | --- | --- |

### Runtime conditions

| case/config | conditions | child RSS observed MiB | error |
| --- | --- | --- | --- |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'lu', None, 'aij', False) | [{'time': 1796483224.0545986, 'available_bytes': 9822810112, 'required_bytes': 4294967296.0, 'load_average': [1.78369140625, 2.09814453125, 2.640625]}] | 78.140625 |  |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg', None, 'aij', False) | [{'time': 1796483226.1181266, 'available_bytes': 9837244416, 'required_bytes': 4392809267.2, 'load_average': [1.640625, 2.06298828125, 2.6259765625]}] | 85.839844 |  |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | [{'time': 1796483228.586327, 'available_bytes': 9790980096, 'required_bytes': 4404394393.6, 'load_average': [1.640625, 2.06298828125, 2.6259765625]}] | 88.101562 |  |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | [{'time': 1796483232.2591832, 'available_bytes': 9789796352, 'required_bytes': 4405239808.0, 'load_average': [1.74951171875, 2.07861328125, 2.62841796875]}] | 205.96875 |  |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | [{'time': 1796483236.434657, 'available_bytes': 9917415424, 'required_bytes': 4553143091.2, 'load_average': [1.93017578125, 2.11083984375, 2.63623046875]}] | 85.023438 |  |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | [{'time': 1796483238.9038813, 'available_bytes': 9964146688, 'required_bytes': 4401253580.8, 'load_average': [1.93017578125, 2.11083984375, 2.63623046875]}] | 84.6875 |  |
| ('small', 'A', 12, 4, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | [{'time': 1796483241.172411, 'available_bytes': 10004783104, 'required_bytes': 4400978329.6, 'load_average': [2.17626953125, 2.1591796875, 2.6494140625]}] | 84.449219 |  |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'pbj', 'aij', False) | [{'time': 1796483243.4965594, 'available_bytes': 9220784128, 'required_bytes': 4397972258.816, 'load_average': [2.17626953125, 2.1591796875, 2.6494140625]}] | 59.15625 |  |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar', 'aij', False) | [{'time': 1796483252.7641194, 'available_bytes': 8341458944, 'required_bytes': 4369403084.8, 'load_average': [2.53759765625, 2.23681640625, 2.66943359375]}] | 73.980469 | colgmg_highar record true_rel_residual=7.2490123487783774e-13; driver true_rel_residual=7.2490123487783774e-13; E_count=11.332552449170441  |
| ('small', 'B', 4, 3, 1, 167, 47, 'lu', None, 'aij', False) | [{'time': 1796483255.0940504, 'available_bytes': 8079958016, 'required_bytes': 4387712204.8, 'load_average': [2.65478515625, 2.26611328125, 2.6767578125]}] | 74.023438 |  |
| ('small', 'B', 4, 3, 1, 167, 47, 'pmg_colagg', 'colgmg_highar_ir', 'aij', False) | [{'time': 1796483257.2176938, 'available_bytes': 7896313856, 'required_bytes': 4387377971.2, 'load_average': [2.65478515625, 2.26611328125, 2.6767578125]}] | 73.902344 | colgmg_highar record true_rel_residual=7.2490123487783774e-13; driver true_rel_residual=7.2490123487783774e-13; E_count=11.332552449170441  |

## 实测：本轮 GAMG 零主元诊断

E1–E4、L1/L5 完整诊断退出 0。E1 四项判读全真，E2J/E2S 符合先验预言；
t01/t01l1 与 t05/t05l1 的层级与 OC 逐位相同。带/不带诊断的 t01l1 小网格 OC 亦相同。
PETSc 3.26.1 GAMG 单结点聚合零列缺陷未修复；M3-LS 尚未归档 RESULTS.md，
t01l1/t05l1 的结果仍标「实测，根因待确认」。下表与全部谱/块表来自本轮仓库内诊断驱动。

## GAMG 零主元诊断

实测；t01l1/t05l1：测量变体（l1-Jacobi，不修复单结点聚合零列）；实测，根因待确认。
PETSc 3.26.1 GAMG 单结点聚合零列缺陷未修复。


| case | exit | layer rows fine→coarse | OC | reason | iterations | peak MiB | histogram | zero columns | E1 interpretations | error |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| E1 | 6 | [6075, 588, 78, 12] | 1.1940722 | -11 | 0 | 88.851562 | {1: 11, 2: 8, 3: 2, 4: 4, 6: 7, 7: 4, 8: 9, 9: 2, 10: 1, 11: 2, 12: 2, 14: 3, 15: 1, 17: 2, 18: 1, 19: 2, 20: 1, 23: 2, 24: 3, 25: 1, 27: 2, 28: 1, 30: 1, 33: 1, 34: 1, 35: 3, 37: 1, 39: 1, 41: 1, 42: 2, 43: 3, 44: 1, 49: 1, 51: 1, 52: 1, 53: 1, 58: 1, 64: 1, 65: 1, 67: 1, 73: 1, 74: 1, 91: 1, 94: 1} | 33 | [True, True, True, True] | PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
| E2J | 0 | [6075, 588, 78, 12] | 1.1940722 | 2 | 68 | 87.570312 | {1: 11, 2: 8, 3: 2, 4: 4, 6: 7, 7: 4, 8: 9, 9: 2, 10: 1, 11: 2, 12: 2, 14: 3, 15: 1, 17: 2, 18: 1, 19: 2, 20: 1, 23: 2, 24: 3, 25: 1, 27: 2, 28: 1, 30: 1, 33: 1, 34: 1, 35: 3, 37: 1, 39: 1, 41: 1, 42: 2, 43: 3, 44: 1, 49: 1, 51: 1, 52: 1, 53: 1, 58: 1, 64: 1, 65: 1, 67: 1, 73: 1, 74: 1, 91: 1, 94: 1} | 33 | [True, True, False, True] | N/A |
| E2S | 6 | [6075, 588, 78, 12] | 1.1940722 | -11 | 0 | 88.566406 | {1: 11, 2: 8, 3: 2, 4: 4, 6: 7, 7: 4, 8: 9, 9: 2, 10: 1, 11: 2, 12: 2, 14: 3, 15: 1, 17: 2, 18: 1, 19: 2, 20: 1, 23: 2, 24: 3, 25: 1, 27: 2, 28: 1, 30: 1, 33: 1, 34: 1, 35: 3, 37: 1, 39: 1, 41: 1, 42: 2, 43: 3, 44: 1, 49: 1, 51: 1, 52: 1, 53: 1, 58: 1, 64: 1, 65: 1, 67: 1, 73: 1, 74: 1, 91: 1, 94: 1} | 33 | [True, True, False, True] | PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
| E3A | 0 | [6075, 108, 18] | 1.0092019 | 2 | 107 | 87.496094 | {25: 1, 27: 1, 43: 2, 61: 1, 65: 1, 74: 1, 77: 1, 93: 1, 105: 1, 116: 1, 125: 1, 147: 1, 159: 1, 185: 1, 196: 1, 236: 1, 247: 1} | 0 | [False, True, False, True] | N/A |
| E3M | 6 | [6075, 1152, 138, 24] | 1.7146781 | -11 | 0 | 96.777344 | {1: 7, 2: 24, 3: 8, 4: 5, 5: 13, 6: 25, 7: 5, 8: 4, 9: 15, 10: 6, 12: 12, 13: 3, 14: 4, 15: 4, 16: 3, 17: 21, 18: 3, 19: 2, 20: 8, 21: 1, 23: 2, 24: 1, 25: 15, 26: 1} | 21 | [True, True, True, True] | PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
| E4 | 6 | [6075, 1416, 288, 102, 36] | 2.1099417 | -11 | 0 | 104.15234 | {1: 36, 2: 32, 3: 15, 4: 11, 5: 15, 6: 10, 7: 14, 8: 5, 9: 11, 10: 5, 11: 13, 12: 9, 13: 5, 14: 5, 15: 7, 16: 6, 17: 3, 18: 4, 19: 6, 20: 2, 21: 1, 22: 5, 23: 3, 24: 1, 25: 2, 26: 1, 27: 6, 28: 2, 31: 1} | 108 | [True, True, True, True] | PETSc preconditioner setup failed; level=1 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=3 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
| L1 | 0 | [6075, 588, 78, 12] | 1.1940722 | 2 | 80 | 88.257812 | {1: 11, 2: 8, 3: 2, 4: 4, 6: 7, 7: 4, 8: 9, 9: 2, 10: 1, 11: 2, 12: 2, 14: 3, 15: 1, 17: 2, 18: 1, 19: 2, 20: 1, 23: 2, 24: 3, 25: 1, 27: 2, 28: 1, 30: 1, 33: 1, 34: 1, 35: 3, 37: 1, 39: 1, 41: 1, 42: 2, 43: 3, 44: 1, 49: 1, 51: 1, 52: 1, 53: 1, 58: 1, 64: 1, 65: 1, 67: 1, 73: 1, 74: 1, 91: 1, 94: 1} | 33 | [True, True, False, True] | N/A |
| L5 | 0 | [6075, 1416, 288, 102, 36] | 2.1099417 | 2 | 56 | 104.26562 | {1: 36, 2: 32, 3: 15, 4: 11, 5: 15, 6: 10, 7: 14, 8: 5, 9: 11, 10: 5, 11: 13, 12: 9, 13: 5, 14: 5, 15: 7, 16: 6, 17: 3, 18: 4, 19: 6, 20: 2, 21: 1, 22: 5, 23: 3, 24: 1, 25: 2, 26: 1, 27: 6, 28: 2, 31: 1} | 108 | [True, True, False, True] | N/A |

### E1

squared interpolation weights, normalized per coarse column; singleton and pinned classes may overlap
two-pass global rigid-mode orthonormalization, then B_a^T B_a symmetric Jacobi; eigenvalue cutoff 1e-14*lambda_max (singular-value resolution 1e-7); raw rigid-field zero columns retained separately

| asz | aggregates | B_a zero column | B_a rank<6 | pinned |
| --- | --- | --- | --- | --- |
| 1 | 11 | 0 | 11 | 0 |
| 2 | 8 | 0 | 8 | 0 |
| 3 | 2 | 0 | 1 | 0 |
| 4 | 4 | 0 | 0 | 0 |
| 6 | 7 | 0 | 0 | 0 |
| 7 | 4 | 0 | 0 | 0 |
| 8 | 9 | 0 | 0 | 0 |
| 9 | 2 | 0 | 0 | 0 |
| 10 | 1 | 0 | 0 | 0 |
| 11 | 2 | 0 | 0 | 0 |
| 12 | 2 | 0 | 0 | 0 |
| 14 | 3 | 0 | 0 | 0 |
| 15 | 1 | 0 | 0 | 0 |
| 17 | 2 | 0 | 0 | 0 |
| 18 | 1 | 0 | 0 | 0 |
| 19 | 2 | 0 | 0 | 0 |
| 20 | 1 | 0 | 0 | 0 |
| 23 | 2 | 0 | 0 | 0 |
| 24 | 3 | 0 | 0 | 1 |
| 25 | 1 | 0 | 0 | 0 |
| 27 | 2 | 0 | 0 | 0 |
| 28 | 1 | 0 | 0 | 1 |
| 30 | 1 | 0 | 0 | 0 |
| 33 | 1 | 0 | 0 | 0 |
| 34 | 1 | 0 | 0 | 0 |
| 35 | 3 | 0 | 0 | 0 |
| 37 | 1 | 0 | 0 | 0 |
| 39 | 1 | 0 | 0 | 0 |
| 41 | 1 | 0 | 0 | 0 |
| 42 | 2 | 0 | 0 | 0 |
| 43 | 3 | 0 | 0 | 0 |
| 44 | 1 | 0 | 0 | 0 |
| 49 | 1 | 0 | 0 | 0 |
| 51 | 1 | 0 | 0 | 0 |
| 52 | 1 | 0 | 0 | 0 |
| 53 | 1 | 0 | 0 | 0 |
| 58 | 1 | 0 | 0 | 0 |
| 64 | 1 | 0 | 0 | 0 |
| 65 | 1 | 0 | 0 | 0 |
| 67 | 1 | 0 | 0 | 0 |
| 73 | 1 | 0 | 0 | 0 |
| 74 | 1 | 0 | 0 | 0 |
| 91 | 1 | 0 | 0 | 0 |
| 94 | 1 | 0 | 0 | 0 |

Local B_a zero-column/rank cases and all pinned aggregates (larger rank-deficient aggregates remain separate from singleton zero-row blocks):

| block | asz | pinned | B_a rank | B_a zero columns | raw rigid-field zero columns |
| --- | --- | --- | --- | --- | --- |
| 1 | 24 | PASS | 6 | [] | [] |
| 18 | 28 | PASS | 6 | [] | [] |
| 26 | 1 | FAIL | 3 | [] | [] |
| 27 | 1 | FAIL | 3 | [] | [] |
| 30 | 1 | FAIL | 3 | [] | [] |
| 31 | 1 | FAIL | 3 | [] | [] |
| 59 | 3 | FAIL | 5 | [] | [] |
| 61 | 2 | FAIL | 5 | [] | [] |
| 70 | 2 | FAIL | 5 | [] | [] |
| 74 | 2 | FAIL | 5 | [] | [] |
| 75 | 1 | FAIL | 3 | [] | [] |
| 76 | 2 | FAIL | 5 | [] | [] |
| 78 | 1 | FAIL | 3 | [] | [] |
| 79 | 2 | FAIL | 5 | [] | [] |
| 80 | 1 | FAIL | 3 | [] | [] |
| 84 | 1 | FAIL | 3 | [] | [] |
| 86 | 2 | FAIL | 5 | [] | [] |
| 87 | 2 | FAIL | 5 | [] | [] |
| 89 | 1 | FAIL | 3 | [] | [] |
| 90 | 1 | FAIL | 3 | [] | [] |
| 94 | 1 | FAIL | 3 | [] | [] |
| 95 | 2 | FAIL | 5 | [] | [] |

Zero-row blocks

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |
| 26 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 27 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 30 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 31 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 75 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 78 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 80 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 84 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 89 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 90 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 94 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |

Numerically singular without zero rows

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |

Level 1 eigenvalues: `[51451.67720861318, 93909.35594141897, 144794.56241106137, 279554.23258453695, 513563.3356780942, 975147.2414736658, 3425330.273208989, 4710980.312396489, 5324063.451006219, 6485068.862178198, 8923330.483372513, 12739906.858584808, 16697597.398176698, 19513002.926665526, 26895493.525262713, 27964112.604614772, 28895682.09513979, 31882850.57768875, 32511925.56643726, 34901849.65197497, 35764464.31626831, 38754892.167770304, 39787811.53596969, 40608868.951289915, 42239507.84836916, 42798372.674193636, 44142086.8788181, 44985379.93421046, 47447544.23520918, 48897729.66661766, 50460047.59507284, 52399834.08589166, 53969688.84037659, 54624301.42033889, 55715967.95429888, 56818420.58651869, 57496131.136554204, 59950006.74663716, 62408947.318101004, 63559877.00740373, 65043280.72955314, 65745484.82417437, 68337720.35652459, 68687878.49007224, 71574378.58859645, 72906087.15655117, 73089227.30175616, 74276980.68276611, 76149036.61234654, 78025041.39562917, 80954345.3200243, 83664671.80024146, 84414279.74991463, 86101299.33162266, 88426942.9459869, 90894794.54575321, 92532722.73542672, 93691706.68833116, 96380575.21880803, 97861274.12627986, 102938119.04681829, 106017318.93907093, 107595546.34707843, 120220160.26126394, 124077345.56316102, 127402846.12913562, 129586165.35765763, 130328233.05989943, 139836499.28292927, 140712662.24072105, 145520876.82784113, 151304077.69508296, 162347246.31884667, 168833337.79894564, 179783514.28600648, 183617055.68996063, 204491705.7794369, 370511075.4827732]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

Level 0 eigenvalues: `[52318.662857332325, 99629.61082689212, 161826.77571329504, 283505.0078985552, 633048.3610424118, 728245.5004845074, 972021.0376706264, 3756241.60834799, 4261796.251455404, 4339820.095969596, 8357399.500243394, 10283557.314422134]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

shift_inblocks counts: []; Zero pivot row distribution: {'3': 11}; Zero pivot lines (11):
```text
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
```

Conditions: `[{"time": 1796461303.92517, "available_bytes": 7007027200, "load_average": [8.056640625, 6.37255859375, 4.62060546875]}, {"time": 1796461363.9255593, "available_bytes": 8026456064, "load_average": [7.931640625, 6.59130859375, 4.8046875]}, {"time": 1796461423.9261324, "available_bytes": 7546986496, "load_average": [5.57177734375, 6.208984375, 4.7880859375]}]`

### E2J

squared interpolation weights, normalized per coarse column; singleton and pinned classes may overlap
two-pass global rigid-mode orthonormalization, then B_a^T B_a symmetric Jacobi; eigenvalue cutoff 1e-14*lambda_max (singular-value resolution 1e-7); raw rigid-field zero columns retained separately

| asz | aggregates | B_a zero column | B_a rank<6 | pinned |
| --- | --- | --- | --- | --- |
| 1 | 11 | 0 | 11 | 0 |
| 2 | 8 | 0 | 8 | 0 |
| 3 | 2 | 0 | 1 | 0 |
| 4 | 4 | 0 | 0 | 0 |
| 6 | 7 | 0 | 0 | 0 |
| 7 | 4 | 0 | 0 | 0 |
| 8 | 9 | 0 | 0 | 0 |
| 9 | 2 | 0 | 0 | 0 |
| 10 | 1 | 0 | 0 | 0 |
| 11 | 2 | 0 | 0 | 0 |
| 12 | 2 | 0 | 0 | 0 |
| 14 | 3 | 0 | 0 | 0 |
| 15 | 1 | 0 | 0 | 0 |
| 17 | 2 | 0 | 0 | 0 |
| 18 | 1 | 0 | 0 | 0 |
| 19 | 2 | 0 | 0 | 0 |
| 20 | 1 | 0 | 0 | 0 |
| 23 | 2 | 0 | 0 | 0 |
| 24 | 3 | 0 | 0 | 1 |
| 25 | 1 | 0 | 0 | 0 |
| 27 | 2 | 0 | 0 | 0 |
| 28 | 1 | 0 | 0 | 1 |
| 30 | 1 | 0 | 0 | 0 |
| 33 | 1 | 0 | 0 | 0 |
| 34 | 1 | 0 | 0 | 0 |
| 35 | 3 | 0 | 0 | 0 |
| 37 | 1 | 0 | 0 | 0 |
| 39 | 1 | 0 | 0 | 0 |
| 41 | 1 | 0 | 0 | 0 |
| 42 | 2 | 0 | 0 | 0 |
| 43 | 3 | 0 | 0 | 0 |
| 44 | 1 | 0 | 0 | 0 |
| 49 | 1 | 0 | 0 | 0 |
| 51 | 1 | 0 | 0 | 0 |
| 52 | 1 | 0 | 0 | 0 |
| 53 | 1 | 0 | 0 | 0 |
| 58 | 1 | 0 | 0 | 0 |
| 64 | 1 | 0 | 0 | 0 |
| 65 | 1 | 0 | 0 | 0 |
| 67 | 1 | 0 | 0 | 0 |
| 73 | 1 | 0 | 0 | 0 |
| 74 | 1 | 0 | 0 | 0 |
| 91 | 1 | 0 | 0 | 0 |
| 94 | 1 | 0 | 0 | 0 |

Local B_a zero-column/rank cases and all pinned aggregates (larger rank-deficient aggregates remain separate from singleton zero-row blocks):

| block | asz | pinned | B_a rank | B_a zero columns | raw rigid-field zero columns |
| --- | --- | --- | --- | --- | --- |
| 1 | 24 | PASS | 6 | [] | [] |
| 18 | 28 | PASS | 6 | [] | [] |
| 26 | 1 | FAIL | 3 | [] | [] |
| 27 | 1 | FAIL | 3 | [] | [] |
| 30 | 1 | FAIL | 3 | [] | [] |
| 31 | 1 | FAIL | 3 | [] | [] |
| 59 | 3 | FAIL | 5 | [] | [] |
| 61 | 2 | FAIL | 5 | [] | [] |
| 70 | 2 | FAIL | 5 | [] | [] |
| 74 | 2 | FAIL | 5 | [] | [] |
| 75 | 1 | FAIL | 3 | [] | [] |
| 76 | 2 | FAIL | 5 | [] | [] |
| 78 | 1 | FAIL | 3 | [] | [] |
| 79 | 2 | FAIL | 5 | [] | [] |
| 80 | 1 | FAIL | 3 | [] | [] |
| 84 | 1 | FAIL | 3 | [] | [] |
| 86 | 2 | FAIL | 5 | [] | [] |
| 87 | 2 | FAIL | 5 | [] | [] |
| 89 | 1 | FAIL | 3 | [] | [] |
| 90 | 1 | FAIL | 3 | [] | [] |
| 94 | 1 | FAIL | 3 | [] | [] |
| 95 | 2 | FAIL | 5 | [] | [] |

Zero-row blocks

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |
| 26 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 27 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 30 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 31 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 75 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 78 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 80 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 84 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 89 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 90 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 94 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |

Numerically singular without zero rows

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |

Level 1 eigenvalues: `[51451.67720861318, 93909.35594141897, 144794.56241106137, 279554.23258453695, 513563.3356780942, 975147.2414736658, 3425330.273208989, 4710980.312396489, 5324063.451006219, 6485068.862178198, 8923330.483372513, 12739906.858584808, 16697597.398176698, 19513002.926665526, 26895493.525262713, 27964112.604614772, 28895682.09513979, 31882850.57768875, 32511925.56643726, 34901849.65197497, 35764464.31626831, 38754892.167770304, 39787811.53596969, 40608868.951289915, 42239507.84836916, 42798372.674193636, 44142086.8788181, 44985379.93421046, 47447544.23520918, 48897729.66661766, 50460047.59507284, 52399834.08589166, 53969688.84037659, 54624301.42033889, 55715967.95429888, 56818420.58651869, 57496131.136554204, 59950006.74663716, 62408947.318101004, 63559877.00740373, 65043280.72955314, 65745484.82417437, 68337720.35652459, 68687878.49007224, 71574378.58859645, 72906087.15655117, 73089227.30175616, 74276980.68276611, 76149036.61234654, 78025041.39562917, 80954345.3200243, 83664671.80024146, 84414279.74991463, 86101299.33162266, 88426942.9459869, 90894794.54575321, 92532722.73542672, 93691706.68833116, 96380575.21880803, 97861274.12627986, 102938119.04681829, 106017318.93907093, 107595546.34707843, 120220160.26126394, 124077345.56316102, 127402846.12913562, 129586165.35765763, 130328233.05989943, 139836499.28292927, 140712662.24072105, 145520876.82784113, 151304077.69508296, 162347246.31884667, 168833337.79894564, 179783514.28600648, 183617055.68996063, 204491705.7794369, 370511075.4827732]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

Level 0 eigenvalues: `[52318.662857332325, 99629.61082689212, 161826.77571329504, 283505.0078985552, 633048.3610424118, 728245.5004845074, 972021.0376706264, 3756241.60834799, 4261796.251455404, 4339820.095969596, 8357399.500243394, 10283557.314422134]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

shift_inblocks counts: []; Zero pivot row distribution: {}; Zero pivot lines (0):
```text
```

Conditions: `[{"time": 1796461427.091821, "available_bytes": 7322685440, "load_average": [5.36572265625, 6.1552734375, 4.7783203125]}]`

### E2S

squared interpolation weights, normalized per coarse column; singleton and pinned classes may overlap
two-pass global rigid-mode orthonormalization, then B_a^T B_a symmetric Jacobi; eigenvalue cutoff 1e-14*lambda_max (singular-value resolution 1e-7); raw rigid-field zero columns retained separately

| asz | aggregates | B_a zero column | B_a rank<6 | pinned |
| --- | --- | --- | --- | --- |
| 1 | 11 | 0 | 11 | 0 |
| 2 | 8 | 0 | 8 | 0 |
| 3 | 2 | 0 | 1 | 0 |
| 4 | 4 | 0 | 0 | 0 |
| 6 | 7 | 0 | 0 | 0 |
| 7 | 4 | 0 | 0 | 0 |
| 8 | 9 | 0 | 0 | 0 |
| 9 | 2 | 0 | 0 | 0 |
| 10 | 1 | 0 | 0 | 0 |
| 11 | 2 | 0 | 0 | 0 |
| 12 | 2 | 0 | 0 | 0 |
| 14 | 3 | 0 | 0 | 0 |
| 15 | 1 | 0 | 0 | 0 |
| 17 | 2 | 0 | 0 | 0 |
| 18 | 1 | 0 | 0 | 0 |
| 19 | 2 | 0 | 0 | 0 |
| 20 | 1 | 0 | 0 | 0 |
| 23 | 2 | 0 | 0 | 0 |
| 24 | 3 | 0 | 0 | 1 |
| 25 | 1 | 0 | 0 | 0 |
| 27 | 2 | 0 | 0 | 0 |
| 28 | 1 | 0 | 0 | 1 |
| 30 | 1 | 0 | 0 | 0 |
| 33 | 1 | 0 | 0 | 0 |
| 34 | 1 | 0 | 0 | 0 |
| 35 | 3 | 0 | 0 | 0 |
| 37 | 1 | 0 | 0 | 0 |
| 39 | 1 | 0 | 0 | 0 |
| 41 | 1 | 0 | 0 | 0 |
| 42 | 2 | 0 | 0 | 0 |
| 43 | 3 | 0 | 0 | 0 |
| 44 | 1 | 0 | 0 | 0 |
| 49 | 1 | 0 | 0 | 0 |
| 51 | 1 | 0 | 0 | 0 |
| 52 | 1 | 0 | 0 | 0 |
| 53 | 1 | 0 | 0 | 0 |
| 58 | 1 | 0 | 0 | 0 |
| 64 | 1 | 0 | 0 | 0 |
| 65 | 1 | 0 | 0 | 0 |
| 67 | 1 | 0 | 0 | 0 |
| 73 | 1 | 0 | 0 | 0 |
| 74 | 1 | 0 | 0 | 0 |
| 91 | 1 | 0 | 0 | 0 |
| 94 | 1 | 0 | 0 | 0 |

Local B_a zero-column/rank cases and all pinned aggregates (larger rank-deficient aggregates remain separate from singleton zero-row blocks):

| block | asz | pinned | B_a rank | B_a zero columns | raw rigid-field zero columns |
| --- | --- | --- | --- | --- | --- |
| 1 | 24 | PASS | 6 | [] | [] |
| 18 | 28 | PASS | 6 | [] | [] |
| 26 | 1 | FAIL | 3 | [] | [] |
| 27 | 1 | FAIL | 3 | [] | [] |
| 30 | 1 | FAIL | 3 | [] | [] |
| 31 | 1 | FAIL | 3 | [] | [] |
| 59 | 3 | FAIL | 5 | [] | [] |
| 61 | 2 | FAIL | 5 | [] | [] |
| 70 | 2 | FAIL | 5 | [] | [] |
| 74 | 2 | FAIL | 5 | [] | [] |
| 75 | 1 | FAIL | 3 | [] | [] |
| 76 | 2 | FAIL | 5 | [] | [] |
| 78 | 1 | FAIL | 3 | [] | [] |
| 79 | 2 | FAIL | 5 | [] | [] |
| 80 | 1 | FAIL | 3 | [] | [] |
| 84 | 1 | FAIL | 3 | [] | [] |
| 86 | 2 | FAIL | 5 | [] | [] |
| 87 | 2 | FAIL | 5 | [] | [] |
| 89 | 1 | FAIL | 3 | [] | [] |
| 90 | 1 | FAIL | 3 | [] | [] |
| 94 | 1 | FAIL | 3 | [] | [] |
| 95 | 2 | FAIL | 5 | [] | [] |

Zero-row blocks

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |
| 26 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 27 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 30 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 31 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 75 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 78 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 80 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 84 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 89 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 90 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 94 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |

Numerically singular without zero rows

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |

Level 1 eigenvalues: `[51451.67720861318, 93909.35594141897, 144794.56241106137, 279554.23258453695, 513563.3356780942, 975147.2414736658, 3425330.273208989, 4710980.312396489, 5324063.451006219, 6485068.862178198, 8923330.483372513, 12739906.858584808, 16697597.398176698, 19513002.926665526, 26895493.525262713, 27964112.604614772, 28895682.09513979, 31882850.57768875, 32511925.56643726, 34901849.65197497, 35764464.31626831, 38754892.167770304, 39787811.53596969, 40608868.951289915, 42239507.84836916, 42798372.674193636, 44142086.8788181, 44985379.93421046, 47447544.23520918, 48897729.66661766, 50460047.59507284, 52399834.08589166, 53969688.84037659, 54624301.42033889, 55715967.95429888, 56818420.58651869, 57496131.136554204, 59950006.74663716, 62408947.318101004, 63559877.00740373, 65043280.72955314, 65745484.82417437, 68337720.35652459, 68687878.49007224, 71574378.58859645, 72906087.15655117, 73089227.30175616, 74276980.68276611, 76149036.61234654, 78025041.39562917, 80954345.3200243, 83664671.80024146, 84414279.74991463, 86101299.33162266, 88426942.9459869, 90894794.54575321, 92532722.73542672, 93691706.68833116, 96380575.21880803, 97861274.12627986, 102938119.04681829, 106017318.93907093, 107595546.34707843, 120220160.26126394, 124077345.56316102, 127402846.12913562, 129586165.35765763, 130328233.05989943, 139836499.28292927, 140712662.24072105, 145520876.82784113, 151304077.69508296, 162347246.31884667, 168833337.79894564, 179783514.28600648, 183617055.68996063, 204491705.7794369, 370511075.4827732]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

Level 0 eigenvalues: `[52318.662857332325, 99629.61082689212, 161826.77571329504, 283505.0078985552, 633048.3610424118, 728245.5004845074, 972021.0376706264, 3756241.60834799, 4261796.251455404, 4339820.095969596, 8357399.500243394, 10283557.314422134]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

shift_inblocks counts: []; Zero pivot row distribution: {'3': 11, '161': 1, '167': 1, '185': 1, '191': 1, '455': 1, '473': 1, '485': 1, '509': 1, '539': 1, '545': 1, '569': 1}; Zero pivot lines (22):
```text
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 161
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 167
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 185
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 191
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 455
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 473
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 485
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 509
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 539
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 545
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 569
```

Conditions: `[{"time": 1796461430.8525157, "available_bytes": 7285370880, "load_average": [5.36572265625, 6.1552734375, 4.7783203125]}]`

### E3A

squared interpolation weights, normalized per coarse column; singleton and pinned classes may overlap
two-pass global rigid-mode orthonormalization, then B_a^T B_a symmetric Jacobi; eigenvalue cutoff 1e-14*lambda_max (singular-value resolution 1e-7); raw rigid-field zero columns retained separately

| asz | aggregates | B_a zero column | B_a rank<6 | pinned |
| --- | --- | --- | --- | --- |
| 25 | 1 | 0 | 0 | 0 |
| 27 | 1 | 0 | 0 | 0 |
| 43 | 2 | 0 | 0 | 0 |
| 61 | 1 | 0 | 0 | 0 |
| 65 | 1 | 0 | 0 | 0 |
| 74 | 1 | 0 | 0 | 1 |
| 77 | 1 | 0 | 0 | 0 |
| 93 | 1 | 0 | 0 | 0 |
| 105 | 1 | 0 | 0 | 0 |
| 116 | 1 | 0 | 0 | 0 |
| 125 | 1 | 0 | 0 | 0 |
| 147 | 1 | 0 | 0 | 0 |
| 159 | 1 | 0 | 0 | 1 |
| 185 | 1 | 0 | 0 | 0 |
| 196 | 1 | 0 | 0 | 0 |
| 236 | 1 | 0 | 0 | 0 |
| 247 | 1 | 0 | 0 | 0 |

Local B_a zero-column/rank cases and all pinned aggregates (larger rank-deficient aggregates remain separate from singleton zero-row blocks):

| block | asz | pinned | B_a rank | B_a zero columns | raw rigid-field zero columns |
| --- | --- | --- | --- | --- | --- |
| 2 | 159 | PASS | 6 | [] | [] |
| 7 | 74 | PASS | 6 | [] | [] |

Zero-row blocks

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |

Numerically singular without zero rows

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |

Level 1 eigenvalues: `[51896.80660984427, 91306.09074820843, 139531.7869679309, 283379.32763467415, 517712.49956755305, 937607.5135182546, 3584378.5021248963, 7955658.368333117, 9438665.500522569, 12730989.315750035, 26434786.950143248, 27836288.70239298, 30011697.753772743, 38362594.986532204, 55802897.563524336, 59490970.81252292, 74159318.8049919, 77983425.31847697, 82700205.4733866, 88699183.23741648, 99458863.51365194, 103091274.74799477, 106236916.94631737, 111204419.88810909, 118610800.65005136, 139768514.35845515, 147344248.72943133, 152743957.82469893, 158808763.2989932, 164649766.60390168, 168810061.1775602, 173398805.8100244, 179875064.04367426, 183627014.96649, 191114635.22032887, 196301562.13663962, 202167093.81990734, 208028370.2276904, 212484963.05142894, 216336870.7692768, 217931025.4061625, 222617615.00033307, 225442167.53526413, 229106338.82880723, 232916220.25613877, 238213586.1730534, 245661638.3079861, 246177999.01214135, 258068835.44555587, 262660797.51810542, 266451945.81856415, 268568697.240924, 273487613.3514179, 278577032.1768482, 282246805.3114868, 294946201.48622185, 296640747.69413304, 298493818.5859556, 310609565.818196, 314114294.27712464, 315054207.0461513, 322712909.1949, 325682264.52672577, 329229576.6366823, 338973565.24920213, 340123311.2083018, 348911184.35211927, 355579949.4282604, 360178661.70219606, 367391445.84126997, 372707966.78983665, 377032196.44002783, 385416518.5035731, 396459452.53951764, 407214305.6487143, 410975292.03143066, 417429545.26711047, 424942267.86576617, 429996854.2370385, 444859423.5971619, 458163691.1629473, 465121878.4140859, 487052466.69921523, 489878962.45015955, 510657875.55911225, 522931267.0278384, 537907811.9539684, 551732047.5738587, 554984193.5923963, 579825098.6261933, 591338707.4415201, 597803156.0705515, 619401216.319974, 634582931.5897186, 640738158.3818694, 667828283.3682709, 687403530.5489607, 734068325.5982599, 746356641.4349006, 757697217.6004618, 771408751.1810609, 796999942.8951457, 825296556.593464, 890061890.8076625, 900772437.9340599, 950480393.4012684, 1129685551.7004926, 1332607247.804822]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

Level 0 eigenvalues: `[52881.13377500567, 101069.5527456777, 161642.66900052677, 292059.355000462, 622193.6534741565, 1042067.379646998, 6688944.943597297, 11357210.35271601, 22961738.937638644, 28005259.784258157, 36892220.53161841, 49419574.91632157, 78052955.17715177, 85560995.4706351, 87584156.72713545, 143652494.50036317, 158541397.65159434, 163029659.16773617]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

shift_inblocks counts: []; Zero pivot row distribution: {}; Zero pivot lines (0):
```text
```

Conditions: `[{"time": 1796461433.93223, "available_bytes": 7290806272, "load_average": [5.33642578125, 6.1357421875, 4.77978515625]}]`

### E3M

squared interpolation weights, normalized per coarse column; singleton and pinned classes may overlap
two-pass global rigid-mode orthonormalization, then B_a^T B_a symmetric Jacobi; eigenvalue cutoff 1e-14*lambda_max (singular-value resolution 1e-7); raw rigid-field zero columns retained separately

| asz | aggregates | B_a zero column | B_a rank<6 | pinned |
| --- | --- | --- | --- | --- |
| 1 | 7 | 0 | 7 | 0 |
| 2 | 24 | 0 | 24 | 0 |
| 3 | 8 | 0 | 6 | 0 |
| 4 | 5 | 0 | 0 | 0 |
| 5 | 13 | 0 | 0 | 0 |
| 6 | 25 | 0 | 0 | 0 |
| 7 | 5 | 0 | 0 | 0 |
| 8 | 4 | 0 | 0 | 0 |
| 9 | 15 | 0 | 0 | 0 |
| 10 | 6 | 0 | 0 | 0 |
| 12 | 12 | 0 | 0 | 1 |
| 13 | 3 | 0 | 0 | 0 |
| 14 | 4 | 0 | 0 | 0 |
| 15 | 4 | 0 | 0 | 0 |
| 16 | 3 | 0 | 0 | 0 |
| 17 | 21 | 0 | 0 | 0 |
| 18 | 3 | 0 | 0 | 0 |
| 19 | 2 | 0 | 0 | 0 |
| 20 | 8 | 0 | 0 | 0 |
| 21 | 1 | 0 | 0 | 0 |
| 23 | 2 | 0 | 0 | 0 |
| 24 | 1 | 0 | 0 | 1 |
| 25 | 15 | 0 | 0 | 0 |
| 26 | 1 | 0 | 0 | 0 |

Local B_a zero-column/rank cases and all pinned aggregates (larger rank-deficient aggregates remain separate from singleton zero-row blocks):

| block | asz | pinned | B_a rank | B_a zero columns | raw rigid-field zero columns |
| --- | --- | --- | --- | --- | --- |
| 0 | 24 | PASS | 6 | [] | [] |
| 8 | 12 | PASS | 6 | [] | [] |
| 58 | 3 | FAIL | 5 | [] | [] |
| 63 | 2 | FAIL | 5 | [] | [] |
| 64 | 2 | FAIL | 5 | [] | [] |
| 75 | 2 | FAIL | 5 | [] | [] |
| 76 | 2 | FAIL | 5 | [] | [] |
| 78 | 2 | FAIL | 5 | [] | [] |
| 80 | 3 | FAIL | 5 | [] | [] |
| 86 | 3 | FAIL | 5 | [] | [] |
| 87 | 2 | FAIL | 5 | [] | [] |
| 90 | 2 | FAIL | 5 | [] | [] |
| 92 | 3 | FAIL | 5 | [] | [] |
| 94 | 2 | FAIL | 5 | [] | [] |
| 97 | 2 | FAIL | 5 | [] | [] |
| 101 | 2 | FAIL | 5 | [] | [] |
| 114 | 3 | FAIL | 5 | [] | [] |
| 115 | 3 | FAIL | 5 | [] | [] |
| 120 | 2 | FAIL | 5 | [] | [] |
| 122 | 1 | FAIL | 3 | [] | [] |
| 126 | 2 | FAIL | 5 | [] | [] |
| 127 | 2 | FAIL | 5 | [] | [] |
| 130 | 2 | FAIL | 5 | [] | [] |
| 131 | 2 | FAIL | 5 | [] | [] |
| 135 | 2 | FAIL | 5 | [] | [] |
| 143 | 1 | FAIL | 3 | [] | [] |
| 145 | 2 | FAIL | 5 | [] | [] |
| 147 | 2 | FAIL | 5 | [] | [] |
| 151 | 1 | FAIL | 3 | [] | [] |
| 160 | 2 | FAIL | 5 | [] | [] |
| 165 | 1 | FAIL | 3 | [] | [] |
| 168 | 2 | FAIL | 5 | [] | [] |
| 172 | 1 | FAIL | 3 | [] | [] |
| 175 | 2 | FAIL | 5 | [] | [] |
| 177 | 1 | FAIL | 3 | [] | [] |
| 179 | 2 | FAIL | 5 | [] | [] |
| 181 | 1 | FAIL | 3 | [] | [] |
| 183 | 2 | FAIL | 5 | [] | [] |
| 185 | 2 | FAIL | 5 | [] | [] |

Zero-row blocks

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |
| 122 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 143 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 151 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 165 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 172 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 177 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 181 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |

Numerically singular without zero rows

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |

Level 1 eigenvalues: `[46706.6822716397, 56420.246616750774, 109782.11192520274, 222834.65032097042, 292740.70114774426, 693510.5827292451, 1567484.424286673, 2883897.2042861865, 3115486.882721774, 4326228.116951052, 8065625.245546677, 9829032.751279913, 10883113.154339757, 13039941.411924213, 15518089.32427511, 18056665.419752374, 20867759.325316314, 23287874.233207934, 26373775.870748013, 28790215.571637485, 29308953.464686126, 31393730.09002203, 31488618.917694166, 40183164.05263586, 40911734.21577879, 41741466.99646729, 43747941.92006451, 44590678.393731266, 46411861.62022772, 47925572.51814091, 52010876.47767837, 53717547.557727955, 55546747.529443994, 57662892.45760383, 58436388.37470237, 59914650.553461544, 60800836.6095276, 61227971.64806254, 63636642.68416731, 66072845.121270806, 67078073.35368561, 70001215.97934715, 72213874.35019809, 73927086.7598515, 75284160.31761754, 76661719.11027288, 77690737.47890066, 81247427.62646729, 81874399.84160675, 82880860.23524281, 84586337.69067709, 85120015.41503623, 85574148.63375081, 86988473.63336019, 89168491.6444044, 91436814.46403807, 93233953.7733145, 94591427.6243686, 95319026.8914551, 95645783.68440084, 97049686.95117445, 99573718.35852697, 100700768.46072128, 101893048.97836617, 103140160.19278623, 103939651.52191688, 104341484.64389993, 104533150.9837091, 107260071.9930824, 109011715.25432284, 109749401.31547228, 114057251.3425053, 115820163.14172547, 116412942.52023788, 117164645.9455537, 117813392.82297331, 118505369.83625673, 119664558.67975646, 120521015.6938295, 121596422.98301724, 122836196.82485463, 125341593.72540821, 125759334.48315012, 127540512.51155439, 128400063.02984414, 128821047.82985851, 130030918.39159694, 130983380.20584519, 131913690.7852087, 133305390.27585508, 135031733.3192494, 137893059.76822978, 139606329.5531035, 139927658.07238692, 145102687.06080034, 148584210.54706588, 151354102.81004316, 152643489.8497902, 153084512.05366844, 156993330.65134948, 157114652.71699104, 161534578.3706142, 164786461.6418893, 166029841.7881683, 173646249.13648444, 180139144.90650535, 180252044.6319174, 183658225.92588496, 186375188.90684718, 189879934.0910022, 190340606.5081711, 192590767.55389446, 195728191.8632174, 198585174.77496126, 203913664.4532744, 205337874.82180068, 210286147.33496138, 213726002.96566498, 218686656.51288757, 220023176.73803586, 229678937.57176086, 234462942.65300426, 239978264.8612821, 244710643.91920096, 266515417.1642337, 287914358.6420763, 294250828.0648769, 303378866.71607584, 308946874.3180259, 329002848.8338951, 337278918.4365809, 341260899.01651114, 342634868.97139776, 349721623.1604616, 391926579.70312816, 598630421.8822204, 614199931.0292381, 652933738.2326074]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

Level 0 eigenvalues: `[47938.88828939522, 68335.73940937615, 114386.97503110902, 244602.84970035288, 329138.3855178018, 789213.3783525128, 1742438.7281776732, 3009473.9186886973, 3088792.531717403, 4090763.961394529, 6289884.56599233, 7018645.292746672, 7922675.658435385, 8293959.886109499, 8977548.964090487, 9004655.967131434, 10350155.648797765, 10723103.176161341, 12973932.132693097, 13200502.436031224, 14124644.962619856, 18523897.69059617, 19836657.265058026, 24454116.364711385]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

shift_inblocks counts: []; Zero pivot row distribution: {'3': 7}; Zero pivot lines (7):
```text
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
```

Conditions: `[{"time": 1796461437.6748173, "available_bytes": 7780057088, "load_average": [5.22900390625, 6.10009765625, 4.775390625]}]`

### E4

squared interpolation weights, normalized per coarse column; singleton and pinned classes may overlap
two-pass global rigid-mode orthonormalization, then B_a^T B_a symmetric Jacobi; eigenvalue cutoff 1e-14*lambda_max (singular-value resolution 1e-7); raw rigid-field zero columns retained separately

| asz | aggregates | B_a zero column | B_a rank<6 | pinned |
| --- | --- | --- | --- | --- |
| 1 | 36 | 0 | 36 | 0 |
| 2 | 32 | 0 | 32 | 1 |
| 3 | 15 | 0 | 4 | 0 |
| 4 | 11 | 0 | 1 | 0 |
| 5 | 15 | 0 | 0 | 0 |
| 6 | 10 | 0 | 0 | 0 |
| 7 | 14 | 0 | 0 | 0 |
| 8 | 5 | 0 | 0 | 0 |
| 9 | 11 | 0 | 0 | 0 |
| 10 | 5 | 0 | 0 | 0 |
| 11 | 13 | 0 | 0 | 0 |
| 12 | 9 | 0 | 0 | 1 |
| 13 | 5 | 0 | 0 | 0 |
| 14 | 5 | 0 | 0 | 0 |
| 15 | 7 | 0 | 0 | 0 |
| 16 | 6 | 0 | 0 | 0 |
| 17 | 3 | 0 | 0 | 0 |
| 18 | 4 | 0 | 0 | 0 |
| 19 | 6 | 0 | 0 | 0 |
| 20 | 2 | 0 | 0 | 0 |
| 21 | 1 | 0 | 0 | 0 |
| 22 | 5 | 0 | 0 | 0 |
| 23 | 3 | 0 | 0 | 0 |
| 24 | 1 | 0 | 0 | 0 |
| 25 | 2 | 0 | 0 | 0 |
| 26 | 1 | 0 | 0 | 0 |
| 27 | 6 | 0 | 0 | 0 |
| 28 | 2 | 0 | 0 | 0 |
| 31 | 1 | 0 | 0 | 0 |

Local B_a zero-column/rank cases and all pinned aggregates (larger rank-deficient aggregates remain separate from singleton zero-row blocks):

| block | asz | pinned | B_a rank | B_a zero columns | raw rigid-field zero columns |
| --- | --- | --- | --- | --- | --- |
| 1 | 12 | PASS | 6 | [] | [] |
| 4 | 2 | FAIL | 5 | [] | [] |
| 6 | 2 | PASS | 4 | [] | [4] |
| 9 | 1 | FAIL | 3 | [] | [] |
| 10 | 1 | FAIL | 3 | [] | [] |
| 12 | 2 | FAIL | 5 | [] | [] |
| 18 | 1 | FAIL | 3 | [] | [] |
| 20 | 1 | FAIL | 3 | [] | [] |
| 38 | 1 | FAIL | 3 | [] | [] |
| 44 | 1 | FAIL | 3 | [] | [] |
| 50 | 2 | FAIL | 5 | [] | [] |
| 57 | 1 | FAIL | 3 | [] | [] |
| 61 | 2 | FAIL | 5 | [] | [] |
| 65 | 4 | FAIL | 5 | [] | [] |
| 67 | 2 | FAIL | 5 | [] | [] |
| 69 | 1 | FAIL | 3 | [] | [] |
| 70 | 2 | FAIL | 5 | [] | [] |
| 76 | 1 | FAIL | 3 | [] | [] |
| 77 | 2 | FAIL | 5 | [] | [] |
| 80 | 2 | FAIL | 5 | [] | [] |
| 84 | 2 | FAIL | 5 | [] | [] |
| 85 | 1 | FAIL | 3 | [] | [] |
| 89 | 1 | FAIL | 3 | [] | [] |
| 90 | 3 | FAIL | 5 | [] | [] |
| 91 | 2 | FAIL | 5 | [] | [] |
| 92 | 1 | FAIL | 3 | [] | [] |
| 95 | 1 | FAIL | 3 | [] | [] |
| 99 | 1 | FAIL | 3 | [] | [] |
| 108 | 1 | FAIL | 3 | [] | [] |
| 111 | 1 | FAIL | 3 | [] | [3] |
| 117 | 1 | FAIL | 3 | [] | [] |
| 118 | 2 | FAIL | 5 | [] | [] |
| 119 | 2 | FAIL | 5 | [] | [] |
| 120 | 1 | FAIL | 3 | [] | [] |
| 130 | 2 | FAIL | 5 | [] | [] |
| 131 | 2 | FAIL | 5 | [] | [] |
| 136 | 2 | FAIL | 5 | [] | [] |
| 141 | 2 | FAIL | 5 | [] | [] |
| 144 | 2 | FAIL | 5 | [] | [] |
| 145 | 1 | FAIL | 3 | [] | [] |
| 149 | 2 | FAIL | 5 | [] | [] |
| 150 | 1 | FAIL | 3 | [] | [] |
| 153 | 1 | FAIL | 3 | [] | [] |
| 155 | 1 | FAIL | 3 | [] | [] |
| 157 | 1 | FAIL | 3 | [] | [] |
| 162 | 2 | FAIL | 5 | [] | [] |
| 166 | 1 | FAIL | 3 | [] | [] |
| 168 | 3 | FAIL | 5 | [] | [] |
| 174 | 1 | FAIL | 3 | [] | [] |
| 177 | 1 | FAIL | 3 | [] | [] |
| 178 | 2 | FAIL | 5 | [] | [] |
| 183 | 2 | FAIL | 5 | [] | [] |
| 186 | 2 | FAIL | 5 | [] | [] |
| 187 | 3 | FAIL | 5 | [] | [] |
| 189 | 1 | FAIL | 3 | [] | [] |
| 192 | 1 | FAIL | 3 | [] | [] |
| 198 | 1 | FAIL | 3 | [] | [] |
| 199 | 2 | FAIL | 5 | [] | [] |
| 201 | 1 | FAIL | 3 | [] | [] |
| 202 | 1 | FAIL | 3 | [] | [] |
| 207 | 2 | FAIL | 5 | [] | [] |
| 209 | 2 | FAIL | 5 | [] | [] |
| 210 | 1 | FAIL | 3 | [] | [] |
| 211 | 2 | FAIL | 5 | [] | [] |
| 215 | 2 | FAIL | 5 | [] | [] |
| 217 | 2 | FAIL | 5 | [] | [] |
| 218 | 1 | FAIL | 3 | [] | [] |
| 220 | 2 | FAIL | 5 | [] | [] |
| 221 | 1 | FAIL | 3 | [] | [] |
| 222 | 2 | FAIL | 5 | [] | [] |
| 223 | 2 | FAIL | 5 | [] | [] |
| 225 | 1 | FAIL | 3 | [] | [] |
| 227 | 1 | FAIL | 3 | [] | [] |
| 230 | 3 | FAIL | 5 | [] | [] |

Zero-row blocks

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |
| 9 | 1 | FAIL | [3, 4, 5] | 0 | 84112799 |
| 10 | 1 | FAIL | [3, 4, 5] | 0 | 3.5997043e+08 |
| 18 | 1 | FAIL | [3, 4, 5] | 0 | 3.4258797e+08 |
| 20 | 1 | FAIL | [3, 4, 5] | 0 | 6.8345026e+08 |
| 38 | 1 | FAIL | [3, 4, 5] | 0 | 3.4907475e+08 |
| 44 | 1 | FAIL | [3, 4, 5] | 0 | 1.6855017e+08 |
| 57 | 1 | FAIL | [3, 4, 5] | 0 | 6.4812819e+08 |
| 69 | 1 | FAIL | [3, 4, 5] | 0 | 6.3998159e+08 |
| 76 | 1 | FAIL | [3, 4, 5] | 0 | 6.7269092e+08 |
| 85 | 1 | FAIL | [3, 4, 5] | 0 | 1.4150498e+09 |
| 89 | 1 | FAIL | [3, 4, 5] | 0 | 6.4228429e+08 |
| 92 | 1 | FAIL | [3, 4, 5] | 0 | 6.4812819e+08 |
| 95 | 1 | FAIL | [3, 4, 5] | 0 | 6.4812819e+08 |
| 99 | 1 | FAIL | [3, 4, 5] | 0 | 6.4812819e+08 |
| 108 | 1 | FAIL | [3, 4, 5] | 0 | 6.4228429e+08 |
| 111 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 117 | 1 | FAIL | [3, 4, 5] | 0 | 1.2851921e+09 |
| 120 | 1 | FAIL | [3, 4, 5] | 0 | 6.6919504e+08 |
| 145 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 150 | 1 | FAIL | [3, 4, 5] | 0 | 1.3523745e+09 |
| 153 | 1 | FAIL | [3, 4, 5] | 0 | 1.3523745e+09 |
| 155 | 1 | FAIL | [3, 4, 5] | 0 | 1.4150498e+09 |
| 157 | 1 | FAIL | [3, 4, 5] | 0 | 1.4150498e+09 |
| 166 | 1 | FAIL | [3, 4, 5] | 0 | 1.2851921e+09 |
| 174 | 1 | FAIL | [3, 4, 5] | 0 | 3.0647897e+08 |
| 177 | 1 | FAIL | [3, 4, 5] | 0 | 2.4569621e+09 |
| 189 | 1 | FAIL | [3, 4, 5] | 0 | 2.5967006e+09 |
| 192 | 1 | FAIL | [3, 4, 5] | 0 | 2.5967006e+09 |
| 198 | 1 | FAIL | [3, 4, 5] | 0 | 2.5185174e+09 |
| 201 | 1 | FAIL | [3, 4, 5] | 0 | 2.5185174e+09 |
| 202 | 1 | FAIL | [3, 4, 5] | 0 | 1.2398253e+09 |
| 210 | 1 | FAIL | [3, 4, 5] | 0 | 1.2398253e+09 |
| 218 | 1 | FAIL | [3, 4, 5] | 0 | 1.2022735e+09 |
| 221 | 1 | FAIL | [3, 4, 5] | 0 | 1.2398253e+09 |
| 225 | 1 | FAIL | [3, 4, 5] | 0 | 1.2966927e+09 |
| 227 | 1 | FAIL | [3, 4, 5] | 0 | 2.5967006e+09 |

Numerically singular without zero rows

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |

Level 1 eigenvalues: `[0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 44284.90645978899, 85142.81499161701, 125864.90314815941, 252964.8983440262, 394700.19208001817, 855679.7688922355, 1552033.2862736436, 2159934.110623876, 2355579.810041275, 2462509.6939307554, 2632238.2967035286, 3077558.022098198, 3893454.8457586668, 4077661.058139601, 4199078.844371624, 4548119.8599029705, 4698175.7359017255, 4911176.607232948, 4927429.169379169, 4992198.097297691, 5039417.191171282, 5121226.211659575, 5655516.457903466, 6536239.983592863, 6796840.838905711, 7034179.020571499, 7337788.296606228, 7683908.190036806, 7828696.530393433, 8319206.443121823, 8388704.295503063, 8623239.136117589, 9020931.02026966, 9404419.110808251, 9478695.024193969, 9673434.883469487, 10299058.17955038, 10463870.979583556, 10605862.990563348, 11071427.303739721, 11414457.716011811, 11830159.196977325, 12575778.004168224, 12786733.397540575, 13693772.055189503, 14203608.631049773, 14324786.143336514, 14664283.615287637, 14929536.332025617, 15211939.318306966, 15403614.949112855, 16005202.460985499, 16744696.6046045, 16947269.581962824, 17148184.254274257, 17584972.224699233, 17730022.65112408, 18118884.871762555, 18724692.167440157, 18926541.251971267, 19305358.978250932, 19695350.551153686, 20248898.552459616, 20836625.047586918, 24095314.568085436, 24256142.628269497, 24765262.6070588, 25278482.48219174, 25537159.654028352, 27650428.19433923, 28903267.702178027, 31339700.12729209, 34500472.11175867, 35173264.85422504, 35903619.70768189, 35973605.434557065, 36151209.097268775, 37042485.15942802, 48862758.61992921, 65519309.1678002, 91590095.33209643]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |

Level 0 eigenvalues: `[0.0, 0.0, 0.0, 44569.578811503605, 83566.6896919941, 120985.35253146032, 236371.62568598485, 354394.0918444117, 407371.58660704934, 420354.20675748825, 650462.4340296092, 755165.2981912763, 826221.2886468652, 938472.5630696343, 976473.0293105604, 1032768.4830078334, 1209923.9397787622, 1302244.349164216, 1347507.6978561275, 1501277.199735507, 1727166.4293720876, 1999729.96058823, 2046703.549517995, 2206380.78326943, 2293064.7216765033, 2528973.030387253, 2964509.5316747874, 3259555.1332238927, 3362753.6037569134, 3492940.5482082707, 3935243.865389225, 4026208.336944651, 4537903.197909362, 4983744.232488647, 7060462.615028988, 13512496.655801421]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |

shift_inblocks counts: []; Zero pivot row distribution: {'3': 51}; Zero pivot lines (51):
```text
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
```

Conditions: `[{"time": 1796461442.646618, "available_bytes": 7722369024, "load_average": [5.13037109375, 6.06494140625, 4.77099609375]}]`

### L1

squared interpolation weights, normalized per coarse column; singleton and pinned classes may overlap
two-pass global rigid-mode orthonormalization, then B_a^T B_a symmetric Jacobi; eigenvalue cutoff 1e-14*lambda_max (singular-value resolution 1e-7); raw rigid-field zero columns retained separately

| asz | aggregates | B_a zero column | B_a rank<6 | pinned |
| --- | --- | --- | --- | --- |
| 1 | 11 | 0 | 11 | 0 |
| 2 | 8 | 0 | 8 | 0 |
| 3 | 2 | 0 | 1 | 0 |
| 4 | 4 | 0 | 0 | 0 |
| 6 | 7 | 0 | 0 | 0 |
| 7 | 4 | 0 | 0 | 0 |
| 8 | 9 | 0 | 0 | 0 |
| 9 | 2 | 0 | 0 | 0 |
| 10 | 1 | 0 | 0 | 0 |
| 11 | 2 | 0 | 0 | 0 |
| 12 | 2 | 0 | 0 | 0 |
| 14 | 3 | 0 | 0 | 0 |
| 15 | 1 | 0 | 0 | 0 |
| 17 | 2 | 0 | 0 | 0 |
| 18 | 1 | 0 | 0 | 0 |
| 19 | 2 | 0 | 0 | 0 |
| 20 | 1 | 0 | 0 | 0 |
| 23 | 2 | 0 | 0 | 0 |
| 24 | 3 | 0 | 0 | 1 |
| 25 | 1 | 0 | 0 | 0 |
| 27 | 2 | 0 | 0 | 0 |
| 28 | 1 | 0 | 0 | 1 |
| 30 | 1 | 0 | 0 | 0 |
| 33 | 1 | 0 | 0 | 0 |
| 34 | 1 | 0 | 0 | 0 |
| 35 | 3 | 0 | 0 | 0 |
| 37 | 1 | 0 | 0 | 0 |
| 39 | 1 | 0 | 0 | 0 |
| 41 | 1 | 0 | 0 | 0 |
| 42 | 2 | 0 | 0 | 0 |
| 43 | 3 | 0 | 0 | 0 |
| 44 | 1 | 0 | 0 | 0 |
| 49 | 1 | 0 | 0 | 0 |
| 51 | 1 | 0 | 0 | 0 |
| 52 | 1 | 0 | 0 | 0 |
| 53 | 1 | 0 | 0 | 0 |
| 58 | 1 | 0 | 0 | 0 |
| 64 | 1 | 0 | 0 | 0 |
| 65 | 1 | 0 | 0 | 0 |
| 67 | 1 | 0 | 0 | 0 |
| 73 | 1 | 0 | 0 | 0 |
| 74 | 1 | 0 | 0 | 0 |
| 91 | 1 | 0 | 0 | 0 |
| 94 | 1 | 0 | 0 | 0 |

Local B_a zero-column/rank cases and all pinned aggregates (larger rank-deficient aggregates remain separate from singleton zero-row blocks):

| block | asz | pinned | B_a rank | B_a zero columns | raw rigid-field zero columns |
| --- | --- | --- | --- | --- | --- |
| 1 | 24 | PASS | 6 | [] | [] |
| 18 | 28 | PASS | 6 | [] | [] |
| 26 | 1 | FAIL | 3 | [] | [] |
| 27 | 1 | FAIL | 3 | [] | [] |
| 30 | 1 | FAIL | 3 | [] | [] |
| 31 | 1 | FAIL | 3 | [] | [] |
| 59 | 3 | FAIL | 5 | [] | [] |
| 61 | 2 | FAIL | 5 | [] | [] |
| 70 | 2 | FAIL | 5 | [] | [] |
| 74 | 2 | FAIL | 5 | [] | [] |
| 75 | 1 | FAIL | 3 | [] | [] |
| 76 | 2 | FAIL | 5 | [] | [] |
| 78 | 1 | FAIL | 3 | [] | [] |
| 79 | 2 | FAIL | 5 | [] | [] |
| 80 | 1 | FAIL | 3 | [] | [] |
| 84 | 1 | FAIL | 3 | [] | [] |
| 86 | 2 | FAIL | 5 | [] | [] |
| 87 | 2 | FAIL | 5 | [] | [] |
| 89 | 1 | FAIL | 3 | [] | [] |
| 90 | 1 | FAIL | 3 | [] | [] |
| 94 | 1 | FAIL | 3 | [] | [] |
| 95 | 2 | FAIL | 5 | [] | [] |

Zero-row blocks

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |
| 26 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 27 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 30 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 31 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 75 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 78 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 80 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 84 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 89 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 90 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 94 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |

Numerically singular without zero rows

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |

Level 1 eigenvalues: `[51451.67720861318, 93909.35594141897, 144794.56241106137, 279554.23258453695, 513563.3356780942, 975147.2414736658, 3425330.273208989, 4710980.312396489, 5324063.451006219, 6485068.862178198, 8923330.483372513, 12739906.858584808, 16697597.398176698, 19513002.926665526, 26895493.525262713, 27964112.604614772, 28895682.09513979, 31882850.57768875, 32511925.56643726, 34901849.65197497, 35764464.31626831, 38754892.167770304, 39787811.53596969, 40608868.951289915, 42239507.84836916, 42798372.674193636, 44142086.8788181, 44985379.93421046, 47447544.23520918, 48897729.66661766, 50460047.59507284, 52399834.08589166, 53969688.84037659, 54624301.42033889, 55715967.95429888, 56818420.58651869, 57496131.136554204, 59950006.74663716, 62408947.318101004, 63559877.00740373, 65043280.72955314, 65745484.82417437, 68337720.35652459, 68687878.49007224, 71574378.58859645, 72906087.15655117, 73089227.30175616, 74276980.68276611, 76149036.61234654, 78025041.39562917, 80954345.3200243, 83664671.80024146, 84414279.74991463, 86101299.33162266, 88426942.9459869, 90894794.54575321, 92532722.73542672, 93691706.68833116, 96380575.21880803, 97861274.12627986, 102938119.04681829, 106017318.93907093, 107595546.34707843, 120220160.26126394, 124077345.56316102, 127402846.12913562, 129586165.35765763, 130328233.05989943, 139836499.28292927, 140712662.24072105, 145520876.82784113, 151304077.69508296, 162347246.31884667, 168833337.79894564, 179783514.28600648, 183617055.68996063, 204491705.7794369, 370511075.4827732]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

Level 0 eigenvalues: `[52318.662857332325, 99629.61082689212, 161826.77571329504, 283505.0078985552, 633048.3610424118, 728245.5004845074, 972021.0376706264, 3756241.60834799, 4261796.251455404, 4339820.095969596, 8357399.500243394, 10283557.314422134]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

shift_inblocks counts: []; Zero pivot row distribution: {}; Zero pivot lines (0):
```text
```

Conditions: `[{"time": 1796461446.9053292, "available_bytes": 7810744320, "load_average": [4.87939453125, 5.9970703125, 4.755859375]}]`

### L5

squared interpolation weights, normalized per coarse column; singleton and pinned classes may overlap
two-pass global rigid-mode orthonormalization, then B_a^T B_a symmetric Jacobi; eigenvalue cutoff 1e-14*lambda_max (singular-value resolution 1e-7); raw rigid-field zero columns retained separately

| asz | aggregates | B_a zero column | B_a rank<6 | pinned |
| --- | --- | --- | --- | --- |
| 1 | 36 | 0 | 36 | 0 |
| 2 | 32 | 0 | 32 | 1 |
| 3 | 15 | 0 | 4 | 0 |
| 4 | 11 | 0 | 1 | 0 |
| 5 | 15 | 0 | 0 | 0 |
| 6 | 10 | 0 | 0 | 0 |
| 7 | 14 | 0 | 0 | 0 |
| 8 | 5 | 0 | 0 | 0 |
| 9 | 11 | 0 | 0 | 0 |
| 10 | 5 | 0 | 0 | 0 |
| 11 | 13 | 0 | 0 | 0 |
| 12 | 9 | 0 | 0 | 1 |
| 13 | 5 | 0 | 0 | 0 |
| 14 | 5 | 0 | 0 | 0 |
| 15 | 7 | 0 | 0 | 0 |
| 16 | 6 | 0 | 0 | 0 |
| 17 | 3 | 0 | 0 | 0 |
| 18 | 4 | 0 | 0 | 0 |
| 19 | 6 | 0 | 0 | 0 |
| 20 | 2 | 0 | 0 | 0 |
| 21 | 1 | 0 | 0 | 0 |
| 22 | 5 | 0 | 0 | 0 |
| 23 | 3 | 0 | 0 | 0 |
| 24 | 1 | 0 | 0 | 0 |
| 25 | 2 | 0 | 0 | 0 |
| 26 | 1 | 0 | 0 | 0 |
| 27 | 6 | 0 | 0 | 0 |
| 28 | 2 | 0 | 0 | 0 |
| 31 | 1 | 0 | 0 | 0 |

Local B_a zero-column/rank cases and all pinned aggregates (larger rank-deficient aggregates remain separate from singleton zero-row blocks):

| block | asz | pinned | B_a rank | B_a zero columns | raw rigid-field zero columns |
| --- | --- | --- | --- | --- | --- |
| 1 | 12 | PASS | 6 | [] | [] |
| 4 | 2 | FAIL | 5 | [] | [] |
| 6 | 2 | PASS | 4 | [] | [4] |
| 9 | 1 | FAIL | 3 | [] | [] |
| 10 | 1 | FAIL | 3 | [] | [] |
| 12 | 2 | FAIL | 5 | [] | [] |
| 18 | 1 | FAIL | 3 | [] | [] |
| 20 | 1 | FAIL | 3 | [] | [] |
| 38 | 1 | FAIL | 3 | [] | [] |
| 44 | 1 | FAIL | 3 | [] | [] |
| 50 | 2 | FAIL | 5 | [] | [] |
| 57 | 1 | FAIL | 3 | [] | [] |
| 61 | 2 | FAIL | 5 | [] | [] |
| 65 | 4 | FAIL | 5 | [] | [] |
| 67 | 2 | FAIL | 5 | [] | [] |
| 69 | 1 | FAIL | 3 | [] | [] |
| 70 | 2 | FAIL | 5 | [] | [] |
| 76 | 1 | FAIL | 3 | [] | [] |
| 77 | 2 | FAIL | 5 | [] | [] |
| 80 | 2 | FAIL | 5 | [] | [] |
| 84 | 2 | FAIL | 5 | [] | [] |
| 85 | 1 | FAIL | 3 | [] | [] |
| 89 | 1 | FAIL | 3 | [] | [] |
| 90 | 3 | FAIL | 5 | [] | [] |
| 91 | 2 | FAIL | 5 | [] | [] |
| 92 | 1 | FAIL | 3 | [] | [] |
| 95 | 1 | FAIL | 3 | [] | [] |
| 99 | 1 | FAIL | 3 | [] | [] |
| 108 | 1 | FAIL | 3 | [] | [] |
| 111 | 1 | FAIL | 3 | [] | [3] |
| 117 | 1 | FAIL | 3 | [] | [] |
| 118 | 2 | FAIL | 5 | [] | [] |
| 119 | 2 | FAIL | 5 | [] | [] |
| 120 | 1 | FAIL | 3 | [] | [] |
| 130 | 2 | FAIL | 5 | [] | [] |
| 131 | 2 | FAIL | 5 | [] | [] |
| 136 | 2 | FAIL | 5 | [] | [] |
| 141 | 2 | FAIL | 5 | [] | [] |
| 144 | 2 | FAIL | 5 | [] | [] |
| 145 | 1 | FAIL | 3 | [] | [] |
| 149 | 2 | FAIL | 5 | [] | [] |
| 150 | 1 | FAIL | 3 | [] | [] |
| 153 | 1 | FAIL | 3 | [] | [] |
| 155 | 1 | FAIL | 3 | [] | [] |
| 157 | 1 | FAIL | 3 | [] | [] |
| 162 | 2 | FAIL | 5 | [] | [] |
| 166 | 1 | FAIL | 3 | [] | [] |
| 168 | 3 | FAIL | 5 | [] | [] |
| 174 | 1 | FAIL | 3 | [] | [] |
| 177 | 1 | FAIL | 3 | [] | [] |
| 178 | 2 | FAIL | 5 | [] | [] |
| 183 | 2 | FAIL | 5 | [] | [] |
| 186 | 2 | FAIL | 5 | [] | [] |
| 187 | 3 | FAIL | 5 | [] | [] |
| 189 | 1 | FAIL | 3 | [] | [] |
| 192 | 1 | FAIL | 3 | [] | [] |
| 198 | 1 | FAIL | 3 | [] | [] |
| 199 | 2 | FAIL | 5 | [] | [] |
| 201 | 1 | FAIL | 3 | [] | [] |
| 202 | 1 | FAIL | 3 | [] | [] |
| 207 | 2 | FAIL | 5 | [] | [] |
| 209 | 2 | FAIL | 5 | [] | [] |
| 210 | 1 | FAIL | 3 | [] | [] |
| 211 | 2 | FAIL | 5 | [] | [] |
| 215 | 2 | FAIL | 5 | [] | [] |
| 217 | 2 | FAIL | 5 | [] | [] |
| 218 | 1 | FAIL | 3 | [] | [] |
| 220 | 2 | FAIL | 5 | [] | [] |
| 221 | 1 | FAIL | 3 | [] | [] |
| 222 | 2 | FAIL | 5 | [] | [] |
| 223 | 2 | FAIL | 5 | [] | [] |
| 225 | 1 | FAIL | 3 | [] | [] |
| 227 | 1 | FAIL | 3 | [] | [] |
| 230 | 3 | FAIL | 5 | [] | [] |

Zero-row blocks

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |
| 9 | 1 | FAIL | [3, 4, 5] | 0 | 84112799 |
| 10 | 1 | FAIL | [3, 4, 5] | 0 | 3.5997043e+08 |
| 18 | 1 | FAIL | [3, 4, 5] | 0 | 3.4258797e+08 |
| 20 | 1 | FAIL | [3, 4, 5] | 0 | 6.8345026e+08 |
| 38 | 1 | FAIL | [3, 4, 5] | 0 | 3.4907475e+08 |
| 44 | 1 | FAIL | [3, 4, 5] | 0 | 1.6855017e+08 |
| 57 | 1 | FAIL | [3, 4, 5] | 0 | 6.4812819e+08 |
| 69 | 1 | FAIL | [3, 4, 5] | 0 | 6.3998159e+08 |
| 76 | 1 | FAIL | [3, 4, 5] | 0 | 6.7269092e+08 |
| 85 | 1 | FAIL | [3, 4, 5] | 0 | 1.4150498e+09 |
| 89 | 1 | FAIL | [3, 4, 5] | 0 | 6.4228429e+08 |
| 92 | 1 | FAIL | [3, 4, 5] | 0 | 6.4812819e+08 |
| 95 | 1 | FAIL | [3, 4, 5] | 0 | 6.4812819e+08 |
| 99 | 1 | FAIL | [3, 4, 5] | 0 | 6.4812819e+08 |
| 108 | 1 | FAIL | [3, 4, 5] | 0 | 6.4228429e+08 |
| 111 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 117 | 1 | FAIL | [3, 4, 5] | 0 | 1.2851921e+09 |
| 120 | 1 | FAIL | [3, 4, 5] | 0 | 6.6919504e+08 |
| 145 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 150 | 1 | FAIL | [3, 4, 5] | 0 | 1.3523745e+09 |
| 153 | 1 | FAIL | [3, 4, 5] | 0 | 1.3523745e+09 |
| 155 | 1 | FAIL | [3, 4, 5] | 0 | 1.4150498e+09 |
| 157 | 1 | FAIL | [3, 4, 5] | 0 | 1.4150498e+09 |
| 166 | 1 | FAIL | [3, 4, 5] | 0 | 1.2851921e+09 |
| 174 | 1 | FAIL | [3, 4, 5] | 0 | 3.0647897e+08 |
| 177 | 1 | FAIL | [3, 4, 5] | 0 | 2.4569621e+09 |
| 189 | 1 | FAIL | [3, 4, 5] | 0 | 2.5967006e+09 |
| 192 | 1 | FAIL | [3, 4, 5] | 0 | 2.5967006e+09 |
| 198 | 1 | FAIL | [3, 4, 5] | 0 | 2.5185174e+09 |
| 201 | 1 | FAIL | [3, 4, 5] | 0 | 2.5185174e+09 |
| 202 | 1 | FAIL | [3, 4, 5] | 0 | 1.2398253e+09 |
| 210 | 1 | FAIL | [3, 4, 5] | 0 | 1.2398253e+09 |
| 218 | 1 | FAIL | [3, 4, 5] | 0 | 1.2022735e+09 |
| 221 | 1 | FAIL | [3, 4, 5] | 0 | 1.2398253e+09 |
| 225 | 1 | FAIL | [3, 4, 5] | 0 | 1.2966927e+09 |
| 227 | 1 | FAIL | [3, 4, 5] | 0 | 2.5967006e+09 |

Numerically singular without zero rows

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |

Level 1 eigenvalues: `[0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 44284.90645978899, 85142.81499161701, 125864.90314815941, 252964.8983440262, 394700.19208001817, 855679.7688922355, 1552033.2862736436, 2159934.110623876, 2355579.810041275, 2462509.6939307554, 2632238.2967035286, 3077558.022098198, 3893454.8457586668, 4077661.058139601, 4199078.844371624, 4548119.8599029705, 4698175.7359017255, 4911176.607232948, 4927429.169379169, 4992198.097297691, 5039417.191171282, 5121226.211659575, 5655516.457903466, 6536239.983592863, 6796840.838905711, 7034179.020571499, 7337788.296606228, 7683908.190036806, 7828696.530393433, 8319206.443121823, 8388704.295503063, 8623239.136117589, 9020931.02026966, 9404419.110808251, 9478695.024193969, 9673434.883469487, 10299058.17955038, 10463870.979583556, 10605862.990563348, 11071427.303739721, 11414457.716011811, 11830159.196977325, 12575778.004168224, 12786733.397540575, 13693772.055189503, 14203608.631049773, 14324786.143336514, 14664283.615287637, 14929536.332025617, 15211939.318306966, 15403614.949112855, 16005202.460985499, 16744696.6046045, 16947269.581962824, 17148184.254274257, 17584972.224699233, 17730022.65112408, 18118884.871762555, 18724692.167440157, 18926541.251971267, 19305358.978250932, 19695350.551153686, 20248898.552459616, 20836625.047586918, 24095314.568085436, 24256142.628269497, 24765262.6070588, 25278482.48219174, 25537159.654028352, 27650428.19433923, 28903267.702178027, 31339700.12729209, 34500472.11175867, 35173264.85422504, 35903619.70768189, 35973605.434557065, 36151209.097268775, 37042485.15942802, 48862758.61992921, 65519309.1678002, 91590095.33209643]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |

Level 0 eigenvalues: `[0.0, 0.0, 0.0, 44569.578811503605, 83566.6896919941, 120985.35253146032, 236371.62568598485, 354394.0918444117, 407371.58660704934, 420354.20675748825, 650462.4340296092, 755165.2981912763, 826221.2886468652, 938472.5630696343, 976473.0293105604, 1032768.4830078334, 1209923.9397787622, 1302244.349164216, 1347507.6978561275, 1501277.199735507, 1727166.4293720876, 1999729.96058823, 2046703.549517995, 2206380.78326943, 2293064.7216765033, 2528973.030387253, 2964509.5316747874, 3259555.1332238927, 3362753.6037569134, 3492940.5482082707, 3935243.865389225, 4026208.336944651, 4537903.197909362, 4983744.232488647, 7060462.615028988, 13512496.655801421]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |
| 0 | 0 | 0 |
| 0 | 0 | 0 |
| 0 | 0 | 0 |

shift_inblocks counts: [3]; Zero pivot row distribution: {}; Zero pivot lines (0):
```text
```

Conditions: `[{"time": 1796461450.3525913, "available_bytes": 7929651200, "load_average": [4.87939453125, 5.9970703125, 4.755859375]}]`

## 实测：本轮研究测量

以下逐列保留负结果和停手原因；未完成的拟合不外推。
本轮归档 61 项 A 子运行（完整 A 清单 161 项）；其余未完成项与停手原因见下文。

完整结果 60 项；未完成运行不补造数据，三次计时不齐的配置不称三次中位数。
B/C 轮次、B 组 8×6 与 16×12 的 R2/PV、AIJ/BAIJ 子项、内存斜率与 C 组 LU 填充拟合均未测；停手后不再开跑。
连接中断后仅恢复未完成的第 61 项及后续顺序；15 项已完成子运行的 wrapper 环境元数据丢失，原始 JSON、退出码和 stderr 保留，不补造 load/RSS 数据。
前 60 项来自前序执行：最大重启次数为 2，移除额外停滞上限不改变这些结果。
A 组 AR=33 的 LU：R1=7.436980402e-5，真残差 9.657294261e-13；R2 参考无效（LU 未达 R1）。按 A 组专门规则记录该负结果，不修改 R1 门。
早期 AR=33 的 t01/t05 JSON error 被后续参考 LU 的 R1 失败覆盖；原始数据照存，下面另列原始 stderr 的预条件子失败消息。驱动现已保留原始失败原因。


| case/config | exits | converged | ksp_reason | iterations | peak_rss_mib | original setup stderr |
| --- | --- | --- | --- | --- | --- | --- |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | [6, 6, 6] | FAIL | -11 | 0 | 1630.2891 | PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=3 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | [6, 6, 6] | FAIL | -11 | 0 | 2083.8945 | PETSc preconditioner setup failed; level=1 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=3 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=4 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=5 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | [6, 6, 6] | FAIL | -11 | 0 | 1620.8867 | PETSc preconditioner setup failed; level=1 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=3 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=4 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | [6, 6, 6] | FAIL | -11 | 0 | 2189.957 | PETSc preconditioner setup failed; level=1 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=3 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=4 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=5 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=6 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
## LS-B2 synthetic benchmark

实测: raw child results and timing medians; missing runs remain failures.

60 completed A children retained; only the unfinished child 60 and later prescribed children resumed.
15 recovered children have original JSON/exit/stderr; their wrapper-only environmental metadata was lost during the network interruption and is unavailable.
Continuation exit: 1
600-second/4096-MiB run limit exceeded: elapsed=600.02 s, observed_peak_rss=954.45 MiB; report M3-LS


### Runs

| suite/case/config | status | exits | gate_role | record_only_reason | converged | correct | ksp_reason | n_dof | nnz | iterations | restarts | true_rel_residual | omega_inf | digits | setup_seconds | solve_seconds | wu_seconds | wu_per_digit | setup_wu | peak_rss_mib | operator_complexity | energy_err_exact | energy_err_hs_estimate | r1_max_rel_err | pv_rel_err_exact | r2_max_rel_diff | r2_pv_rel_diff | error | repeatability |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'lu', None, 'aij', False) | 实测 | [0, 0, 0] | gate | N/A | PASS | PASS | 2 | 86427 | 14750431 | 1 | 0 | 7.8944774e-13 | 8.3284868e-16 | 12.102677 | 34.366237 | 0.46306081 | 0.028830907 | N/A | 1209.8347 | 1473.3594 | N/A | 2.2653023e-10 | N/A | 4.5734288e-09 | 1.127798e-08 | N/A | N/A | N/A | {'iterations': [1, 1, 1], 'max_difference': 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | 实测 | [0, 0, 0] | gate | N/A | PASS | PASS | 2 | 86427 | 14750431 | 351 | 2 | 9.346261e-13 | 1.1058899e-15 | 12.029362 | 2.4873881 | 51.72549 | 0.027559338 | 147.729 | 89.731547 | 1517.0742 | 1.0159762 | 8.2139937e-11 | N/A | 1.6567188e-09 | 4.0809409e-09 | 2.9179538e-09 | 7.1970387e-09 | N/A | {'iterations': [351, 351, 351], 'max_difference': 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | 实测 | [6, 6, 6] | gate | N/A | FAIL | FAIL | -11 | 86427 | 14750431 | 0 | 0 | N/A | N/A | 0 | 7.8398 | 0.000205095 | 0.027972249 | N/A | 288.74228 | 1630.2891 | 1.3726782 | N/A | N/A | N/A | N/A | N/A | N/A | PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=3 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT | {'iterations': [0, 0, 0], 'max_difference': 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | 实测 | [6, 6, 6] | gate | N/A | FAIL | FAIL | -11 | 86427 | 14750431 | 0 | 0 | N/A | N/A | 0 | 59.366046 | 0.000633512 | 0.027699867 | N/A | 2143.1889 | 2083.8945 | 3.3052433 | N/A | N/A | N/A | N/A | N/A | N/A | PETSc preconditioner setup failed; level=1 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=3 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=4 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=5 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT | {'iterations': [0, 0, 0], 'max_difference': 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | 实测 | [0, 0, 0] | gate | N/A | PASS | PASS | 2 | 86427 | 14750431 | 142 | 1 | 9.0220027e-13 | 6.6984606e-16 | 12.044697 | 9.8901451 | 43.794762 | 0.02759943 | 160.40696 | 442.74868 | 1627.2422 | 1.3726782 | 7.5459287e-11 | 0 | 1.4903253e-09 | 3.844688e-09 | 3.0835658e-09 | 7.4332916e-09 | N/A | {'iterations': [142, 142, 142], 'max_difference': 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | 实测 | [0, 0, 0] | gate | N/A | PASS | PASS | 2 | 86427 | 14750431 | 77 | 0 | 9.6118315e-13 | 7.6879505e-16 | 12.017194 | 78.235683 | 77.185062 | 0.028858787 | 218.9337 | 2291.232 | 2083.9219 | 3.3052433 | 8.3354015e-11 | 0 | 1.6619077e-09 | 4.1742627e-09 | 2.91205e-09 | 7.1037168e-09 | N/A | {'iterations': [77, 77, 77], 'max_difference': 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's05', 'aij', False) | 实测 | [0, 0, 0] | gate | N/A | PASS | PASS | 2 | 86427 | 14750431 | 202 | 2 | 9.6873829e-13 | 8.406118e-16 | 12.013794 | 8.0119954 | 373.75729 | 0.030357181 | 998.09916 | 259.48956 | 3351.3906 | N/A | 8.6518918e-11 | N/A | 1.7120642e-09 | 4.3404817e-09 | 2.8684769e-09 | 6.9374978e-09 | N/A | {'iterations': [202, 202, 202], 'max_difference': 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | 实测 | [0, 0, 0] | gate | N/A | PASS | PASS | 2 | 86427 | 14750431 | 214 | 1 | 7.5633603e-13 | 9.4524025e-16 | 12.121285 | 5.8342472 | 318.86722 | 0.028868807 | 911.23916 | 218.80461 | 3764.4688 | N/A | 8.0295949e-11 | N/A | 1.602265e-09 | 4.0078329e-09 | 2.9718048e-09 | 7.2701467e-09 | N/A | {'iterations': [214, 214, 214], 'max_difference': 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | 实测 | [0, 0, 0] | gate | N/A | PASS | PASS | 2 | 86427 | 14750431 | 37 | 0 | 7.8068857e-13 | 9.6753638e-16 | 12.107522 | 0.82746595 | 7.4405617 | 0.025968283 | 23.665039 | 31.864485 | 1561.9062 | 1.1045247 | 7.6316061e-11 | 0 | 1.5288562e-09 | 3.8044121e-09 | 3.0452577e-09 | 7.4735675e-09 | N/A | {'iterations': [37, 37, 37], 'max_difference': 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | 实测 | [0, 0, 0] | gate | N/A | PASS | PASS | 2 | 86427 | 14750431 | 37 | 0 | 7.946614e-13 | 6.7408588e-16 | 12.099818 | 0.8198385 | 7.666688 | 0.02497953 | 25.365574 | 34.068537 | 1560.5547 | 1.1045247 | 7.3176455e-11 | 0 | 1.4569316e-09 | 3.6565686e-09 | 3.1171816e-09 | 7.621411e-09 | N/A | {'iterations': [37, 37, 37], 'max_difference': 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'lu', None, 'aij', False) | 实测 | [5, 5, 5] | gate | N/A | PASS | FAIL | 2 | 86427 | 14750449 | 1 | 0 | 9.6572943e-13 | 1.3856706e-15 | 12.015145 | 28.079038 | 0.32513249 | 0.02627007 | N/A | 1060.9388 | 1443.4102 | N/A | 4.1658533e-08 | N/A | 7.4369804e-05 | 0.00021688646 | N/A | N/A | N/A | {'iterations': [1, 1, 1], 'max_difference': 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | 实测 | [6, 6, 6] | gate | N/A | FAIL | FAIL | -3 | 86427 | 14750449 | 1000 | 0 | 6.4118698e-06 | 2.9709668e-09 | 5.1930153 | 2.4502167 | 134.07379 | 0.027212893 | N/A | 86.069475 | 1487.1914 | 1.0159762 | 0.00022015129 | 1.5241973e-05 | N/A | N/A | N/A | N/A | reference invalid: LU failed R1; R1=0.000074 | {'iterations': [1000, 1000, 1000], 'max_difference': 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | 实测 | [6, 6, 6] | gate | N/A | FAIL | FAIL | -11 | 86427 | 14750449 | 0 | 0 | N/A | N/A | 0 | 9.8129096 | 0.000571151 | 0.028883072 | N/A | 339.74605 | 1620.8867 | 1.4551946 | N/A | N/A | N/A | N/A | N/A | N/A | reference invalid: LU failed R1; R1=0.000074 | {'iterations': [0, 0, 0], 'max_difference': 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | 实测 | [6, 6, 6] | gate | N/A | FAIL | FAIL | -11 | 86427 | 14750449 | 0 | 0 | N/A | N/A | 0 | 92.615295 | 0.000956089 | 0.027321935 | N/A | 3389.778 | 2189.957 | 3.8208619 | N/A | N/A | N/A | N/A | N/A | N/A | reference invalid: LU failed R1; R1=0.000074 | {'iterations': [0, 0, 0], 'max_difference': 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | 实测 | [6, 6, 6] | gate | N/A | FAIL | FAIL | -3 | 86427 | 14750449 | 1000 | 0 | 3.2221709e-06 | 1.2043666e-09 | 5.4918514 | 9.9905926 | 332.27143 | 0.028146251 | N/A | 354.95287 | 1601.7148 | 1.4551946 | 8.2501652e-05 | 9.7634117e-06 | N/A | N/A | N/A | N/A | N/A | {'iterations': [1000, 1000, 1000], 'max_difference': 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | 缺失 | [None] | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A | N/A |

B pmg_colagg pbj: 只记录、不作门（small 中不作门）；研究三门照常列出。

B colgmg_highar: 只记录、不作门（M3-LS [U-20261205-063]：被测方法换成带精化的版本，不是放宽门）。
B lu: 只记录、不作门（M3-LS [U-20261205-063]：对照，坐实 LU 是否同样过不了 R1）。
B colgmg_highar_ir: 须过项，R2/PV 对同矩阵 LU 精化解 ≤1e-6（Zhiwei 2026-12-05 15:49）；R1/PV 对解析解只记录。

### B 组组装舍入下限

实测；组装舍入下限是组装与几何的属性，已转连续介质求解器（Zhiwei 2026-12-05 15:49）。不外推实板 κ。

| case/config | lu_ref_r1_max_rel_err | lu_ref_pv_rel_err | kappa_inf_est | kappa_u | lu_ref_last_correction_rel |
| --- | --- | --- | --- | --- | --- |

16×12 kz2、32×24 kz1、24×18 kz2：未跑：LU 内存超出运行安全上限 4096 MiB（16×12 kz2 已实测超限，其余推断）。

### B 组 R2/PV 门

| case/config | gate_role | r2_max_rel_diff | r2_pv_rel_diff | true_rel_residual | iterations | correct |
| --- | --- | --- | --- | --- | --- | --- |

### IR log

| case/config | step | ksp_iterations | iterations | true_rel_residual | true_rel_residual_dot2 | r1_max_rel_err | pv_rel_err_exact | r2_max_rel_diff | r2_pv_rel_diff | omega_inf |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |

| whole-column run | component E_count (highar-alt gate; not an LS-B2 gate) |
| --- | --- |

### Three gates

Correctness is required before gates; unavailable A robustness baselines are N/A.
Memory PASS at these sizes: 过（本卡规模恒过；实板内存门以 K1/E8 为准）.

| case/config | a① | a② | a③ | b | c | 三门同过 |
| --- | --- | --- | --- | --- | --- | --- |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'lu', None, 'aij', False) | N/A | N/A | N/A | N/A | N/A | N/A |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | PASS | FAIL | FAIL | PASS | FAIL | FAIL |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | FAIL | FAIL | FAIL | PASS | N/A | FAIL |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | FAIL | FAIL | FAIL | PASS | N/A | FAIL |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | PASS | FAIL | FAIL | PASS | FAIL | FAIL |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | PASS | FAIL | FAIL | PASS | FAIL | FAIL |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's05', 'aij', False) | PASS | N/A | N/A | PASS | FAIL | FAIL |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | PASS | N/A | N/A | PASS | FAIL | FAIL |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | PASS | N/A | N/A | PASS | FAIL | FAIL |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | PASS | N/A | N/A | PASS | FAIL | FAIL |
| ('a', 'A', 48, 16, 2, 33, 1, 'lu', None, 'aij', False) | N/A | N/A | N/A | N/A | N/A | N/A |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | FAIL | FAIL | FAIL | PASS | N/A | FAIL |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | FAIL | FAIL | FAIL | PASS | N/A | FAIL |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | FAIL | FAIL | FAIL | PASS | N/A | FAIL |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | FAIL | FAIL | FAIL | PASS | N/A | FAIL |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | FAIL | N/A | N/A | N/A | N/A | FAIL |

无方法三门同过

### A iteration robustness ratios

AR ratios use E ratio 1; contrast ratios use AR 33. High-contrast aspect-ratio sweeps were not prescribed.

| method | variant | baseline (AR,E) | target (AR,E) | N target/N base | ≤1.5 |
| --- | --- | --- | --- | --- | --- |
| gamg | N/A | (3.3, 1) | (33, 1) | N/A | N/A |
| gamg | N/A | (3.3, 1) | (167, 1) | N/A | N/A |
| gamg | N/A | (33, 1) | (33, 47000) | N/A | N/A |
| gamg_tuned | t01 | (3.3, 1) | (33, 1) | N/A | N/A |
| gamg_tuned | t01 | (3.3, 1) | (167, 1) | N/A | N/A |
| gamg_tuned | t01 | (33, 1) | (33, 47000) | N/A | N/A |
| gamg_tuned | t05 | (3.3, 1) | (33, 1) | N/A | N/A |
| gamg_tuned | t05 | (3.3, 1) | (167, 1) | N/A | N/A |
| gamg_tuned | t05 | (33, 1) | (33, 47000) | N/A | N/A |
| gamg_tuned | t01l1（实测，根因待确认） | (3.3, 1) | (33, 1) | N/A | N/A |
| gamg_tuned | t01l1（实测，根因待确认） | (3.3, 1) | (167, 1) | N/A | N/A |
| gamg_tuned | t01l1（实测，根因待确认） | (33, 1) | (33, 47000) | N/A | N/A |
| gamg_tuned | t05l1（实测，根因待确认） | (3.3, 1) | (33, 1) | N/A | N/A |
| gamg_tuned | t05l1（实测，根因待确认） | (3.3, 1) | (167, 1) | N/A | N/A |
| gamg_tuned | t05l1（实测，根因待确认） | (33, 1) | (33, 47000) | N/A | N/A |
| boomeramg | s05 | (3.3, 1) | (33, 1) | N/A | N/A |
| boomeramg | s05 | (3.3, 1) | (167, 1) | N/A | N/A |
| boomeramg | s05 | (33, 1) | (33, 47000) | N/A | N/A |
| boomeramg | s08 | (3.3, 1) | (33, 1) | N/A | N/A |
| boomeramg | s08 | (3.3, 1) | (167, 1) | N/A | N/A |
| boomeramg | s08 | (33, 1) | (33, 47000) | N/A | N/A |
| pmg_colagg | pbj | (3.3, 1) | (33, 1) | N/A | N/A |
| pmg_colagg | pbj | (3.3, 1) | (167, 1) | N/A | N/A |
| pmg_colagg | pbj | (33, 1) | (33, 47000) | N/A | N/A |
| pmg_colagg | sj | (3.3, 1) | (33, 1) | N/A | N/A |
| pmg_colagg | sj | (3.3, 1) | (167, 1) | N/A | N/A |
| pmg_colagg | sj | (33, 1) | (33, 47000) | N/A | N/A |

### Floors

| case/config | status | floor_measured_min | floor_last20_min | floor_last20_max | x_iterate_max_norm_inf | floor_theory | floor_kappa_bound | kappa_inf_est |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'lu', None, 'aij', False) | 实测 | 7.8944774e-13 | 7.8944774e-13 | 1 | 0.011 | 1.4332825e-14 | 1.3825071e-06 | 1.2452517e+10 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | 实测 | 9.346261e-13 | 9.346261e-13 | 1.8883836e-12 | 0.011099885 | 1.4462973e-14 | 1.3950608e-06 | 1.2452517e+10 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | 实测 | N/A | N/A | N/A | N/A | N/A | N/A | N/A |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | 实测 | N/A | N/A | N/A | N/A | N/A | N/A | N/A |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | 实测 | 9.0220027e-13 | 9.0220027e-13 | 5.156223e-12 | 0.011184342 | 1.457302e-14 | 1.4056757e-06 | 1.2452517e+10 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | 实测 | 9.6118315e-13 | 9.6118315e-13 | 2.3821264e-09 | 0.011114695 | 1.4482271e-14 | 1.3969223e-06 | 1.2452517e+10 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's05', 'aij', False) | 实测 | 9.6873829e-13 | 9.6873829e-13 | 1.9335127e-09 | 0.011094503 | 1.4455961e-14 | 1.3943844e-06 | 1.2452517e+10 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | 实测 | 7.5633603e-13 | 7.5633603e-13 | 2.599388e-09 | 0.011040173 | 1.4385169e-14 | 1.3875561e-06 | 1.2452517e+10 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | 实测 | 7.8068857e-13 | 7.8068857e-13 | 5.4912942e-07 | 0.011003562 | 1.4337466e-14 | 1.3829548e-06 | 1.2452517e+10 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | 实测 | 7.946614e-13 | 7.946614e-13 | 5.5322015e-07 | 0.01100391 | 1.4337919e-14 | 1.3829984e-06 | 1.2452517e+10 |
| ('a', 'A', 48, 16, 2, 33, 1, 'lu', None, 'aij', False) | 实测 | 9.6572943e-13 | 9.6572943e-13 | 1 | 0.10999351 | 1.2504818e-14 | 0.00075316848 | 6.7839386e+12 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | 实测 | 5.1812633e-06 | 5.451235e-06 | 6.4118698e-06 | 0.11052932 | 1.2565733e-14 | 0.00077406598 | 6.7839386e+12 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | 实测 | N/A | N/A | N/A | N/A | N/A | N/A | N/A |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | 实测 | N/A | N/A | N/A | N/A | N/A | N/A | N/A |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | 实测 | 3.1946184e-06 | 3.1946184e-06 | 3.3832094e-06 | 0.11285254 | 1.2829851e-14 | 0.00081007011 | 6.7839386e+12 |

### 地板高于受保护门

待首席整理选项、Zhiwei 裁定。受保护门仍为 1e-12。

| case | measured | theory | kappa bound | omega_inf |
| --- | --- | --- | --- | --- |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | 5.1812633e-06 | 1.2565733e-14 | 0.00077406598 | 2.9709668e-09 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | 3.1946184e-06 | 1.2829851e-14 | 0.00081007011 | 1.2043666e-09 |

### Memory and AIJ/BAIJ

Raw PETSc bytes and formula estimates are separate; peak RSS includes every allocation in the child, including reference LU.

MatGetInfo/formula discrepancy >10%: ('a', 'A', 48, 16, 2, 3.3, 1, 'lu', None, 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's05', 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('a', 'A', 48, 16, 2, 33, 1, 'lu', None, 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False); raw values retained.

MatGetInfo/formula discrepancy >10%: ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False); raw values retained.

| case/config | memory component | bytes / bytes_per_dof / formula / checkpoints |
| --- | --- | --- |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'lu', None, 'aij', False) | krylov | {"bytes": 4148496, "bytes_per_dof": 48} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'lu', None, 'aij', False) | mfem_sparse | {"bytes": 177350884, "bytes_per_dof": 2052.0310088282595} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'lu', None, 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'lu', None, 'aij', False) | pc_interp | null |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'lu', None, 'aij', False) | pc_levels | null |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'lu', None, 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 177350884} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'lu', None, 'aij', False) | rss_checkpoints | {"mesh_fes": 33947648, "mfem_assembled": 214102016, "mfem_released": 218546176, "pc_setup": 1545523200, "petsc_copied": 395489280, "solve": 1545523200} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | krylov | {"bytes": 4148496, "bytes_per_dof": 48} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | mfem_sparse | {"bytes": 177350884, "bytes_per_dof": 2052.0310088282595} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 177350884} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | rss_checkpoints | {"mesh_fes": 33865728, "mfem_assembled": 214073344, "mfem_released": 218501120, "pc_setup": 266199040, "petsc_copied": 395460608, "solve": 266199040} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | krylov | {"bytes": 4148496, "bytes_per_dof": 48} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | mfem_sparse | {"bytes": 177350884, "bytes_per_dof": 2052.0310088282595} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 177350884} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | rss_checkpoints | {"mesh_fes": 33353728, "mfem_assembled": 213479424, "mfem_released": 217911296, "pc_setup": 384233472, "petsc_copied": 394866688, "solve": 384299008} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | krylov | {"bytes": 4148496, "bytes_per_dof": 48} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | mfem_sparse | {"bytes": 177350884, "bytes_per_dof": 2052.0310088282595} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 177350884} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | rss_checkpoints | {"mesh_fes": 32813056, "mfem_assembled": 212938752, "mfem_released": 217350144, "pc_setup": 859320320, "petsc_copied": 394326016, "solve": 859385856} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | krylov | {"bytes": 4148496, "bytes_per_dof": 48} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | mfem_sparse | {"bytes": 177350884, "bytes_per_dof": 2052.0310088282595} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 177350884} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | rss_checkpoints | {"mesh_fes": 33361920, "mfem_assembled": 213487616, "mfem_released": 217874432, "pc_setup": 377094144, "petsc_copied": 394874880, "solve": 379166720} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | krylov | {"bytes": 4148496, "bytes_per_dof": 48} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | mfem_sparse | {"bytes": 177350884, "bytes_per_dof": 2052.0310088282595} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 177350884} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | rss_checkpoints | {"mesh_fes": 33206272, "mfem_assembled": 213188608, "mfem_released": 217649152, "pc_setup": 858300416, "petsc_copied": 394608640, "solve": 858365952} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's05', 'aij', False) | krylov | {"bytes": 4148496, "bytes_per_dof": 48} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's05', 'aij', False) | mfem_sparse | {"bytes": 177350884, "bytes_per_dof": 2052.0310088282595} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's05', 'aij', False) | pc_coarse_factor | null |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's05', 'aij', False) | pc_interp | null |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's05', 'aij', False) | pc_levels | null |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's05', 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 177350884} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's05', 'aij', False) | rss_checkpoints | {"mesh_fes": 33021952, "mfem_assembled": 213065728, "mfem_released": 217522176, "pc_setup": 2187476992, "petsc_copied": 394485760, "solve": 2187476992} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | krylov | {"bytes": 4148496, "bytes_per_dof": 48} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | mfem_sparse | {"bytes": 177350884, "bytes_per_dof": 2052.0310088282595} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | pc_coarse_factor | null |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | pc_interp | null |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | pc_levels | null |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 177350884} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | rss_checkpoints | {"mesh_fes": 33603584, "mfem_assembled": 213598208, "mfem_released": 218050560, "pc_setup": 2637193216, "petsc_copied": 395038720, "solve": 2637385728} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | krylov | {"bytes": 4148496, "bytes_per_dof": 48} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | mfem_sparse | {"bytes": 177350884, "bytes_per_dof": 2052.0310088282595} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 177350884} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | rss_checkpoints | {"mesh_fes": 32624640, "mfem_assembled": 212705280, "mfem_released": 217161728, "pc_setup": 309665792, "petsc_copied": 394125312, "solve": 309665792} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | krylov | {"bytes": 4148496, "bytes_per_dof": 48} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | mfem_sparse | {"bytes": 177350884, "bytes_per_dof": 2052.0310088282595} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 177350884} |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | rss_checkpoints | {"mesh_fes": 33009664, "mfem_assembled": 212992000, "mfem_released": 217427968, "pc_setup": 308625408, "petsc_copied": 394412032, "solve": 308625408} |
| ('a', 'A', 48, 16, 2, 33, 1, 'lu', None, 'aij', False) | krylov | {"bytes": 4148496, "bytes_per_dof": 48} |
| ('a', 'A', 48, 16, 2, 33, 1, 'lu', None, 'aij', False) | mfem_sparse | {"bytes": 177351100, "bytes_per_dof": 2052.0335080472537} |
| ('a', 'A', 48, 16, 2, 33, 1, 'lu', None, 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'lu', None, 'aij', False) | pc_interp | null |
| ('a', 'A', 48, 16, 2, 33, 1, 'lu', None, 'aij', False) | pc_levels | null |
| ('a', 'A', 48, 16, 2, 33, 1, 'lu', None, 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 177351100} |
| ('a', 'A', 48, 16, 2, 33, 1, 'lu', None, 'aij', False) | rss_checkpoints | {"mesh_fes": 33419264, "mfem_assembled": 213487616, "mfem_released": 217960448, "pc_setup": 1514020864, "petsc_copied": 394911744, "solve": 1514020864} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | krylov | {"bytes": 4148496, "bytes_per_dof": 48} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | mfem_sparse | {"bytes": 177351100, "bytes_per_dof": 2052.0335080472537} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 177351100} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | rss_checkpoints | {"mesh_fes": 33112064, "mfem_assembled": 213159936, "mfem_released": 217612288, "pc_setup": 265314304, "petsc_copied": 394584064, "solve": 265314304} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | krylov | {"bytes": 4148496, "bytes_per_dof": 48} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | mfem_sparse | {"bytes": 177351100, "bytes_per_dof": 2052.0335080472537} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 177351100} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | rss_checkpoints | {"mesh_fes": 33370112, "mfem_assembled": 213397504, "mfem_released": 217829376, "pc_setup": 403759104, "petsc_copied": 394817536, "solve": 403808256} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | krylov | {"bytes": 4148496, "bytes_per_dof": 48} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | mfem_sparse | {"bytes": 177351100, "bytes_per_dof": 2052.0335080472537} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 177351100} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | rss_checkpoints | {"mesh_fes": 33202176, "mfem_assembled": 213229568, "mfem_released": 217681920, "pc_setup": 997900288, "petsc_copied": 394653696, "solve": 997957632} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | krylov | {"bytes": 4148496, "bytes_per_dof": 48} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | mfem_sparse | {"bytes": 177351100, "bytes_per_dof": 2052.0335080472537} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 177351100} |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | rss_checkpoints | {"mesh_fes": 33329152, "mfem_assembled": 213389312, "mfem_released": 217853952, "pc_setup": 403406848, "petsc_copied": 394784768, "solve": 401293312} |

| case/config | matrix bytes/DOF (MatGetInfo) | matrix formula bytes/DOF | PC bytes/DOF (MatGetInfo; null if unavailable) | peak RSS bytes/DOF |
| --- | --- | --- | --- | --- |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'lu', None, 'aij', False) | 0 | 2052.031 | N/A | 17875.54 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | 0 | 2052.031 | 0 | 18405.91 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | 0 | 2052.031 | 0 | 19779.49 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | 0 | 2052.031 | 0 | 25282.861 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | 0 | 2052.031 | 0 | 19742.524 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | 0 | 2052.031 | 0 | 25283.192 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's05', 'aij', False) | 0 | 2052.031 | N/A | 40660.763 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | 0 | 2052.031 | N/A | 45672.436 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | 0 | 2052.031 | 0 | 18949.835 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | 0 | 2052.031 | 0 | 18933.437 |
| ('a', 'A', 48, 16, 2, 33, 1, 'lu', None, 'aij', False) | 0 | 2052.0335 | N/A | 17512.181 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | 0 | 2052.0335 | 0 | 18043.357 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | 0 | 2052.0335 | 0 | 19665.416 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | 0 | 2052.0335 | 0 | 26569.664 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | 0 | 2052.0335 | 0 | 19432.813 |

### Per-level operations

| case/config | coarse_solve_calls | coarse_solve_seconds | interp_calls | interp_restrict_calls | interp_restrict_seconds | interp_seconds | level | n_rows | nnz | residual_calls | residual_seconds | restrict_calls | restrict_seconds | smooth_calls | smooth_matmult_calls | smooth_seconds |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | 351 | 0.008337327 | N/A | N/A | N/A | N/A | 0 | 12 | 144 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | N/A | N/A | N/A | 702 | 0.002333982 | N/A | 1 | 90 | 5652 | 351 | 0.002703571 | N/A | N/A | 702 | N/A | 0.011347283 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | N/A | N/A | N/A | 702 | 0.022878649 | N/A | 2 | 1362 | 229860 | 351 | 0.11263671 | N/A | N/A | 702 | N/A | 0.37025275 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | N/A | N/A | N/A | 702 | 2.0358277 | N/A | 3 | 86427 | 14750431 | 351 | 10.038972 | N/A | N/A | 702 | N/A | 30.556737 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | 0 | 0 | N/A | N/A | N/A | N/A | 0 | 18 | 324 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 1 | 198 | 39204 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 2 | 1068 | 583776 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 3 | 8670 | 4873860 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 4 | 86427 | 14750431 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | 0 | 0 | N/A | N/A | N/A | N/A | 0 | 36 | 1296 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 1 | 102 | 10404 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 2 | 318 | 101124 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 3 | 990 | 979596 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 4 | 3840 | 7206552 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 5 | 20832 | 25704360 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 6 | 86427 | 14750431 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | 142 | 0.003847406 | N/A | N/A | N/A | N/A | 0 | 18 | 324 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 284 | 0.001676448 | N/A | 1 | 198 | 39204 | 142 | 0.008039177 | N/A | N/A | 284 | N/A | 0.04374045 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 284 | 0.038745486 | N/A | 2 | 1068 | 583776 | 142 | 0.2055217 | N/A | N/A | 284 | N/A | 1.0872978 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 284 | 0.34332474 | N/A | 3 | 8670 | 4873860 | 142 | 1.8003436 | N/A | N/A | 284 | N/A | 9.0373076 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 284 | 1.675231 | N/A | 4 | 86427 | 14750431 | 142 | 4.1504828 | N/A | N/A | 284 | N/A | 21.174806 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | 77 | 0.005267959 | N/A | N/A | N/A | N/A | 0 | 36 | 1296 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 154 | 0.000928558 | N/A | 1 | 102 | 10404 | 77 | 0.00545859 | N/A | N/A | 154 | N/A | 0.007570312 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 154 | 0.017531461 | N/A | 2 | 318 | 101124 | 77 | 0.006171257 | N/A | N/A | 154 | N/A | 0.063695329 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 154 | 0.07548124 | N/A | 3 | 990 | 979596 | 77 | 0.26013675 | N/A | N/A | 154 | N/A | 1.5116912 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 154 | 0.56445815 | N/A | 4 | 3840 | 7206552 | 77 | 2.2002252 | N/A | N/A | 154 | N/A | 11.504399 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 154 | 1.8960552 | N/A | 5 | 20832 | 25704360 | 77 | 7.9147471 | N/A | N/A | 154 | N/A | 41.09657 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 154 | 2.626725 | N/A | 6 | 86427 | 14750431 | 77 | 3.2271897 | N/A | N/A | 154 | N/A | 16.649734 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | 37 | 0.23621572 | N/A | N/A | N/A | N/A | 0 | 8330 | 710500 | 0 | 0 | N/A | N/A | 0 | 0 | 0 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | N/A | N/A | 37 | N/A | N/A | 0.001486392 | 1 | 12495 | 831285 | 37 | 0.046484782 | 37 | 0.001880844 | 74 | 185 | 0.24081481 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | N/A | N/A | 37 | N/A | N/A | 0.015264788 | 2 | 86427 | 14750431 | 37 | 0.97963832 | 37 | 0.016714925 | 74 | 185 | 4.9134485 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | 37 | 0.22444186 | N/A | N/A | N/A | N/A | 0 | 8330 | 710500 | 0 | 0 | N/A | N/A | 0 | 0 | 0 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | N/A | N/A | 37 | N/A | N/A | 0.001504237 | 1 | 12495 | 831285 | 37 | 0.045167743 | 37 | 0.001859644 | 74 | 185 | 0.23135885 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | N/A | N/A | 37 | N/A | N/A | 0.01486363 | 2 | 86427 | 14750431 | 37 | 0.94416054 | 37 | 0.0163213 | 74 | 185 | 4.7692513 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | 1001 | 0.022126743 | N/A | N/A | N/A | N/A | 0 | 12 | 144 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | N/A | N/A | N/A | 2002 | 0.006799498 | N/A | 1 | 90 | 5652 | 1001 | 0.00778258 | N/A | N/A | 2002 | N/A | 0.03187918 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | N/A | N/A | N/A | 2002 | 0.064459693 | N/A | 2 | 1362 | 229860 | 1001 | 0.34588355 | N/A | N/A | 2002 | N/A | 1.1373926 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | N/A | N/A | N/A | 2002 | 5.5731175 | N/A | 3 | 86427 | 14750449 | 1001 | 25.943488 | N/A | N/A | 2002 | N/A | 78.673329 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | 0 | 0 | N/A | N/A | N/A | N/A | 0 | 18 | 324 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 1 | 60 | 3600 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 2 | 246 | 60516 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 3 | 1092 | 622224 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 4 | 9630 | 6027660 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 5 | 86427 | 14750449 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | 0 | 0 | N/A | N/A | N/A | N/A | 0 | 24 | 576 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 1 | 78 | 6084 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 2 | 180 | 32400 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 3 | 498 | 248004 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 4 | 1494 | 2231604 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 5 | 5208 | 12833856 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 6 | 21612 | 26256456 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | N/A | N/A | N/A | 0 | 0 | N/A | 7 | 86427 | 14750449 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | 1001 | 0.027087139 | N/A | N/A | N/A | N/A | 0 | 18 | 324 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 2002 | 0.006757353 | N/A | 1 | 60 | 3600 | 1001 | 0.005000823 | N/A | N/A | 2002 | N/A | 0.034162539 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 2002 | 0.030300798 | N/A | 2 | 246 | 60516 | 1001 | 0.082388661 | N/A | N/A | 2002 | N/A | 0.47071616 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 2002 | 0.3911275 | N/A | 3 | 1092 | 622224 | 1001 | 1.6705687 | N/A | N/A | 2002 | N/A | 8.5818625 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 2002 | 3.1129133 | N/A | 4 | 9630 | 6027660 | 1001 | 16.894889 | N/A | N/A | 2002 | N/A | 85.588524 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | N/A | N/A | N/A | 2002 | 13.782227 | N/A | 5 | 86427 | 14750449 | 1001 | 31.989646 | N/A | N/A | 2002 | N/A | 163.75606 |

### pbj/sj and WU per iteration

The approximately 28-step budget is an estimate, not a gate. Scalar-diagonal sufficiency is determined only by the reported sj measurements.

| case/config | iterations | WU/iteration | 28-step estimate | fine calls | fine seconds | outer calls | outer seconds |
| --- | --- | --- | --- | --- | --- | --- | --- |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | 37 | 7.7439184 | FAIL | 259 | 6.7900015 | 37 | 0.9747799 |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | 37 | 8.2951034 | FAIL | 259 | 6.6091456 | 37 | 0.94066544 |

inference (no WU′ substituted): `solve_seconds′ = solve_seconds − fine_matmult_seconds + fine_matmult_calls·WU′`; `E_solve′ = solve_seconds′/(WU′·digits)`.

### B memory fits

inference: intercept c0 and slope c1 in bytes/DOF; compare 3–5 KB/DOF and 7.7 KB/DOF estimates. Extrapolations require K1/E8 Mac measurement.

| config | component | c0 bytes | c1 bytes/DOF | inference kz1 bytes | inference kz2 bytes |
| --- | --- | --- | --- | --- | --- |

### C coarse LU fill

| coarse_n | coarse_nnz | coarse_columns | coarse_factor_nnz | coarse_factor_bytes | coarse_factor_seconds |
| --- | --- | --- | --- | --- | --- |

### Runtime conditions

| case/config | conditions | child RSS observed MiB | error |
| --- | --- | --- | --- |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'lu', None, 'aij', False) | [{'time': 1796461457.147205, 'available_bytes': 9053171712, 'required_bytes': 4294967296.0, 'load_average': [4.3623046875, 5.8486328125, 4.72021484375]}] | 1473.9258 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'lu', None, 'aij', False) | [{'time': 1796461496.728103, 'available_bytes': 9344798720, 'required_bytes': 6149138022.4, 'load_average': [3.6865234375, 5.5029296875, 4.64501953125]}] | 1473.8438 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'lu', None, 'aij', False) | [{'time': 1796461537.2391253, 'available_bytes': 9796820992, 'required_bytes': 6148882432.0, 'load_average': [3.79052734375, 5.26318359375, 4.6044921875]}] | 1473.4688 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'lu', None, 'aij', False) | [{'time': 1796461577.1179614, 'available_bytes': 9603444736, 'required_bytes': 6148513792.0, 'load_average': [3.88037109375, 5.1162109375, 4.583984375]}] | 1475.9766 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | [{'time': 1796461620.7738507, 'available_bytes': 7325966336, 'required_bytes': 6151246643.2, 'load_average': [4.7099609375, 5.14111328125, 4.61328125]}] | 1516.9609 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | [{'time': 1796461720.6400223, 'available_bytes': 7436922880, 'required_bytes': 6203278950.4, 'load_average': [6.4658203125, 5.587890625, 4.828125]}] | 1517.6328 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | [{'time': 1796461810.6373582, 'available_bytes': 7795216384, 'required_bytes': 6203976908.8, 'load_average': [5.416015625, 5.53515625, 4.884765625]}] | 1517.5039 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg', None, 'aij', False) | [{'time': 1796461905.156879, 'available_bytes': 8078131200, 'required_bytes': 6203888435.2, 'load_average': [4.00341796875, 4.99462890625, 4.7529296875]}] | 1517.5234 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | [{'time': 1796462001.0820563, 'available_bytes': 9775362048, 'required_bytes': 6203785216.0, 'load_average': [3.36669921875, 4.5048828125, 4.599609375]}] | 1630.7891 | PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=3 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | [{'time': 1796462048.380735, 'available_bytes': 9831927808, 'required_bytes': 6346345676.8, 'load_average': [2.9755859375, 4.23681640625, 4.50244140625]}] | 1630.8984 | PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=3 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | [{'time': 1796462095.587224, 'available_bytes': 9600360448, 'required_bytes': 6346743808.0, 'load_average': [2.49755859375, 3.93603515625, 4.38720703125]}] | 1630.6133 | PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=3 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01', 'aij', False) | [{'time': 1796462141.9668138, 'available_bytes': 9139277824, 'required_bytes': 6346006528.0, 'load_average': [3.2744140625, 3.9208984375, 4.35888671875]}] | 1630.5195 | PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=3 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | [{'time': 1796462189.1017776, 'available_bytes': 8786771968, 'required_bytes': 6345652633.6, 'load_average': [5.830078125, 4.50732421875, 4.53662109375]}] | 2084.2031 | PETSc preconditioner setup failed; level=1 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=3 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=4 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=5 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | [{'time': 1796462284.3666115, 'available_bytes': 9759596544, 'required_bytes': 6917059379.2, 'load_average': [4.5595703125, 4.533203125, 4.548828125]}] | 2084.6367 | PETSc preconditioner setup failed; level=1 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=3 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=4 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=5 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | [{'time': 1796462381.6481557, 'available_bytes': 9397702656, 'required_bytes': 6917295308.799999, 'load_average': [4.62548828125, 4.5048828125, 4.53369140625]}] | 2084.5273 | PETSc preconditioner setup failed; level=1 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=3 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=4 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=5 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05', 'aij', False) | [{'time': 1796462483.922127, 'available_bytes': 9947463680, 'required_bytes': 6917113446.4, 'load_average': [4.50390625, 4.552734375, 4.55126953125]}] | 2084.2969 | PETSc preconditioner setup failed; level=1 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=3 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=4 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT; level=5 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | [{'time': 1796462590.7706678, 'available_bytes': 10253176832, 'required_bytes': 6916567859.2, 'load_average': [3.77783203125, 4.224609375, 4.4287109375]}] | 1627.875 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | [{'time': 1796462687.2171679, 'available_bytes': 9420369920, 'required_bytes': 6342511820.8, 'load_average': [6.18896484375, 4.712890625, 4.57177734375]}] | 1611.3203 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | [{'time': 1796462789.0371318, 'available_bytes': 9525878784, 'required_bytes': 6320629350.4, 'load_average': [15.21923828125, 8.19775390625, 5.837890625]}] | 1630.4297 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | [{'time': 1796462914.3220587, 'available_bytes': 10185854976, 'required_bytes': 6345451110.4, 'load_average': [15.0439453125, 10.521484375, 6.99951171875]}] | 1628.1602 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | [{'time': 1796463040.02275, 'available_bytes': 9172774912, 'required_bytes': 6342742835.2, 'load_average': [20.09033203125, 13.70703125, 8.5947265625]}] | 2084.2148 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | [{'time': 1796463273.2365174, 'available_bytes': 8470806528, 'required_bytes': 6916848025.6, 'load_average': [18.9443359375, 16.59130859375, 10.90478515625]}] | 2084.8047 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | [{'time': 1796463470.6024094, 'available_bytes': 9107300352, 'required_bytes': 6917147852.799999, 'load_average': [14.671875, 16.20703125, 11.8798828125]}] | 2084.9922 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | [{'time': 1796463640.945528, 'available_bytes': 8738656256, 'required_bytes': 6917791744.0, 'load_average': [12.96044921875, 14.70068359375, 12.021484375]}] | 2084.9648 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's05', 'aij', False) | [{'time': 1796463835.6575794, 'available_bytes': 7676723200, 'required_bytes': 6917983436.799999, 'load_average': [15.4541015625, 14.76611328125, 12.529296875]}] | 3354.3516 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's05', 'aij', False) | [{'time': 1796464281.4206784, 'available_bytes': 9092788224, 'required_bytes': 8515069542.4, 'load_average': [18.880859375, 17.6025390625, 14.6669921875]}] | 3351.5039 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's05', 'aij', False) | [{'time': 1796464757.5067208, 'available_bytes': 9586262016, 'required_bytes': 8511658393.6, 'load_average': [15.4384765625, 19.7744140625, 17.3720703125]}] | 3351.793 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's05', 'aij', False) | [{'time': 1796465192.1605067, 'available_bytes': 8672264192, 'required_bytes': 8511992627.2, 'load_average': [22.59033203125, 24.48779296875, 20.3671875]}] | 3356.2539 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | [{'time': 1796465609.4014273, 'available_bytes': 8208703488, 'required_bytes': 8517330534.4, 'load_average': [26.61767578125, 26.296875, 22.77587890625]}, {'time': 1796465669.4019537, 'available_bytes': 8515346432, 'required_bytes': 8517330534.4, 'load_average': [15.2333984375, 22.96435546875, 21.84130859375]}, {'time': 1796465729.4026482, 'available_bytes': 8590802944, 'required_bytes': 8517330534.4, 'load_average': [12.359375, 20.77392578125, 21.15869140625]}] | 3775.5273 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | [{'time': 1796466090.2627757, 'available_bytes': 7920472064, 'required_bytes': 9044711833.599998, 'load_average': [5.74560546875, 12.43896484375, 17.556640625]}, {'time': 1796466150.2633233, 'available_bytes': 8297824256, 'required_bytes': 9044711833.599998, 'load_average': [3.7578125, 10.65576171875, 16.62158203125]}, {'time': 1796466210.2638698, 'available_bytes': 8322957312, 'required_bytes': 9044711833.599998, 'load_average': [3.47216796875, 9.30859375, 15.7822265625]}, {'time': 1796466270.264513, 'available_bytes': 8446439424, 'required_bytes': 9044711833.599998, 'load_average': [3.20849609375, 8.19677734375, 14.994140625]}, {'time': 1796466330.265128, 'available_bytes': 8733052928, 'required_bytes': 9044711833.599998, 'load_average': [3.4130859375, 7.34033203125, 14.2724609375]}, {'time': 1796466390.2656035, 'available_bytes': 9276891136, 'required_bytes': 9044711833.599998, 'load_average': [3.3408203125, 6.630859375, 13.5947265625]}] | 3765.4492 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | [{'time': 1796466757.0676646, 'available_bytes': 9571631104, 'required_bytes': 9031219609.599998, 'load_average': [3.3759765625, 5.98583984375, 11.267578125]}] | 3765.6289 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'boomeramg', 's08', 'aij', False) | [{'time': 1796467143.1311088, 'available_bytes': 10005897216, 'required_bytes': 9031765196.8, 'load_average': [6.0517578125, 8.59765625, 10.6513671875]}] | 3779.4492 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | [{'time': 1796467494.457378, 'available_bytes': 9428688896, 'required_bytes': 9050084147.2, 'load_average': [3.2529296875, 5.05859375, 8.40478515625]}] | 1562.2539 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | [{'time': 1796467538.6347234, 'available_bytes': 10445389824, 'required_bytes': 6259744768.0, 'load_average': [3.99951171875, 4.990234375, 8.22119140625]}] | 1562.3594 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | [{'time': 1796467583.1037736, 'available_bytes': 10228109312, 'required_bytes': 6260447641.6, 'load_average': [3.00390625, 4.5859375, 7.93017578125]}] | 1562.4297 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'pbj', 'aij', False) | [{'time': 1796467625.4546824, 'available_bytes': 10274942976, 'required_bytes': 6260300185.6, 'load_average': [2.31201171875, 4.2119140625, 7.662109375]}] | 1562.4453 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | [{'time': 1796467668.919214, 'available_bytes': 9991389184, 'required_bytes': 6260368998.4, 'load_average': [2.4697265625, 3.98046875, 7.41845703125]}] | 1561.0664 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | [{'time': 1796467712.5379298, 'available_bytes': 9824161792, 'required_bytes': 6258599526.4, 'load_average': [2.38330078125, 3.748046875, 7.17529296875]}] | 1558.4023 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | [{'time': 1796467757.5958881, 'available_bytes': 9772257280, 'required_bytes': 6255611084.8, 'load_average': [6.146484375, 4.5224609375, 7.27392578125]}] | 1561.4258 |  |
| ('a', 'A', 48, 16, 2, 3.3, 1, 'pmg_colagg', 'sj', 'aij', False) | [{'time': 1796467804.0944345, 'available_bytes': 8534515712, 'required_bytes': 6258948505.6, 'load_average': [7.62451171875, 5.125, 7.3466796875]}] | 1561.4805 |  |
| ('a', 'A', 48, 16, 2, 33, 1, 'lu', None, 'aij', False) | [{'time': 1796467848.250952, 'available_bytes': 9150717952, 'required_bytes': 6259041894.4, 'load_average': [5.21533203125, 4.81494140625, 7.13427734375]}] | 1443.8828 |  |
| ('a', 'A', 48, 16, 2, 33, 1, 'lu', None, 'aij', False) | [{'time': 1796467881.4081612, 'available_bytes': 9482448896, 'required_bytes': 6111384371.2, 'load_average': [4.87451171875, 4.78173828125, 7.048828125]}] | 1443.7109 |  |
| ('a', 'A', 48, 16, 2, 33, 1, 'lu', None, 'aij', False) | [{'time': 1796467914.0576336, 'available_bytes': 9606926336, 'required_bytes': 6111197593.6, 'load_average': [3.7177734375, 4.5166015625, 6.8759765625]}] | 1443.418 |  |
| ('a', 'A', 48, 16, 2, 33, 1, 'lu', None, 'aij', False) | [{'time': 1796467948.1214583, 'available_bytes': 9090465792, 'required_bytes': 6110981324.8, 'load_average': [4.01953125, 4.50537109375, 6.78369140625]}] | 1446.1914 |  |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | [{'time': 1796467984.2694776, 'available_bytes': 8488779776, 'required_bytes': 6113596211.2, 'load_average': [4.33447265625, 4.52880859375, 6.70556640625]}] | 1487.8242 | reference invalid: LU failed R1; R1=0.000074 |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | [] | N/A | Recovered after network interruption: raw JSON and logged exit preserved; wrapper-only load/MemAvailable and sampled RSS were not checkpointed. |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | [] | N/A | Recovered after network interruption: raw JSON and logged exit preserved; wrapper-only load/MemAvailable and sampled RSS were not checkpointed. |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg', None, 'aij', False) | [] | N/A | Recovered after network interruption: raw JSON and logged exit preserved; wrapper-only load/MemAvailable and sampled RSS were not checkpointed. |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | [] | N/A | Recovered after network interruption: raw JSON and logged exit preserved; wrapper-only load/MemAvailable and sampled RSS were not checkpointed. |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | [] | N/A | Recovered after network interruption: raw JSON and logged exit preserved; wrapper-only load/MemAvailable and sampled RSS were not checkpointed. |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | [] | N/A | Recovered after network interruption: raw JSON and logged exit preserved; wrapper-only load/MemAvailable and sampled RSS were not checkpointed. |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01', 'aij', False) | [] | N/A | Recovered after network interruption: raw JSON and logged exit preserved; wrapper-only load/MemAvailable and sampled RSS were not checkpointed. |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | [] | N/A | Recovered after network interruption: raw JSON and logged exit preserved; wrapper-only load/MemAvailable and sampled RSS were not checkpointed. |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | [] | N/A | Recovered after network interruption: raw JSON and logged exit preserved; wrapper-only load/MemAvailable and sampled RSS were not checkpointed. |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | [] | N/A | Recovered after network interruption: raw JSON and logged exit preserved; wrapper-only load/MemAvailable and sampled RSS were not checkpointed. |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05', 'aij', False) | [] | N/A | Recovered after network interruption: raw JSON and logged exit preserved; wrapper-only load/MemAvailable and sampled RSS were not checkpointed. |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | [] | N/A | Recovered after network interruption: raw JSON and logged exit preserved; wrapper-only load/MemAvailable and sampled RSS were not checkpointed. |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | [] | N/A | Recovered after network interruption: raw JSON and logged exit preserved; wrapper-only load/MemAvailable and sampled RSS were not checkpointed. |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | [] | N/A | Recovered after network interruption: raw JSON and logged exit preserved; wrapper-only load/MemAvailable and sampled RSS were not checkpointed. |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't01l1', 'aij', False)（实测，根因待确认） | [] | N/A | Recovered after network interruption: raw JSON and logged exit preserved; wrapper-only load/MemAvailable and sampled RSS were not checkpointed. |
| ('a', 'A', 48, 16, 2, 33, 1, 'gamg_tuned', 't05l1', 'aij', False)（实测，根因待确认） | [{'time': 1796483288.605831, 'available_bytes': 9900118016, 'required_bytes': 6322246451.2, 'load_average': [2.87890625, 2.3671875, 2.69873046875]}] | N/A | 600-second/4096-MiB run limit exceeded: elapsed=600.02 s, observed_peak_rss=954.45 MiB; report M3-LS |

<!-- LS-B2 CURRENT MEASUREMENTS END -->

## Reproduction

Use a Release build with MFEM configured for PETSc, and PETSc configured with hypre,
double precision, and logging. Set dependency locations through the environment.
On a shared build host, retain the build-slot wrappers at the front of PATH.

```sh
cmake -S . -B build-ls-b2 -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCHIPCAE_BUILD_TESTS=ON -DCHIPCAE_ENABLE_JSONCONS=ON \
  -DCHIPCAE_ENABLE_MFEM=ON -DCHIPCAE_ENABLE_MPI=ON \
  -DCHIPCAE_ENABLE_HDF5=ON -DMFEM_DIR="$MFEM_DIR" \
  -DCMAKE_PREFIX_PATH="$CMAKE_PREFIX_PATH" \
  -DCHIPCAE_REGION_UNION_MAIN_EXECUTABLE="$CHIPCAE_REGION_UNION_MAIN_EXECUTABLE" \
  -DCHIPCAE_REGION_UNION_COMPARISON_BASE="$CHIPCAE_REGION_UNION_COMPARISON_BASE"
cmake --build build-ls-b2 -j2 --target chipcae_ls_b2_q2
ctest --test-dir build-ls-b2 -R '^solve_ls_b2_' --output-on-failure
python3 solvers/fem/tests/ls_b2/run_ls_b2.py --test-runner
python3 solvers/fem/tests/ls_b2/diag_gamg.py --test-analysis
```

The test-first commit is `803197f28d72835a154dde71f6d63135450c9634`, based on
`fda5947de1359b0d5f4d30bf921691af5c86eaca`. Its Release build succeeded, and all
four functional acceptance tests failed against the stderr-only exit-1 stub.
The runner continued all eight missing-result children. That evidence remains in
history. The resume adds the fifth diagnostic registration directly on top of
the implementation; it does not rewrite history or restore a stub. The revised
small schedule replaces t01 with t01l1 as explicitly required by the brief.

Selftests use seed 20261127 and 100 random Q1 inputs against MFEM's independent
`PRefinementTransferOperator`, plus a trilinear reproduction check. The RBM check
uses uneliminated stiffness and all six rigid modes. Its 4×2, two-layer mapping
oracle checks every node against literal arrays `lo=[0,0,0,1,1]` and
`hi=[0,0,1,1,1]`. The thermal-load check independently integrates the RHS and
compares each component with the stiffness action on the analytical nodal field.
Transfer/reproduction thresholds are 1e-14; RBM/RHS thresholds are 1e-12.

## Implemented driver

The translation unit owns serial structured MFEM meshes, coordinate-derived Q1/Q2
DOF maps, order-7 stiffness/thermal-load assembly, six DIAG_ONE constraints with
analytical values, checked CSR copies, and optional BAIJ conversion. MFEM form and
matrix storage is released after the PETSc copy. Product helpers and interfaces
are unchanged.

The solver paths implement reference ND LU without shift and up to three
Richardson refinements, default GAMG, tuned GAMG t01/t05, the measurement variants
t01l1/t05l1 (实测，根因待确认), BoomerAMG s05/s08, and
three-level p-MG Q2→Q1→column/layer aggregates with pbj/sj smoothers. Iterative
solves use CG, an unpreconditioned norm, zero initial guess, rtol=1e-12, atol=0,
and a total budget of 1000. Every completed solve is checked with an explicit
`b-Ax`; positive recursive convergence alone cannot pass. Residual-guard restarts
retain x and the remaining budget; a solve returning zero iterations ends the
guard without introducing a stagnation-based restart limit.
External PETSc solver options are cleared; only `-log_view` is retained.

The l1 measurement variants use exactly the prescribed threshold, no aggressive
coarsening, three Chebyshev steps, `jacobi rowl1`, the default row-l1 scale 1.0,
and `pc_gamg_use_sa_esteig false`. They retain the original interpolation and
coarse operators. They are measurement variants and do not repair zero columns.
`d2j/d2s/d3a/d3m` require `--diag-gamg`; the benchmark runner rejects them in its
run schedules before launching a child.

Real Galerkin products are formed before p-MG wrapping. Forwarding operator and
transfer shells, smoother/coarse callbacks, and a forwarding residual callback
record solve operations. Transfer addition forwards PETSc's aliasing semantics.
GAMG level statistics use differences of PETSc `pc_mg_log` events in the `MG Apply`
stage; combined restriction/interpolation remains combined. Diagnostic runs
explicitly recompute residuals at every iteration and expose KSP configuration.

A/C R1 uses the analytical polynomial; A's iterative R2 uses a separately factored
same-matrix LU and top-face plane-detrended PV. Verification and WU calibration
are outside setup/solve timers. WU is the median of 20 real-matrix multiplies
after three warmups. Phase counters exclude these operations. Current PETSc
memory usage is sampled at all six stages, and platform-specific `getrusage`
peak RSS includes auxiliary reference LU.

## 实测: historical acceptance and stop evidence (before the revision)

Measured on the shared Linux box with Release, serial MFEM, PETSc 3.26.1 with
hypre, and `OMP_NUM_THREADS=1`. Shared-host timing is observational, not a
three-repeat research median. Values below are from the original acceptance round.

Release build passed without compiler diagnostics. Final CTest: **3 passed,
1 failed** (`solve_ls_b2_small`), exit 8, 23.83 seconds. All eight small
children wrote valid records; six returned 0 and two returned 6.
Runner selfchecks: **10 passed**. clang-format 23.1.5 and whitespace checks pass.

| selftest | 实测 | threshold |
| --- | --- | --- |
| transfer, 100 random columns | max abs 1.77636e-15 | ≤1e-14 |
| trilinear reproduction | relative 1.55079e-16 | ≤1e-14 |
| six rigid modes | relative action 5.94955e-16 | ≤1e-12 |
| aggregate trial modes | max abs 2.22045e-16 | ≤1e-14 |
| layer mapping | all 75 Q1 nodes match | exact integers |
| thermal RHS x/y/z | 2.15181e-14 / 7.80204e-15 / 5.14926e-14 | ≤1e-12 each |

| small case/config | exit | iterations | restarts | true residual | R1 | R2 | PV difference |
| --- | --- | --- | --- | --- | --- | --- | --- |
| A lu | 0 | 1 | 0 | 1.04011207e-13 | 2.877717e-11 | null | null |
| A gamg | 0 | 149 | 0 | 7.58672628e-13 | 2.22971893e-11 | 6.75351505e-12 | 1.50151356e-11 |
| A gamg_tuned t01 | 6 | 0 | 0 | null | null | null | null |
| A boomeramg s08 | 0 | 53 | 0 | 2.66690671e-13 | 2.5594741e-11 | 3.89437535e-12 | 9.88319275e-12 |
| A pmg_colagg pbj | 0 | 36 | 0 | 9.89804048e-13 | 2.49204066e-11 | 4.46904193e-12 | 1.26521268e-11 |
| A pmg_colagg sj | 0 | 37 | 0 | 5.48903234e-13 | 2.33648328e-11 | 6.02627165e-12 | 1.45391906e-11 |
| A pmg_colagg pbj diagnostic | 0 | 36 | 0 | 9.89804048e-13 | 2.49204066e-11 | 4.46904193e-12 | 1.26521268e-11 |
| B pmg_colagg pbj | 6 | 1000 | 0 | 1.97572995e-07 | null | null | null |

All A small cases have 6,075 DOF; B has 5,859 DOF. A is 12×4, AR 3.3,
E ratio 1; B is 4×3, kz1, AR 167, alternating E ratio 47.

| case/config | n_dof | nnz | omega_inf | digits | setup s | solve s | WU s | WU/digit | setup WU | peak RSS MiB | operator complexity | energy error | HS estimate |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| A lu | 6075 | 950677 | 3.69056528e-16 | 12.9829199 | 0.304800464 | 0.007605248 | 0.0016045955 | null | 189.954704 | 79.8203125 | null | 3.97717226e-12 | null |
| A gamg | 6075 | 950677 | 1.33486008e-15 | 12.1199456 | 0.110927524 | 0.650433894 | 0.000854887 | 62.7760205 | 129.756943 | 89.0546875 | 1.00719487 | 3.23851159e-12 | 0 |
| A gamg_tuned t01 | 6075 | 950677 | null | 0 | 0.25773887 | 1.7131e-05 | 0.001384137 | null | 186.209075 | 90.1953125 | 1.19407222 | 0 | null |
| A boomeramg s08 | 6075 | 950677 | 5.26722874e-16 | 12.5739922 | 0.250641557 | 2.32245242 | 0.001391405 | 132.745583 | 180.135587 | 207.851562 | null | 3.4065407e-12 | 0 |
| A pmg_colagg pbj | 6075 | 950677 | 1.43163414e-15 | 12.0044508 | 0.034847514 | 0.206980175 | 0.000702006 | 24.5609766 | 49.6399091 | 86.9492188 | 1.10979228 | 3.51659345e-12 | 0 |
| A pmg_colagg sj | 6075 | 950677 | 9.3238593e-16 | 12.2605042 | 0.036501434 | 0.367679661 | 0.00136472 | 21.9744351 | 26.7464637 | 86.2539062 | 1.10979228 | 3.15915142e-12 | 0 |
| A pmg_colagg pbj diagnostic | 6075 | 950677 | 1.43163414e-15 | 12.0044508 | null | null | null | null | null | 86.578125 | 1.10979228 | 3.51659345e-12 | 0 |
| B pmg_colagg pbj | 5859 | 898413 | 2.57252674e-10 | 6.70427242 | 0.027273194 | 3.33728652 | 0.0004016185 | null | 67.9082114 | 61.2070312 | 1.11995597 | 6.99973242e-06 | 1.31030329e-06 |

The A p-MG diagnostic measured minimum 9.89804048e-13, final-20 range [9.89804048e-13, 1.08464553e-06], theoretical estimate 1.43256242e-14, κ∞ estimate 4.98100665e+10, and κ-type bound 5.53215678e-06.

| A p-MG variant | iterations | WU/step | fine smoothing calls | coarse solves | coarse nnz | factor nnz | gate c |
| --- | --- | --- | --- | --- | --- | --- | --- |
| pbj | 36 | 8.19002873 | 72 | 36 | 48100 | 101500 | false |
| sj | 37 | 7.28155822 | 74 | 37 | 48100 | 101500 | false |

These one-shot small cases do not supply A robustness gates a②/a③.
Full three-gate success is 未测; the small test checks correctness, not the research gates.

Recorded MemAvailable at child launch ranged from 6177.52734 to 6484.53516 MiB.
Recorded load averages (1/5/15 minutes) ranged componentwise from [6.05615234375, 16.3779296875, 17.2998046875] to [6.3984375, 17.150390625, 17.5634765625].


The tuned-GAMG failure is already present immediately after `KSPSetUp` using
real AIJ matrices, before calling the wrapper installation routine:

```text
GAMG setup before wrapping: SUBPC_ERROR
PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT
```

The failing smoother is PBJacobi with block size 6 on a 588×588 GAMG coarse
operator (178,272 scalar nonzeros). The prescribed threshold is 0.01, aggressive
coarsening is 0, and smoothing is three-step Chebyshev. The outer KSP returns
`KSP_DIVERGED_PC_FAILED` (-11), zero iterations, and a nonfinite result; numerical
fields that cannot be represented are JSON null. This is evidence of failure in
the required dependency/configuration, not a claim that its underlying library
cause has been fully diagnosed. No shift, different block size, coarsening
parameter, smoother, or near-nullspace replacement was tried to bypass it.
Resolving the required configuration needs an architect/dependency decision.

The t01 small record is the historical 2026-11-27 13:29 measurement, SHA-256
`eb5b2725ea3db433b83f7b682ba50e0a70dbfc8217ae9c058a523d1097efdd77`.
Its exact error is
`PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT`;
exit 6, `converged:false`, reason −11, iterations 0, peak RSS 90.1953125 MiB.
It remains a red row in the small results above. The full A t01 row is 未测
until the prescribed full A round runs; historical small data does not replace it.

The small B 4×3 kz1 p-MG pbj solve also exhausts the 1000-step budget. A separate
diagnostic on this same prescribed geometry found:

| metric | 实测 |
| --- | ---: |
| final true relative residual | 1.9757299533e-7 |
| minimum true relative residual over all iterates | 1.0116500410e-7 |
| final-20 minimum | 1.0339360717e-7 |
| final-20 maximum | 4.3987302743e-7 |
| roundoff-scale floor_theory | 1.7431502903e-14 |
| final omega_inf | 2.5725267404e-10 |

### 地板高于受保护门

The B diagnostic's observed minimum exceeds 1e-12. This is a measured minimum
within a finite iteration budget; it does not establish an irreducible numerical
floor, especially because its theoretical estimate is much smaller. Its κ-type
bound is null as required for B. 待首席整理选项、Zhiwei 裁定。The protected residual
criterion remains 1e-12, and the run is FAIL.

The p-MG setup warmup initially overwrote the shared smoother's nonzero-initial-
guess flag, causing post-smoothing to discard coarse corrections. The flag is
now saved/restored. Preliminary 539/534-step A pbj/sj values from before that fix
are superseded and are not used as final measurements.

## Historical decisions, deviations, and limitations (2026-11-27)

- Aggregation follows `(column_id, layer_lo)`, so a B kz1 column has its two-node
  aggregate at the bottom, followed by singleton aggregates. The contradictory
  sentence assigning the two-node aggregate to the top is not used.
- RHS component scaling uses `max(||f_c||inf, ||(Ku)_c||inf)`; an exactly zero
  scale falls back to the maximum whole-load component scale. This synthetic
  selftest has nonzero component scales and needs no tolerance change.
- The energy error is normalized by `sqrt(u_ex^T A u_ex)`, following the brief's
  comparison-definition section. The coefficient-based HS estimate reports
  the d=4 objective decrease for the delayed iterate k−4 in the final CG segment,
  using the same normalization; it is not an estimate at the returned iterate.
  Objective subtraction can lose its final digits and report zero.
- Raw `MatGetInfo.memory` is zero for these installed AIJ matrices and factors.
  It is preserved. The separate AIJ formula uses scalar nnz; the BAIJ formula
  divides reported scalar nnz by 9 before counting 3×3 blocks. The discrepancy
  exceeds 10%; zero API bytes cannot establish meaningful PC/factor storage.
  The existing runner's raw-byte slopes must not be interpreted as physical
  zero storage; a useful PC-memory fit remains unresolved.
- Six checkpoint names are `mesh_fes`, `mfem_assembled`, `petsc_copied`,
  `mfem_released`, `pc_setup`, and `solve`. Their bytes are PETSc current usage,
  separate from process peak RSS. Byte components use `{bytes, bytes_per_dof}`;
  `petsc_fine` also has `formula_bytes`.
- Work stopped on the required small acceptance failure. Full A/B/C, AIJ/BAIJ
  research comparison, three-repeat timing medians, robustness ratios, memory
  slopes, coarse-fill fits, and the full instrumented benchmark audit are 未测.
  The revised runner also executes malformed-driver checks when a numerical
  small result fails, so those independent checks remain observable.
- Existing solve regressions were not run: memory was below 4 GiB at initial
  inspection, followed by the prescribed acceptance stop. No full CTest suite
  was run. No numerical result from the unrun research schedules is claimed.

## Research schedules after blocker resolution

These commands are reproducible entry points, **not completed measurements**:

```sh
python3 solvers/fem/tests/ls_b2/run_ls_b2.py \
  build-ls-b2/solvers/fem/chipcae_ls_b2_q2 --out build-ls-b2/ls_b2 --group-a
python3 solvers/fem/tests/ls_b2/run_ls_b2.py \
  build-ls-b2/solvers/fem/chipcae_ls_b2_q2 --out build-ls-b2/ls_b2 --group-b
python3 solvers/fem/tests/ls_b2/run_ls_b2.py \
  build-ls-b2/solvers/fem/chipcae_ls_b2_q2 --out build-ls-b2/ls_b2 --group-c
```

A schedules 160 timed/diagnostic children plus the prescribed BAIJ solve. B uses
four sizes, with mandatory GAMG and p-MG pbj and the specified A-based selection
rule; it adds one BAIJ run per size plus the six separate B reference/correctness runs. C schedules three p-MG pbj runs. Fresh serial
children retain raw JSON/stdout/stderr, resource conditions, and exits under
`raw/`; `results.jsonl` and `table.md` retain all runs and aggregate reports.
Memory waiting checks available memory every 60 seconds for up to 30 minutes.
The monitor stops a round on a 600-second or 4096-MiB child limit.

Exits 0/5/6 with valid records are retained; exit 5 from a gate run fails the round. Record-only runs are retained without failing correctness acceptance. Undefined exits or
missing JSON are missing results and fail the round. Exits 2/3/4 stop the round,
except BAIJ exit 2 explicitly identified by the driver as `PETSC_ERR_SUP`, labelled `实测：PETSc 不支持`. Other exit-2 failures are fatal. Small acceptance requires all eight gate/diagnostic children to return 0 and pass all specified schema/numerical assertions; the other three children must really run and pass record-integrity checks.

The fifth CTest runs the two diagnostic variants and the prior zero-column
identities. Run the full E1–E4 diagnosis separately (it includes E2J/E2S/E3A/E3M
and both l1 measurement variants):

```sh
python3 solvers/fem/tests/ls_b2/diag_gamg.py \
  build-ls-b2/solvers/fem/chipcae_ls_b2_q2 --out build-ls-b2/ls_b2_diag --check
python3 solvers/fem/tests/ls_b2/diag_gamg.py \
  build-ls-b2/solvers/fem/chipcae_ls_b2_q2 --out build-ls-b2/ls_b2_diag_full
```

Diagnostics wait for load average ≤6 and MemAvailable ≥2 GiB. A child exceeding
1024 MiB or 600 seconds stops the diagnostic round. `--diag-gamg` adds only
exports: P0/P/A binary viewers, each real level Pmat, geometry/DOFs, and PETSc
info (PETSc appends `.0` to `info.log`). It does not change solver options;
timings and per-level solve counters are null. The analyzer uses only the Python
standard library and retains raw matrices and JSON. Its small-direction weights
are normalized squared interpolation provenance, with singleton/pinned classes
allowed to overlap. Local B_a rank uses Jacobi eigenvalues of its Gram matrix
and a disclosed 1e-14 relative eigenvalue cutoff; this diagnostic cutoff does
not set an acceptance gate.

Viewer syntax adjustment: P0/P use `binary:<file>::append`, after truncating the
two files once at startup. PETSc 3.26.1 creates and destroys a fresh viewer for
each `MatViewFromOptions`; its default write mode would overwrite prior levels.
Explicit append realizes the brief's required sequence of exported matrices and
changes no solver parameter. The analyzer rejects incomplete level sequences.

PC setup failure with zero iterates has no measured floor: floor fields remain
null, and the runner retains that negative result. Other floor diagnostics still
require finite positive minima. Repeated nullable timing metrics stay null.
Nonfinite solutions also have null energy error; the revised driver prevents
`max(0, NaN)` from turning unavailable data into a reported zero.
The aggregate three-gate result stays N/A when a required robustness sweep is
unavailable; passing the available subset cannot produce an overall PASS.

## 推断 / inference

No research extrapolation is available after this stop. There is no complete
A sweep from which to decide three-gate success, no B slope, and no C coarse-fill
fit. The 3–5 KB/DOF and 7.7 KB/DOF comparisons and approximately 28-step budget
remain prior estimates, not measurements from this work. Scalar-Jacobi product
sufficiency cannot be decided from the small A runs alone.

Future B predictions at 1,163,709 and 2,289,879 DOF and C predictions at 3,185
columns must be labelled inference, subject to K1/E8 Mac measurement. The two
coarse-fill models are `a·N_c^p` and `a·N_c·log2(N_c)`.
For a future measured matrix-free WU′, the recorded-operation recalculation is
`solve_seconds′ = solve_seconds − fine_matmult_seconds + fine_matmult_calls·WU′`
and `E_solve′ = solve_seconds′/(WU′·digits)`. No WU′ is substituted here.

<!-- revised-small:begin -->
## Historical 实测: revised small acceptance (2026-11-27)

Release, PETSc 3.26.1, OMP_NUM_THREADS=1. Eight fresh children; exits `[0,0,0,0,0,0,0,6]`. All records pass schema checks. All seven A children pass the protected residual and correctness checks. The unchanged B pbj child exhausts 1000 iterations (reason −3). Small remains **FAIL**; no assertion or budget changed. The t01l1 result is a measurement variant: **实测，根因待确认**; it does not repair zero columns.

The first attempt timed out at 300 seconds while waiting for memory after four successful children. The retry completed in 104.70 seconds, including waiting. These are one-shot observations on a shared host, not three-repeat medians. All 33 malformed CLI cases passed.

| case/config | exit | n_dof | nnz | iterations | restarts | true_rel_residual | omega_inf | digits | setup_seconds | solve_seconds | wu_seconds | wu_per_digit | setup_wu | peak_rss_mib | operator_complexity | energy_err_exact | energy_err_hs_estimate | r1_max_rel_err | r2_max_rel_diff | r2_pv_rel_diff |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| A lu  | 0 | 6075 | 950677 | 1 | 0 | 1.0401121e-13 | 3.6905653e-16 | 12.98292 | 0.4119052 | 0.008318703 | 0.0016115335 | N/A | 255.59829 | 78.894531 | N/A | 3.9771723e-12 | N/A | 2.877717e-11 | N/A | N/A |
| A gamg  | 0 | 6075 | 950677 | 149 | 0 | 7.5867263e-13 | 1.3348601e-15 | 12.119946 | 0.1968215 | 0.76962699 | 0.0005711875 | 111.17341 | 344.58299 | 88.292969 | 1.0071949 | 3.2385116e-12 | 0 | 2.2297189e-11 | 6.753515e-12 | 1.5015136e-11 |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | 0 | 6075 | 950677 | 80 | 0 | 8.7474145e-13 | 1.0943085e-15 | 12.05812 | 0.38574278 | 0.75416421 | 0.000688297 | 90.867887 | 560.43072 | 88.800781 | 1.1940722 | 3.4636387e-12 | 0 | 2.3688122e-11 | 5.4091832e-12 | 1.3443792e-11 |
| A boomeramg s08 | 0 | 6075 | 950677 | 53 | 0 | 2.6669067e-13 | 5.2672287e-16 | 12.573992 | 0.25739595 | 2.2119591 | 0.001655601 | 106.25472 | 155.46979 | 206.89844 | N/A | 3.4065407e-12 | 0 | 2.5594741e-11 | 3.8943754e-12 | 9.8831927e-12 |
| A pmg_colagg pbj | 0 | 6075 | 950677 | 36 | 0 | 9.8980405e-13 | 1.4316341e-15 | 12.004451 | 0.031499974 | 0.20577236 | 0.000607499 | 28.216242 | 51.851894 | 85.667969 | 1.1097923 | 3.5165935e-12 | 0 | 2.4920407e-11 | 4.4690419e-12 | 1.2652127e-11 |
| A pmg_colagg sj | 0 | 6075 | 950677 | 37 | 0 | 5.4890323e-13 | 9.3238593e-16 | 12.260504 | 0.029241074 | 0.21322676 | 0.000757442 | 22.96064 | 38.605034 | 85.5625 | 1.1097923 | 3.1591514e-12 | 0 | 2.3364833e-11 | 6.0262717e-12 | 1.4539191e-11 |
| A pmg_colagg pbj floor diagnostic | 0 | 6075 | 950677 | 36 | 0 | 9.8980405e-13 | 1.4316341e-15 | 12.004451 | N/A | N/A | N/A | N/A | N/A | 86.089844 | 1.1097923 | 3.5165935e-12 | 0 | 2.4920407e-11 | 4.4690419e-12 | 1.2652127e-11 |
| B pmg_colagg pbj | 6 | 5859 | 898413 | 1000 | 0 | 1.97573e-07 | 2.5725267e-10 | 6.7042724 | 0.040431965 | 7.3734615 | 0.000480049 | N/A | 84.224662 | 60.449219 | 1.119956 | 6.9997324e-06 | 1.3103033e-06 | N/A | N/A | N/A |

The t01l1 hierarchy is 6075/588/78/12 (fine to coarse), with operator complexity 1.1940722243201425, bitwise equal to historical t01. The original t01 negative row remains in the historical table, with its exact error and SHA-256. Full A t01 remains 未测.

### 实测: revised floor and operation counts

| case/config | floor_measured_min | floor_last20_min | floor_last20_max | x_iterate_max_norm_inf | floor_theory | floor_kappa_bound | kappa_inf_est |
| --- | --- | --- | --- | --- | --- | --- | --- |
| A pmg_colagg pbj floor diagnostic | 9.8980405e-13 | 9.8980405e-13 | 1.0846455e-06 | 0.0027510585 | 1.4325624e-14 | 5.5321568e-06 | 4.9810066e+10 |

| case/config | coarse_solve_calls | coarse_solve_seconds | interp_calls | interp_restrict_calls | interp_restrict_seconds | interp_seconds | level | n_rows | nnz | residual_calls | residual_seconds | restrict_calls | restrict_seconds | smooth_calls | smooth_matmult_calls | smooth_seconds |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| A gamg  | 149 | 0.001741387 | N/A | N/A | N/A | N/A | 0 | 12 | 144 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| A gamg  | N/A | N/A | N/A | 298 | 0.000623902 | N/A | 1 | 96 | 6696 | 149 | 0.000779066 | N/A | N/A | 298 | N/A | 0.012193139 |
| A gamg  | N/A | N/A | N/A | 298 | 0.019183873 | N/A | 2 | 6075 | 950677 | 149 | 0.14300003 | N/A | N/A | 298 | N/A | 0.43982598 |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | 80 | 0.00100123 | N/A | N/A | N/A | N/A | 0 | 12 | 144 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | N/A | N/A | N/A | 160 | 0.000257644 | N/A | 1 | 78 | 6084 | 80 | 0.000544129 | N/A | N/A | 160 | N/A | 0.004000641 |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | N/A | N/A | N/A | 160 | 0.002573604 | N/A | 2 | 588 | 178272 | 80 | 0.007033541 | N/A | N/A | 160 | N/A | 0.046254689 |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | N/A | N/A | N/A | 160 | 0.022847359 | N/A | 3 | 6075 | 950677 | 80 | 0.091955803 | N/A | N/A | 160 | N/A | 0.48351454 |
| A pmg_colagg pbj | 36 | 0.004502533 | N/A | N/A | N/A | N/A | 0 | 650 | 48100 | 0 | 0 | N/A | N/A | 0 | 0 | 0 |
| A pmg_colagg pbj | N/A | N/A | 36 | N/A | N/A | 5.9365e-05 | 1 | 975 | 56277 | 36 | 0.000879748 | 36 | 9.1762e-05 | 72 | 180 | 0.005616825 |
| A pmg_colagg pbj | N/A | N/A | 36 | N/A | N/A | 0.000431184 | 2 | 6075 | 950677 | 36 | 0.026725853 | 36 | 0.000617397 | 72 | 180 | 0.13892008 |
| A pmg_colagg sj | 37 | 0.005391348 | N/A | N/A | N/A | N/A | 0 | 650 | 48100 | 0 | 0 | N/A | N/A | 0 | 0 | 0 |
| A pmg_colagg sj | N/A | N/A | 37 | N/A | N/A | 5.4924e-05 | 1 | 975 | 56277 | 37 | 0.001007876 | 37 | 7.9731e-05 | 74 | 185 | 0.005548906 |
| A pmg_colagg sj | N/A | N/A | 37 | N/A | N/A | 0.000385554 | 2 | 6075 | 950677 | 37 | 0.028358593 | 37 | 0.000615382 | 74 | 185 | 0.14256793 |
| B pmg_colagg pbj | 1001 | 0.19735968 | N/A | N/A | N/A | N/A | 0 | 940 | 53950 | 0 | 0 | N/A | N/A | 0 | 0 | 0 |
| B pmg_colagg pbj | N/A | N/A | 1001 | N/A | N/A | 0.001496403 | 1 | 960 | 53820 | 1001 | 0.056342742 | 1001 | 0.002440391 | 2002 | 5005 | 0.29946971 |
| B pmg_colagg pbj | N/A | N/A | 1001 | N/A | N/A | 0.011676528 | 2 | 5859 | 898413 | 1001 | 0.96120166 | 1001 | 0.019175639 | 2002 | 5005 | 4.8285696 |

| case/config | outer_matmult_calls | outer_matmult_seconds | fine_matmult_calls | fine_matmult_seconds |
| --- | --- | --- | --- | --- |
| A lu  | N/A | N/A | N/A | N/A |
| A gamg  | 149 | 0.14797131 | 745 | 0.7205303 |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | 90 | 0.10717139 | 570 | 0.65890376 |
| A boomeramg s08 | 53 | 0.098280584 | 53 | 0.098280584 |
| A pmg_colagg pbj | 36 | 0.026602829 | 252 | 0.18898021 |
| A pmg_colagg sj | 37 | 0.027986818 | 259 | 0.19632341 |
| A pmg_colagg pbj floor diagnostic | N/A | N/A | N/A | N/A |
| B pmg_colagg pbj | 1000 | 0.96029739 | 7006 | 6.6523286 |

### 实测: revised memory

MatGetInfo raw bytes are zero; formula storage is separate. These raw zeros do not establish zero physical PC storage. Peak RSS includes independent reference LU.

| case/config | component | bytes and bytes/DOF (formula/checkpoints separate) |
| --- | --- | --- |
| A lu  | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| A lu  | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| A lu  | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| A lu  | pc_interp | null |
| A lu  | pc_levels | null |
| A lu  | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| A lu  | rss_checkpoints | {"mesh_fes": 31006720, "mfem_assembled": 44093440, "mfem_released": 45088768, "pc_setup": 83316736, "petsc_copied": 56434688, "solve": 83316736} |
| A gamg  | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| A gamg  | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| A gamg  | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| A gamg  | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| A gamg  | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| A gamg  | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| A gamg  | rss_checkpoints | {"mesh_fes": 31289344, "mfem_assembled": 44449792, "mfem_released": 45441024, "pc_setup": 56078336, "petsc_copied": 56786944, "solve": 56078336} |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | rss_checkpoints | {"mesh_fes": 31031296, "mfem_assembled": 44109824, "mfem_released": 45101056, "pc_setup": 55902208, "petsc_copied": 56446976, "solve": 56045568} |
| A boomeramg s08 | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| A boomeramg s08 | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| A boomeramg s08 | pc_coarse_factor | null |
| A boomeramg s08 | pc_interp | null |
| A boomeramg s08 | pc_levels | null |
| A boomeramg s08 | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| A boomeramg s08 | rss_checkpoints | {"mesh_fes": 31027200, "mfem_assembled": 44105728, "mfem_released": 45096960, "pc_setup": 183865344, "petsc_copied": 56442880, "solve": 183869440} |
| A pmg_colagg pbj | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| A pmg_colagg pbj | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| A pmg_colagg pbj | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg pbj | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg pbj | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg pbj | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| A pmg_colagg pbj | rss_checkpoints | {"mesh_fes": 31035392, "mfem_assembled": 44113920, "mfem_released": 45105152, "pc_setup": 52686848, "petsc_copied": 56451072, "solve": 52686848} |
| A pmg_colagg sj | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| A pmg_colagg sj | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| A pmg_colagg sj | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg sj | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg sj | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg sj | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| A pmg_colagg sj | rss_checkpoints | {"mesh_fes": 30978048, "mfem_assembled": 44060672, "mfem_released": 45035520, "pc_setup": 52416512, "petsc_copied": 56397824, "solve": 52416512} |
| A pmg_colagg pbj floor diagnostic | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| A pmg_colagg pbj floor diagnostic | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| A pmg_colagg pbj floor diagnostic | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg pbj floor diagnostic | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg pbj floor diagnostic | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg pbj floor diagnostic | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| A pmg_colagg pbj floor diagnostic | rss_checkpoints | {"mesh_fes": 31043584, "mfem_assembled": 44118016, "mfem_released": 45101056, "pc_setup": 52682752, "petsc_copied": 56455168, "solve": 52813824} |
| B pmg_colagg pbj | krylov | {"bytes": 281232, "bytes_per_dof": 48} |
| B pmg_colagg pbj | mfem_sparse | {"bytes": 10804396, "bytes_per_dof": 1844.068271036013} |
| B pmg_colagg pbj | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| B pmg_colagg pbj | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| B pmg_colagg pbj | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| B pmg_colagg pbj | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 10804396} |
| B pmg_colagg pbj | rss_checkpoints | {"mesh_fes": 31088640, "mfem_assembled": 44396544, "mfem_released": 45383680, "pc_setup": 52846592, "petsc_copied": 56107008, "solve": 52846592} |

### 实测: launch conditions

| case/config | MemAvailable MiB at launch | load averages at launch |
| --- | --- | --- |
| A lu  | 5642.5938 | [20.48583984375, 15.30810546875, 14.7978515625] |
| A gamg  | 5435.8555 | [19.80615234375, 15.2529296875, 14.78271484375] |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | 4598.8477 | [19.6611328125, 15.298828125, 14.80029296875] |
| A boomeramg s08 | 5471.6836 | [11.43212890625, 13.73583984375, 14.29345703125] |
| A pmg_colagg pbj | 5327.4648 | [10.9169921875, 13.59033203125, 14.2431640625] |
| A pmg_colagg sj | 5304.8984 | [10.84326171875, 13.5302734375, 14.22021484375] |
| A pmg_colagg pbj floor diagnostic | 5342.5859 | [10.84326171875, 13.5302734375, 14.22021484375] |
| B pmg_colagg pbj | 5301.7383 | [10.455078125, 13.40478515625, 14.17578125] |
<!-- revised-small:end -->

<!-- revised-gamg:begin -->
## Historical GAMG 零主元诊断 (2026-11-27)

实测；t01l1/t05l1：测量变体（l1-Jacobi，不修复单结点聚合零列）；实测，根因待确认。
PETSc 3.26.1 GAMG 单结点聚合零列缺陷未修复。

diagnostic load/memory wait exceeded 30 minutes; report M3-LS
Stopped round: E3A/E3M/E4/L1/L5 未测. Full A/B/C research schedules 未测 after this resource stop. E1 four interpretations are true; E2J/E2S match their prior predictions. M3-LS archival is pending; all l1 measurement results retain 实测，根因待确认.

| case | exit | layer rows fine→coarse | OC | reason | iterations | peak MiB | histogram | zero columns | E1 interpretations | error |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| E1 | 6 | [6075, 588, 78, 12] | 1.1940722 | -11 | 0 | 90.144531 | {1: 11, 2: 8, 3: 2, 4: 4, 6: 7, 7: 4, 8: 9, 9: 2, 10: 1, 11: 2, 12: 2, 14: 3, 15: 1, 17: 2, 18: 1, 19: 2, 20: 1, 23: 2, 24: 3, 25: 1, 27: 2, 28: 1, 30: 1, 33: 1, 34: 1, 35: 3, 37: 1, 39: 1, 41: 1, 42: 2, 43: 3, 44: 1, 49: 1, 51: 1, 52: 1, 53: 1, 58: 1, 64: 1, 65: 1, 67: 1, 73: 1, 74: 1, 91: 1, 94: 1} | 33 | [True, True, True, True] | PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
| E2J | 0 | [6075, 588, 78, 12] | 1.1940722 | 2 | 68 | 90.042969 | {1: 11, 2: 8, 3: 2, 4: 4, 6: 7, 7: 4, 8: 9, 9: 2, 10: 1, 11: 2, 12: 2, 14: 3, 15: 1, 17: 2, 18: 1, 19: 2, 20: 1, 23: 2, 24: 3, 25: 1, 27: 2, 28: 1, 30: 1, 33: 1, 34: 1, 35: 3, 37: 1, 39: 1, 41: 1, 42: 2, 43: 3, 44: 1, 49: 1, 51: 1, 52: 1, 53: 1, 58: 1, 64: 1, 65: 1, 67: 1, 73: 1, 74: 1, 91: 1, 94: 1} | 33 | [True, True, False, True] | N/A |
| E2S | 6 | [6075, 588, 78, 12] | 1.1940722 | -11 | 0 | 90.847656 | {1: 11, 2: 8, 3: 2, 4: 4, 6: 7, 7: 4, 8: 9, 9: 2, 10: 1, 11: 2, 12: 2, 14: 3, 15: 1, 17: 2, 18: 1, 19: 2, 20: 1, 23: 2, 24: 3, 25: 1, 27: 2, 28: 1, 30: 1, 33: 1, 34: 1, 35: 3, 37: 1, 39: 1, 41: 1, 42: 2, 43: 3, 44: 1, 49: 1, 51: 1, 52: 1, 53: 1, 58: 1, 64: 1, 65: 1, 67: 1, 73: 1, 74: 1, 91: 1, 94: 1} | 33 | [True, True, False, True] | PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |

### E1

squared interpolation weights, normalized per coarse column; singleton and pinned classes may overlap
two-pass global rigid-mode orthonormalization, then B_a^T B_a symmetric Jacobi; eigenvalue cutoff 1e-14*lambda_max (singular-value resolution 1e-7); raw rigid-field zero columns retained separately

| asz | aggregates | B_a zero column | B_a rank<6 | pinned |
| --- | --- | --- | --- | --- |
| 1 | 11 | 0 | 11 | 0 |
| 2 | 8 | 0 | 8 | 0 |
| 3 | 2 | 0 | 1 | 0 |
| 4 | 4 | 0 | 0 | 0 |
| 6 | 7 | 0 | 0 | 0 |
| 7 | 4 | 0 | 0 | 0 |
| 8 | 9 | 0 | 0 | 0 |
| 9 | 2 | 0 | 0 | 0 |
| 10 | 1 | 0 | 0 | 0 |
| 11 | 2 | 0 | 0 | 0 |
| 12 | 2 | 0 | 0 | 0 |
| 14 | 3 | 0 | 0 | 0 |
| 15 | 1 | 0 | 0 | 0 |
| 17 | 2 | 0 | 0 | 0 |
| 18 | 1 | 0 | 0 | 0 |
| 19 | 2 | 0 | 0 | 0 |
| 20 | 1 | 0 | 0 | 0 |
| 23 | 2 | 0 | 0 | 0 |
| 24 | 3 | 0 | 0 | 1 |
| 25 | 1 | 0 | 0 | 0 |
| 27 | 2 | 0 | 0 | 0 |
| 28 | 1 | 0 | 0 | 1 |
| 30 | 1 | 0 | 0 | 0 |
| 33 | 1 | 0 | 0 | 0 |
| 34 | 1 | 0 | 0 | 0 |
| 35 | 3 | 0 | 0 | 0 |
| 37 | 1 | 0 | 0 | 0 |
| 39 | 1 | 0 | 0 | 0 |
| 41 | 1 | 0 | 0 | 0 |
| 42 | 2 | 0 | 0 | 0 |
| 43 | 3 | 0 | 0 | 0 |
| 44 | 1 | 0 | 0 | 0 |
| 49 | 1 | 0 | 0 | 0 |
| 51 | 1 | 0 | 0 | 0 |
| 52 | 1 | 0 | 0 | 0 |
| 53 | 1 | 0 | 0 | 0 |
| 58 | 1 | 0 | 0 | 0 |
| 64 | 1 | 0 | 0 | 0 |
| 65 | 1 | 0 | 0 | 0 |
| 67 | 1 | 0 | 0 | 0 |
| 73 | 1 | 0 | 0 | 0 |
| 74 | 1 | 0 | 0 | 0 |
| 91 | 1 | 0 | 0 | 0 |
| 94 | 1 | 0 | 0 | 0 |

Local B_a zero-column/rank cases and all pinned aggregates (larger rank-deficient aggregates remain separate from singleton zero-row blocks):

| block | asz | pinned | B_a rank | B_a zero columns | raw rigid-field zero columns |
| --- | --- | --- | --- | --- | --- |
| 1 | 24 | PASS | 6 | [] | [] |
| 18 | 28 | PASS | 6 | [] | [] |
| 26 | 1 | FAIL | 3 | [] | [] |
| 27 | 1 | FAIL | 3 | [] | [] |
| 30 | 1 | FAIL | 3 | [] | [] |
| 31 | 1 | FAIL | 3 | [] | [] |
| 59 | 3 | FAIL | 5 | [] | [] |
| 61 | 2 | FAIL | 5 | [] | [] |
| 70 | 2 | FAIL | 5 | [] | [] |
| 74 | 2 | FAIL | 5 | [] | [] |
| 75 | 1 | FAIL | 3 | [] | [] |
| 76 | 2 | FAIL | 5 | [] | [] |
| 78 | 1 | FAIL | 3 | [] | [] |
| 79 | 2 | FAIL | 5 | [] | [] |
| 80 | 1 | FAIL | 3 | [] | [] |
| 84 | 1 | FAIL | 3 | [] | [] |
| 86 | 2 | FAIL | 5 | [] | [] |
| 87 | 2 | FAIL | 5 | [] | [] |
| 89 | 1 | FAIL | 3 | [] | [] |
| 90 | 1 | FAIL | 3 | [] | [] |
| 94 | 1 | FAIL | 3 | [] | [] |
| 95 | 2 | FAIL | 5 | [] | [] |

Zero-row blocks

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |
| 26 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 27 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 30 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 31 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 75 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 78 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 80 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 84 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 89 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 90 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 94 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |

Numerically singular without zero rows

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |

Level 1 eigenvalues: `[51451.67720861318, 93909.35594141897, 144794.56241106137, 279554.23258453695, 513563.3356780942, 975147.2414736658, 3425330.273208989, 4710980.312396489, 5324063.451006219, 6485068.862178198, 8923330.483372513, 12739906.858584808, 16697597.398176698, 19513002.926665526, 26895493.525262713, 27964112.604614772, 28895682.09513979, 31882850.57768875, 32511925.56643726, 34901849.65197497, 35764464.31626831, 38754892.167770304, 39787811.53596969, 40608868.951289915, 42239507.84836916, 42798372.674193636, 44142086.8788181, 44985379.93421046, 47447544.23520918, 48897729.66661766, 50460047.59507284, 52399834.08589166, 53969688.84037659, 54624301.42033889, 55715967.95429888, 56818420.58651869, 57496131.136554204, 59950006.74663716, 62408947.318101004, 63559877.00740373, 65043280.72955314, 65745484.82417437, 68337720.35652459, 68687878.49007224, 71574378.58859645, 72906087.15655117, 73089227.30175616, 74276980.68276611, 76149036.61234654, 78025041.39562917, 80954345.3200243, 83664671.80024146, 84414279.74991463, 86101299.33162266, 88426942.9459869, 90894794.54575321, 92532722.73542672, 93691706.68833116, 96380575.21880803, 97861274.12627986, 102938119.04681829, 106017318.93907093, 107595546.34707843, 120220160.26126394, 124077345.56316102, 127402846.12913562, 129586165.35765763, 130328233.05989943, 139836499.28292927, 140712662.24072105, 145520876.82784113, 151304077.69508296, 162347246.31884667, 168833337.79894564, 179783514.28600648, 183617055.68996063, 204491705.7794369, 370511075.4827732]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

Level 0 eigenvalues: `[52318.662857332325, 99629.61082689212, 161826.77571329504, 283505.0078985552, 633048.3610424118, 728245.5004845074, 972021.0376706264, 3756241.60834799, 4261796.251455404, 4339820.095969596, 8357399.500243394, 10283557.314422134]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

shift_inblocks counts: []; Zero pivot row distribution: {'3': 11}; Zero pivot lines (11):
```text
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
```

Conditions: `[{"time": 1795763416.8936656, "available_bytes": 1755795456, "load_average": [8.55810546875, 9.490234375, 13.37451171875]}, {"time": 1795763478.0735424, "available_bytes": 1210929152, "load_average": [17.84130859375, 11.25, 13.6953125]}, {"time": 1795763538.4249628, "available_bytes": 3202711552, "load_average": [24.7255859375, 15.546875, 15.0888671875]}, {"time": 1795763598.4314315, "available_bytes": 2726072320, "load_average": [19.4912109375, 16.05224609375, 15.31201171875]}, {"time": 1795763658.4328296, "available_bytes": 2028883968, "load_average": [12.79150390625, 14.7861328125, 14.923828125]}, {"time": 1795763718.4347656, "available_bytes": 2296475648, "load_average": [9.48583984375, 13.43603515625, 14.4462890625]}, {"time": 1795763778.4355295, "available_bytes": 3371798528, "load_average": [7.9013671875, 12.2255859375, 13.96240234375]}, {"time": 1795763838.4361339, "available_bytes": 4287275008, "load_average": [7.0947265625, 11.197265625, 13.49755859375]}, {"time": 1795763898.4368145, "available_bytes": 3889491968, "load_average": [24.23046875, 15.7197265625, 14.92041015625]}, {"time": 1795763958.4378138, "available_bytes": 6185902080, "load_average": [13.95361328125, 14.361328125, 14.5048828125]}, {"time": 1795764018.438573, "available_bytes": 7374172160, "load_average": [9.53515625, 13.0048828125, 14.02734375]}, {"time": 1795764078.439091, "available_bytes": 6507532288, "load_average": [7.05419921875, 11.64013671875, 13.4912109375]}, {"time": 1795764138.4395397, "available_bytes": 5737521152, "load_average": [6.35595703125, 10.6103515625, 13.01953125]}, {"time": 1795764198.4399474, "available_bytes": 7385362432, "load_average": [6.99853515625, 10.0625, 12.681640625]}, {"time": 1795764258.4404702, "available_bytes": 6714294272, "load_average": [6.595703125, 9.31005859375, 12.25244140625]}, {"time": 1795764318.441011, "available_bytes": 7137652736, "load_average": [5.91259765625, 8.6513671875, 11.841796875]}]`

### E2J

squared interpolation weights, normalized per coarse column; singleton and pinned classes may overlap
two-pass global rigid-mode orthonormalization, then B_a^T B_a symmetric Jacobi; eigenvalue cutoff 1e-14*lambda_max (singular-value resolution 1e-7); raw rigid-field zero columns retained separately

| asz | aggregates | B_a zero column | B_a rank<6 | pinned |
| --- | --- | --- | --- | --- |
| 1 | 11 | 0 | 11 | 0 |
| 2 | 8 | 0 | 8 | 0 |
| 3 | 2 | 0 | 1 | 0 |
| 4 | 4 | 0 | 0 | 0 |
| 6 | 7 | 0 | 0 | 0 |
| 7 | 4 | 0 | 0 | 0 |
| 8 | 9 | 0 | 0 | 0 |
| 9 | 2 | 0 | 0 | 0 |
| 10 | 1 | 0 | 0 | 0 |
| 11 | 2 | 0 | 0 | 0 |
| 12 | 2 | 0 | 0 | 0 |
| 14 | 3 | 0 | 0 | 0 |
| 15 | 1 | 0 | 0 | 0 |
| 17 | 2 | 0 | 0 | 0 |
| 18 | 1 | 0 | 0 | 0 |
| 19 | 2 | 0 | 0 | 0 |
| 20 | 1 | 0 | 0 | 0 |
| 23 | 2 | 0 | 0 | 0 |
| 24 | 3 | 0 | 0 | 1 |
| 25 | 1 | 0 | 0 | 0 |
| 27 | 2 | 0 | 0 | 0 |
| 28 | 1 | 0 | 0 | 1 |
| 30 | 1 | 0 | 0 | 0 |
| 33 | 1 | 0 | 0 | 0 |
| 34 | 1 | 0 | 0 | 0 |
| 35 | 3 | 0 | 0 | 0 |
| 37 | 1 | 0 | 0 | 0 |
| 39 | 1 | 0 | 0 | 0 |
| 41 | 1 | 0 | 0 | 0 |
| 42 | 2 | 0 | 0 | 0 |
| 43 | 3 | 0 | 0 | 0 |
| 44 | 1 | 0 | 0 | 0 |
| 49 | 1 | 0 | 0 | 0 |
| 51 | 1 | 0 | 0 | 0 |
| 52 | 1 | 0 | 0 | 0 |
| 53 | 1 | 0 | 0 | 0 |
| 58 | 1 | 0 | 0 | 0 |
| 64 | 1 | 0 | 0 | 0 |
| 65 | 1 | 0 | 0 | 0 |
| 67 | 1 | 0 | 0 | 0 |
| 73 | 1 | 0 | 0 | 0 |
| 74 | 1 | 0 | 0 | 0 |
| 91 | 1 | 0 | 0 | 0 |
| 94 | 1 | 0 | 0 | 0 |

Local B_a zero-column/rank cases and all pinned aggregates (larger rank-deficient aggregates remain separate from singleton zero-row blocks):

| block | asz | pinned | B_a rank | B_a zero columns | raw rigid-field zero columns |
| --- | --- | --- | --- | --- | --- |
| 1 | 24 | PASS | 6 | [] | [] |
| 18 | 28 | PASS | 6 | [] | [] |
| 26 | 1 | FAIL | 3 | [] | [] |
| 27 | 1 | FAIL | 3 | [] | [] |
| 30 | 1 | FAIL | 3 | [] | [] |
| 31 | 1 | FAIL | 3 | [] | [] |
| 59 | 3 | FAIL | 5 | [] | [] |
| 61 | 2 | FAIL | 5 | [] | [] |
| 70 | 2 | FAIL | 5 | [] | [] |
| 74 | 2 | FAIL | 5 | [] | [] |
| 75 | 1 | FAIL | 3 | [] | [] |
| 76 | 2 | FAIL | 5 | [] | [] |
| 78 | 1 | FAIL | 3 | [] | [] |
| 79 | 2 | FAIL | 5 | [] | [] |
| 80 | 1 | FAIL | 3 | [] | [] |
| 84 | 1 | FAIL | 3 | [] | [] |
| 86 | 2 | FAIL | 5 | [] | [] |
| 87 | 2 | FAIL | 5 | [] | [] |
| 89 | 1 | FAIL | 3 | [] | [] |
| 90 | 1 | FAIL | 3 | [] | [] |
| 94 | 1 | FAIL | 3 | [] | [] |
| 95 | 2 | FAIL | 5 | [] | [] |

Zero-row blocks

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |
| 26 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 27 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 30 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 31 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 75 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 78 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 80 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 84 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 89 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 90 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 94 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |

Numerically singular without zero rows

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |

Level 1 eigenvalues: `[51451.67720861318, 93909.35594141897, 144794.56241106137, 279554.23258453695, 513563.3356780942, 975147.2414736658, 3425330.273208989, 4710980.312396489, 5324063.451006219, 6485068.862178198, 8923330.483372513, 12739906.858584808, 16697597.398176698, 19513002.926665526, 26895493.525262713, 27964112.604614772, 28895682.09513979, 31882850.57768875, 32511925.56643726, 34901849.65197497, 35764464.31626831, 38754892.167770304, 39787811.53596969, 40608868.951289915, 42239507.84836916, 42798372.674193636, 44142086.8788181, 44985379.93421046, 47447544.23520918, 48897729.66661766, 50460047.59507284, 52399834.08589166, 53969688.84037659, 54624301.42033889, 55715967.95429888, 56818420.58651869, 57496131.136554204, 59950006.74663716, 62408947.318101004, 63559877.00740373, 65043280.72955314, 65745484.82417437, 68337720.35652459, 68687878.49007224, 71574378.58859645, 72906087.15655117, 73089227.30175616, 74276980.68276611, 76149036.61234654, 78025041.39562917, 80954345.3200243, 83664671.80024146, 84414279.74991463, 86101299.33162266, 88426942.9459869, 90894794.54575321, 92532722.73542672, 93691706.68833116, 96380575.21880803, 97861274.12627986, 102938119.04681829, 106017318.93907093, 107595546.34707843, 120220160.26126394, 124077345.56316102, 127402846.12913562, 129586165.35765763, 130328233.05989943, 139836499.28292927, 140712662.24072105, 145520876.82784113, 151304077.69508296, 162347246.31884667, 168833337.79894564, 179783514.28600648, 183617055.68996063, 204491705.7794369, 370511075.4827732]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

Level 0 eigenvalues: `[52318.662857332325, 99629.61082689212, 161826.77571329504, 283505.0078985552, 633048.3610424118, 728245.5004845074, 972021.0376706264, 3756241.60834799, 4261796.251455404, 4339820.095969596, 8357399.500243394, 10283557.314422134]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

shift_inblocks counts: []; Zero pivot row distribution: {}; Zero pivot lines (0):
```text
```

Conditions: `[{"time": 1795764321.3869982, "available_bytes": 6962892800, "load_average": [6.080078125, 8.64013671875, 11.82080078125]}, {"time": 1795764381.387601, "available_bytes": 6777442304, "load_average": [6.41552734375, 8.2529296875, 11.4853515625]}, {"time": 1795764441.3896096, "available_bytes": 6665064448, "load_average": [6.51513671875, 7.94677734375, 11.17529296875]}, {"time": 1795764501.3902643, "available_bytes": 7718080512, "load_average": [5.76220703125, 7.4677734375, 10.806640625]}]`

### E2S

squared interpolation weights, normalized per coarse column; singleton and pinned classes may overlap
two-pass global rigid-mode orthonormalization, then B_a^T B_a symmetric Jacobi; eigenvalue cutoff 1e-14*lambda_max (singular-value resolution 1e-7); raw rigid-field zero columns retained separately

| asz | aggregates | B_a zero column | B_a rank<6 | pinned |
| --- | --- | --- | --- | --- |
| 1 | 11 | 0 | 11 | 0 |
| 2 | 8 | 0 | 8 | 0 |
| 3 | 2 | 0 | 1 | 0 |
| 4 | 4 | 0 | 0 | 0 |
| 6 | 7 | 0 | 0 | 0 |
| 7 | 4 | 0 | 0 | 0 |
| 8 | 9 | 0 | 0 | 0 |
| 9 | 2 | 0 | 0 | 0 |
| 10 | 1 | 0 | 0 | 0 |
| 11 | 2 | 0 | 0 | 0 |
| 12 | 2 | 0 | 0 | 0 |
| 14 | 3 | 0 | 0 | 0 |
| 15 | 1 | 0 | 0 | 0 |
| 17 | 2 | 0 | 0 | 0 |
| 18 | 1 | 0 | 0 | 0 |
| 19 | 2 | 0 | 0 | 0 |
| 20 | 1 | 0 | 0 | 0 |
| 23 | 2 | 0 | 0 | 0 |
| 24 | 3 | 0 | 0 | 1 |
| 25 | 1 | 0 | 0 | 0 |
| 27 | 2 | 0 | 0 | 0 |
| 28 | 1 | 0 | 0 | 1 |
| 30 | 1 | 0 | 0 | 0 |
| 33 | 1 | 0 | 0 | 0 |
| 34 | 1 | 0 | 0 | 0 |
| 35 | 3 | 0 | 0 | 0 |
| 37 | 1 | 0 | 0 | 0 |
| 39 | 1 | 0 | 0 | 0 |
| 41 | 1 | 0 | 0 | 0 |
| 42 | 2 | 0 | 0 | 0 |
| 43 | 3 | 0 | 0 | 0 |
| 44 | 1 | 0 | 0 | 0 |
| 49 | 1 | 0 | 0 | 0 |
| 51 | 1 | 0 | 0 | 0 |
| 52 | 1 | 0 | 0 | 0 |
| 53 | 1 | 0 | 0 | 0 |
| 58 | 1 | 0 | 0 | 0 |
| 64 | 1 | 0 | 0 | 0 |
| 65 | 1 | 0 | 0 | 0 |
| 67 | 1 | 0 | 0 | 0 |
| 73 | 1 | 0 | 0 | 0 |
| 74 | 1 | 0 | 0 | 0 |
| 91 | 1 | 0 | 0 | 0 |
| 94 | 1 | 0 | 0 | 0 |

Local B_a zero-column/rank cases and all pinned aggregates (larger rank-deficient aggregates remain separate from singleton zero-row blocks):

| block | asz | pinned | B_a rank | B_a zero columns | raw rigid-field zero columns |
| --- | --- | --- | --- | --- | --- |
| 1 | 24 | PASS | 6 | [] | [] |
| 18 | 28 | PASS | 6 | [] | [] |
| 26 | 1 | FAIL | 3 | [] | [] |
| 27 | 1 | FAIL | 3 | [] | [] |
| 30 | 1 | FAIL | 3 | [] | [] |
| 31 | 1 | FAIL | 3 | [] | [] |
| 59 | 3 | FAIL | 5 | [] | [] |
| 61 | 2 | FAIL | 5 | [] | [] |
| 70 | 2 | FAIL | 5 | [] | [] |
| 74 | 2 | FAIL | 5 | [] | [] |
| 75 | 1 | FAIL | 3 | [] | [] |
| 76 | 2 | FAIL | 5 | [] | [] |
| 78 | 1 | FAIL | 3 | [] | [] |
| 79 | 2 | FAIL | 5 | [] | [] |
| 80 | 1 | FAIL | 3 | [] | [] |
| 84 | 1 | FAIL | 3 | [] | [] |
| 86 | 2 | FAIL | 5 | [] | [] |
| 87 | 2 | FAIL | 5 | [] | [] |
| 89 | 1 | FAIL | 3 | [] | [] |
| 90 | 1 | FAIL | 3 | [] | [] |
| 94 | 1 | FAIL | 3 | [] | [] |
| 95 | 2 | FAIL | 5 | [] | [] |

Zero-row blocks

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |
| 26 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 27 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 30 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 31 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 75 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 78 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 80 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 84 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 89 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 90 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 94 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |

Numerically singular without zero rows

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |

Level 1 eigenvalues: `[51451.67720861318, 93909.35594141897, 144794.56241106137, 279554.23258453695, 513563.3356780942, 975147.2414736658, 3425330.273208989, 4710980.312396489, 5324063.451006219, 6485068.862178198, 8923330.483372513, 12739906.858584808, 16697597.398176698, 19513002.926665526, 26895493.525262713, 27964112.604614772, 28895682.09513979, 31882850.57768875, 32511925.56643726, 34901849.65197497, 35764464.31626831, 38754892.167770304, 39787811.53596969, 40608868.951289915, 42239507.84836916, 42798372.674193636, 44142086.8788181, 44985379.93421046, 47447544.23520918, 48897729.66661766, 50460047.59507284, 52399834.08589166, 53969688.84037659, 54624301.42033889, 55715967.95429888, 56818420.58651869, 57496131.136554204, 59950006.74663716, 62408947.318101004, 63559877.00740373, 65043280.72955314, 65745484.82417437, 68337720.35652459, 68687878.49007224, 71574378.58859645, 72906087.15655117, 73089227.30175616, 74276980.68276611, 76149036.61234654, 78025041.39562917, 80954345.3200243, 83664671.80024146, 84414279.74991463, 86101299.33162266, 88426942.9459869, 90894794.54575321, 92532722.73542672, 93691706.68833116, 96380575.21880803, 97861274.12627986, 102938119.04681829, 106017318.93907093, 107595546.34707843, 120220160.26126394, 124077345.56316102, 127402846.12913562, 129586165.35765763, 130328233.05989943, 139836499.28292927, 140712662.24072105, 145520876.82784113, 151304077.69508296, 162347246.31884667, 168833337.79894564, 179783514.28600648, 183617055.68996063, 204491705.7794369, 370511075.4827732]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

Level 0 eigenvalues: `[52318.662857332325, 99629.61082689212, 161826.77571329504, 283505.0078985552, 633048.3610424118, 728245.5004845074, 972021.0376706264, 3756241.60834799, 4261796.251455404, 4339820.095969596, 8357399.500243394, 10283557.314422134]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

shift_inblocks counts: []; Zero pivot row distribution: {'3': 11, '161': 1, '167': 1, '185': 1, '191': 1, '455': 1, '473': 1, '485': 1, '509': 1, '539': 1, '545': 1, '569': 1}; Zero pivot lines (22):
```text
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 161
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 167
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 185
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 191
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 455
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 473
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 485
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 509
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 539
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 545
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 569
```

Conditions: `[{"time": 1795764504.5807917, "available_bytes": 7714066432, "load_average": [5.76220703125, 7.4677734375, 10.806640625]}]`
<!-- revised-gamg:end -->

## Brief 中已回答与仍为假设的事项
已按 M3 答复（M3-ANSWERS-1127.md）与首席 12:42 裁定定下，本卡照此实现：
- Q1 矩阵形态：MFEM 串行组装 → PETSc AIJ，`MatSetBlockSize(3)`，byVDIM 交错；AIJ 与 BAIJ 由 M3-LS 定，本卡把二者对比列为子项。M3 以后随矩阵交付 6 个 RBM、`layer_lo`/`layer_hi` 映射与 p-MG 延拓 P；本卡在驱动里按同一定义自建，接口对齐。
- Q2 界面节点默认归下层；「归刚度较大的一层」是 M3 允许的备选，本卡不测，留后续卡。
- Q3 只用精确 3-2-1（SPD），不做自由体。
- Q9 / 首席 12:42：受保护门 ‖r‖/‖b‖ ≤ 1e-12，不加 atol，不换 ω；保留真残差守卫；ω、地板、能量范数只作记录。
- Q10 实板 Q2 规模：面内 64×48，15 层；kz1 1,163,709 DOF，kz2 2,289,879 DOF。本卡 B 组用同型层叠在 box 规模上测斜率并外推；实板规模的 Mac 门是 K1/E8。
- Q12 不带 Ritz。

仍为假设、影响结论能否直接用到产品（不影响本卡实现与验收）：
- H1 产品的串行组装路径会保留到本卡结论落地。M3 计划的细层无矩阵算子（handoff/proposals/m3-q2-matrixfree-memory-plan.md；research/linsolve/q2-memory-1127.md）上线后，内存要在新算子上重测；功单位可用判据第 10 条的按层记录按公式重算，不必重跑。
- H2 材料各向同性；不含正交各向异性等效层（M3-ANSWERS Q13）、不含切割单元、不含 VEM k=2（Q4、Q5）。
- H5 colgmg_highar@B 的残差门【已实测，85674b77】：18 步到真残差 7.25e-13，受保护门达到；R1=2.76e-6>1e-6，已改由 colgmg_highar_ir@B 作为须过项（见 [U-20261205-063]；自 Zhiwei 2026-12-05 15:49 起该项的门是 R2/PV 对同矩阵 LU 参照 ≤1e-6，R1 只记录）。无精化运行改为只记录。
- H4 B 组的 R1 可达性【已实测】：无精化 colgmg_highar 在 ρ=7.25e-13 时 R1=2.76e-6（85674b77）；BoomerAMG s08 在 ρ=8.18e-13 时 R1=2.56e-6（11-27）；LU+Dot2 精化解本身 R1=2.57e-6（4×3 kz1）。研究目录 diag 的扩展精度组装实测证明这是双精度组装舍入被 κ∞ 放大（H2：long double 降约 1900×，__float128 降到 1e-22），离散误差为 0，与求解器无关；「精化后必过 R1」不成立，R1 因此自 Zhiwei 2026-12-05 15:49 起只记录，门改为 R2/PV 对同矩阵 LU 参照。产品风险（组装舍入下限约 0.04·κ∞·u，板更薄时可能触及 0.5% 翘曲门）【推断，未验证】，已由 Zhiwei 转连续介质求解器。
- H3 B 组用 15 层等厚、E 交替 47 倍的合成版式代表实板层叠；实板层厚不均与更高的 E 对比未覆盖（A 组只测两层 4.7×10⁴）。
