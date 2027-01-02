# Numerical evidence requiring architect ruling
This is a read-only inventory of the frozen screen-checks evidence. All rows below remain unresolved by this reader. Owner: Zhiwei for ruling; solver and independent verification owners for same-digest dual signatures. eligible=false. No numerical acceptance or screen_sources pass is claimed.

Source: `screen-checks-struct.json`, SHA-256 `b3018a272d53166f90fbb9db0cbfbfb49ccef54219e8d8454852cc1cf5f5b74f`; source commit `32c09f2b7d41744d7aa95f3cb7c1c9607604b196`; capability UNVERIFIED.

| Check / scope / component | Status | Code provenance | Contract provenance | Missing evidence / conflict |
|---|---|---|---|---|
| adiabatic_abs / cc_struct_tpfa/1/physical / xmax | CONFLICT | solvers/struct_thermal/tests/test_thermal.cpp:18-20,47-52 | checker-lock.md:25 | 测试更严，运行时仅累加上下侧，未独立核四侧公共门 |
| adiabatic_abs / cc_struct_tpfa/1/physical / xmin | CONFLICT | solvers/struct_thermal/tests/test_thermal.cpp:18-20,47-52 | checker-lock.md:25 | 测试更严，运行时仅累加上下侧，未独立核四侧公共门 |
| adiabatic_abs / cc_struct_tpfa/1/physical / ymax | CONFLICT | solvers/struct_thermal/tests/test_thermal.cpp:18-20,47-52 | checker-lock.md:25 | 测试更严，运行时仅累加上下侧，未独立核四侧公共门 |
| adiabatic_abs / cc_struct_tpfa/1/physical / ymin | CONFLICT | solvers/struct_thermal/tests/test_thermal.cpp:18-20,47-52 | checker-lock.md:25 | 测试更严，运行时仅累加上下侧，未独立核四侧公共门 |
| affine / cc_struct_tpfa/1/face / general | CONFLICT | solvers/struct_thermal/tests/test_thermal.cpp:172-224 | checker-lock.md:68 | 仅 diag3 测例，未另设通用门 |
| affine / cc_struct_tpfa/1/face / near_zero | CONFLICT | solvers/struct_thermal/tests/test_thermal.cpp:210-224 | checker-lock.md:68 | 仅精确零横向参考，近零分类未实现，另见分层测试154行 ≤1e-9 |
| binding / cc_struct_tpfa/1/method / lock | UNVERIFIED | None | checker-lock.md:52 | 缺 lock 的完整筛查绑定与拒绝分支（method/lock），条文见 checker-lock.md:78 |
| binding / cc_struct_tpfa/1/method / method | UNVERIFIED | None | checker-lock.md:78 | 缺 method 的完整筛查绑定与拒绝分支（method/method），条文见 checker-lock.md:78 |
| binding / cc_struct_tpfa/1/method / operator | UNVERIFIED | solvers/struct_thermal/tests/test_thermal.cpp:315-369 | checker-lock.md:78 | 单算例重放，缺改源后原解绑定 |
| binding / cc_struct_tpfa/1/method / preview | UNVERIFIED | None | checker-lock.md:78 | 缺 preview 的完整筛查绑定与拒绝分支（method/preview），条文见 checker-lock.md:78 |
| binding / cc_struct_tpfa/1/method / sources | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:78 | 按输入源遍历，缺身份去重与支撑绑定 |
| capacity / cc_struct_tpfa/1/method / cells | UNVERIFIED | solvers/struct_thermal/src/limits.hpp:16-26 | contract-draft.md:106-109,178 | 按参数 max_cells 限制，缺固定能力与预留门，默认值不能代填 |
| comparison / cc_struct_tpfa/1/evidence / cost | UNVERIFIED | None | checker-lock.md:74 | 代码无实现，条文仅见 checker-lock.md:74，缺evidence/cost判据（evidence/cost），条文见 checker-lock.md:74 |
| comparison / cc_struct_tpfa/1/evidence / coverage | UNVERIFIED | None | checker-lock.md:74 | 代码无实现，条文仅见 checker-lock.md:74，缺evidence/coverage判据（evidence/coverage），条文见 checker-lock.md:74 |
| comparison / cc_struct_tpfa/1/evidence / increment | UNVERIFIED | None | checker-lock.md:74 | 代码无实现，条文仅见 checker-lock.md:74，缺evidence/increment判据（evidence/increment），条文见 checker-lock.md:74 |
| comparison / cc_struct_tpfa/1/evidence / interface | UNVERIFIED | None | checker-lock.md:74 | 代码无实现，条文仅见 checker-lock.md:74，缺evidence/interface判据（evidence/interface），条文见 checker-lock.md:74 |
| comparison / cc_struct_tpfa/1/evidence / joint | UNVERIFIED | None | checker-lock.md:74 | 代码无实现，条文仅见 checker-lock.md:74，缺evidence/joint判据（evidence/joint），条文见 checker-lock.md:74 |
| comparison / cc_struct_tpfa/1/evidence / local_global | UNVERIFIED | None | checker-lock.md:74 | 代码无实现，条文仅见 checker-lock.md:74，缺evidence/local_global判据（evidence/local_global），条文见 checker-lock.md:74 |
| comparison / cc_struct_tpfa/1/evidence / mapping | UNVERIFIED | None | checker-lock.md:74 | 代码无实现，条文仅见 checker-lock.md:74，缺evidence/mapping判据（evidence/mapping），条文见 checker-lock.md:74 |
| comparison / cc_struct_tpfa/1/evidence / mesh | UNVERIFIED | None | checker-lock.md:74 | 代码无实现，条文仅见 checker-lock.md:74，缺evidence/mesh判据（evidence/mesh），条文见 checker-lock.md:74 |
| conductance / cc_struct_tpfa/1/face / x | CONFLICT | solvers/struct_thermal/tests/test_thermal.cpp:18-20,331-356 | audit-data.md:93-103 | 测试非精确零，与无邻精确零不同 |
| conductance / cc_struct_tpfa/1/face / y | CONFLICT | solvers/struct_thermal/tests/test_thermal.cpp:18-20,331-356 | audit-data.md:93-103 | 测试非精确零，与无邻精确零不同 |
| conductance / cc_struct_tpfa/1/face / z | CONFLICT | solvers/struct_thermal/tests/test_thermal.cpp:18-20,331-356 | audit-data.md:93-103 | 测试非精确零，顶面占用 gz，和无邻零记录不同 |
| copper_volume / cc_struct_tpfa/1/cell / relative | UNVERIFIED | tests/integration/tracemap/test_tracemap_correctness.cpp:137-145,162-173 | checker-lock.md:60 | 代码无逐格体积门，仅面积或填充分数测试，条文仅见 checker-lock.md:60 |
| copper_volume / cc_struct_tpfa/1/cell / zero | UNVERIFIED | tests/integration/tracemap/test_tracemap_correctness.cpp:137-145,162-173 | checker-lock.md:60 | 代码无逐格体积门，仅面积或填充分数测试，条文仅见 checker-lock.md:60 |
| copper_volume / cc_struct_tpfa/1/layer / relative | UNVERIFIED | tests/integration/tracemap/test_tracemap_correctness.cpp:137-145,162-173 | checker-lock.md:60 | 代码无逐层体积门，仅面积或填充分数测试，条文仅见 checker-lock.md:60 |
| copper_volume / cc_struct_tpfa/1/layer / zero | UNVERIFIED | tests/integration/tracemap/test_tracemap_correctness.cpp:137-145,162-173 | checker-lock.md:60 | 代码无逐层体积门，仅面积或填充分数测试，条文仅见 checker-lock.md:60 |
| equivalence / cc_struct_tpfa/1/local / bridge | UNVERIFIED | None | checker-lock.md:71 | 代码无实现，条文仅见 checker-lock.md:71，缺local/bridge判据（local/bridge），条文见 checker-lock.md:71 |
| equivalence / cc_struct_tpfa/1/local / direction | UNVERIFIED | None | checker-lock.md:71 | 代码无实现，条文仅见 checker-lock.md:71，缺local/direction判据（local/direction），条文见 checker-lock.md:71 |
| equivalence / cc_struct_tpfa/1/local / stability | UNVERIFIED | None | checker-lock.md:70 | 代码无实现，条文仅见 checker-lock.md:70，缺local/stability判据（local/stability），条文见 checker-lock.md:70 |
| equivalence / cc_struct_tpfa/1/quantitative / drop | UNVERIFIED | None | checker-lock.md:72 | 代码无实现，条文仅见 checker-lock.md:72，缺quantitative/drop判据（quantitative/drop），条文见 checker-lock.md:72 |
| equivalence / cc_struct_tpfa/1/quantitative / location | UNVERIFIED | None | checker-lock.md:72 | 代码无实现，条文仅见 checker-lock.md:72，缺quantitative/location判据（quantitative/location），条文见 checker-lock.md:72 |
| equivalence / cc_struct_tpfa/1/quantitative / peak | UNVERIFIED | None | checker-lock.md:72 | 代码无实现，条文仅见 checker-lock.md:72，缺quantitative/peak判据（quantitative/peak），条文见 checker-lock.md:72 |
| equivalence / cc_struct_tpfa/1/quantitative / resistance | UNVERIFIED | None | checker-lock.md:72 | 代码无实现，条文仅见 checker-lock.md:72，缺quantitative/resistance判据（quantitative/resistance），条文见 checker-lock.md:72 |
| equivalence / cc_struct_tpfa/1/quantitative / transverse | UNVERIFIED | None | checker-lock.md:72 | 代码无实现，条文仅见 checker-lock.md:72，缺quantitative/transverse判据（quantitative/transverse），条文见 checker-lock.md:72 |
| face / cc_struct_tpfa/1/original / hi | UNVERIFIED | solvers/struct_thermal/tests/test_thermal.cpp:18-20,153-156 | checker-lock.md:34 | 仅双侧闭合，缺高侧独立解析门 |
| field / cc_struct_tpfa/1/original / candidates | UNVERIFIED | solvers/struct_thermal/src/product.cpp:127-138,312-318 | checker-lock.md:102 | 仅首峰和整格中心，缺多支撑候选、并列及回退判法 |
| field / cc_struct_tpfa/1/original / mean | UNVERIFIED | None | checker-lock.md:102 | 代码无实现，缺该范围的独立检查（original/mean），条文见 checker-lock.md:102 |
| field / cc_struct_tpfa/1/original / outside_spot | UNVERIFIED | None | checker-lock.md:102 | 代码无实现，缺该范围的独立检查（original/outside_spot），条文见 checker-lock.md:102 |
| field / cc_struct_tpfa/1/original / peak_x | UNVERIFIED | solvers/struct_thermal/src/product.cpp:127-138,312-318 | checker-lock.md:102 | 仅首峰和整格中心，缺多支撑候选、并列及回退判法 |
| field / cc_struct_tpfa/1/original / peak_y | UNVERIFIED | solvers/struct_thermal/src/product.cpp:127-138,312-318 | checker-lock.md:102 | 仅首峰和整格中心，缺多支撑候选、并列及回退判法 |
| field / cc_struct_tpfa/1/original / peak_z | UNVERIFIED | solvers/struct_thermal/src/product.cpp:127-138,312-318 | checker-lock.md:102 | 仅首峰和整格中心，缺多支撑候选、并列及回退判法 |
| field / cc_struct_tpfa/1/original / probe | UNVERIFIED | solvers/struct_thermal/src/product.cpp:168-172 | checker-lock.md:102 | 半开区间定位且检查片盒，移出返回POINT_MISSING，缺异侧及多支撑判定 |
| field / cc_struct_tpfa/1/original / support | UNVERIFIED | solvers/struct_thermal/src/product.cpp:157-184 | checker-lock.md:102 | 非空不交盒，缺实际支撑体积核对 |
| global_abs / cc_struct_tpfa/1/physical / package | CONFLICT | solvers/struct_thermal/src/audit.cpp:51-59,126-132 | checker-lock.md:24 | 合同直接减整包输入，代码分两门，误差可同向叠加 |
| iterations / cc_struct_tpfa/1/anisotropy / growth | CONFLICT | solvers/struct_thermal/tests/test_thermal.cpp:283-310,410-411 | checker-lock.md:67 | 代码用扫描中最小值，缺合同事前固定基准 |
| iterations / cc_struct_tpfa/1/aspect / growth | CONFLICT | solvers/struct_thermal/tests/test_thermal.cpp:283-310,410-411 | checker-lock.md:67 | 代码用扫描中最小值，缺合同事前固定基准 |
| line_reference / cc_struct_tpfa/1/local / +45 | UNVERIFIED | None | checker-lock.md:70 | 代码无实现，条文仅见 checker-lock.md:70，缺local/+45判据（local/+45），条文见 checker-lock.md:70 |
| line_reference / cc_struct_tpfa/1/local / -45 | UNVERIFIED | None | checker-lock.md:70 | 代码无实现，条文仅见 checker-lock.md:70，缺local/-45判据（local/-45），条文见 checker-lock.md:70 |
| line_reference / cc_struct_tpfa/1/local / gap | UNVERIFIED | None | checker-lock.md:70 | 代码无实现，条文仅见 checker-lock.md:70，缺local/gap判据（local/gap），条文见 checker-lock.md:70 |
| line_reference / cc_struct_tpfa/1/local / horizontal | UNVERIFIED | None | checker-lock.md:70 | 代码无实现，条文仅见 checker-lock.md:70，缺local/horizontal判据（local/horizontal），条文见 checker-lock.md:70 |
| line_reference / cc_struct_tpfa/1/local / island | UNVERIFIED | None | checker-lock.md:70 | 代码无实现，条文仅见 checker-lock.md:70，缺local/island判据（local/island），条文见 checker-lock.md:70 |
| line_reference / cc_struct_tpfa/1/local / vertical | UNVERIFIED | None | checker-lock.md:70 | 代码无实现，条文仅见 checker-lock.md:70，缺local/vertical判据（local/vertical），条文见 checker-lock.md:70 |
| line_reference / cc_struct_tpfa/1/local / via | UNVERIFIED | None | checker-lock.md:70 | 代码无实现，条文仅见 checker-lock.md:70，缺local/via判据（local/via），条文见 checker-lock.md:70 |
| load_moment / cc_struct_tpfa/1/background / x | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺background范围的load_moment独立判据，不能套用单源样例 |
| load_moment / cc_struct_tpfa/1/background / y | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺background范围的load_moment独立判据，不能套用单源样例 |
| load_moment / cc_struct_tpfa/1/background / z | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺background范围的load_moment独立判据，不能套用单源样例 |
| load_moment / cc_struct_tpfa/1/die / x | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺die范围的load_moment独立判据，不能套用单源样例 |
| load_moment / cc_struct_tpfa/1/die / y | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺die范围的load_moment独立判据，不能套用单源样例 |
| load_moment / cc_struct_tpfa/1/die / z | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺die范围的load_moment独立判据，不能套用单源样例 |
| load_moment / cc_struct_tpfa/1/package / x | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺package范围的load_moment独立判据，不能套用单源样例 |
| load_moment / cc_struct_tpfa/1/package / y | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺package范围的load_moment独立判据，不能套用单源样例 |
| load_moment / cc_struct_tpfa/1/package / z | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺package范围的load_moment独立判据，不能套用单源样例 |
| load_moment / cc_struct_tpfa/1/spot / x | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺spot范围的load_moment独立判据，不能套用单源样例 |
| load_moment / cc_struct_tpfa/1/spot / y | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺spot范围的load_moment独立判据，不能套用单源样例 |
| load_moment / cc_struct_tpfa/1/spot / z | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺spot范围的load_moment独立判据，不能套用单源样例 |
| mapping / cc_struct_tpfa/1/layout / connectivity | UNVERIFIED | None | checker-lock.md:63 | 代码无实现，条文仅见 checker-lock.md:63，缺layout/connectivity判据（layout/connectivity），条文见 checker-lock.md:63 |
| mapping / cc_struct_tpfa/1/layout / via | UNVERIFIED | None | checker-lock.md:62 | 代码无实现，条文仅见 checker-lock.md:62，缺layout/via判据（layout/via），条文见 checker-lock.md:62 |
| moment / cc_struct_tpfa/1/background / x | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺background范围的moment独立判据，不能套用单源样例 |
| moment / cc_struct_tpfa/1/background / y | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺background范围的moment独立判据，不能套用单源样例 |
| moment / cc_struct_tpfa/1/background / z | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺background范围的moment独立判据，不能套用单源样例 |
| moment / cc_struct_tpfa/1/die / x | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺die范围的moment独立判据，不能套用单源样例 |
| moment / cc_struct_tpfa/1/die / y | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺die范围的moment独立判据，不能套用单源样例 |
| moment / cc_struct_tpfa/1/die / z | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺die范围的moment独立判据，不能套用单源样例 |
| moment / cc_struct_tpfa/1/package / x | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺package范围的moment独立判据，不能套用单源样例 |
| moment / cc_struct_tpfa/1/package / y | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺package范围的moment独立判据，不能套用单源样例 |
| moment / cc_struct_tpfa/1/package / z | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺package范围的moment独立判据，不能套用单源样例 |
| moment / cc_struct_tpfa/1/spot / x | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺spot范围的moment独立判据，不能套用单源样例 |
| moment / cc_struct_tpfa/1/spot / y | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺spot范围的moment独立判据，不能套用单源样例 |
| moment / cc_struct_tpfa/1/spot / z | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺spot范围的moment独立判据，不能套用单源样例 |
| peak_risk / cc_struct_tpfa/1/die / position | UNVERIFIED | solvers/struct_thermal/src/product.cpp:321-361 | checker-lock.md:69 | 代码无细化风险判据，仅改版比较，条文仅见 checker-lock.md:69 |
| peak_risk / cc_struct_tpfa/1/die / temperature | UNVERIFIED | solvers/struct_thermal/src/product.cpp:321-361 | checker-lock.md:69 | 代码无细化风险判据，仅改版比较，条文仅见 checker-lock.md:69 |
| performance / cc_struct_tpfa/1/demo / speed | UNVERIFIED | None | checker-lock.md:112 | 代码无实现，缺该范围的独立检查（demo/speed），条文见 checker-lock.md:112 |
| power / cc_struct_tpfa/1/background / W | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺background范围的power独立判据，不能套用单源样例 |
| power / cc_struct_tpfa/1/die / W | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺die范围的power独立判据，不能套用单源样例 |
| power / cc_struct_tpfa/1/spot / W | UNVERIFIED | solvers/struct_thermal/src/audit.cpp:10-59 | checker-lock.md:101 | 有逐源交体积分，缺spot范围的power独立判据，不能套用单源样例 |
| remainder / cc_struct_tpfa/1/die / background | UNVERIFIED | solvers/struct_thermal/src/thermal.cpp:48-61 | checker-lock.md:32 | 只核输入源非负、密度有效，缺逐片扣斑、拒绝界和尾差处理 |
| temperature / cc_struct_tpfa/1/outlet / absolute_K | UNVERIFIED | solvers/struct_thermal/src/product.cpp:306-310 | checker-lock.md:102 | 仅恢复正有限绝对K，缺摄氏与环境温升转换 |
| temperature / cc_struct_tpfa/1/outlet / missing | UNVERIFIED | None | checker-lock.md:102 | 代码无实现，缺该范围的独立检查（outlet/missing），条文见 checker-lock.md:102 |
| temperature / cc_struct_tpfa/1/outlet / native | UNVERIFIED | None | checker-lock.md:102 | 代码无实现，缺该范围的独立检查（outlet/native），条文见 checker-lock.md:102 |
| temperature / cc_struct_tpfa/1/outlet / summary | UNVERIFIED | None | checker-lock.md:102 | 代码无实现，缺该范围的独立检查（outlet/summary），条文见 checker-lock.md:102 |
| vv_cg / cc_struct_tpfa/1/aux / solver | UNVERIFIED | None | missing | 指定提交无该验证脚本检查，不能用外部脚本代填 |
| vv_input / cc_struct_tpfa/1/aux / json | UNVERIFIED | None | missing | 指定提交无该验证脚本检查，不能用外部脚本代填 |
| vv_ledger / cc_struct_tpfa/1/aux / heat_in | UNVERIFIED | None | missing | 指定提交无该验证脚本检查，不能用外部脚本代填 |
| vv_ledger / cc_struct_tpfa/1/aux / heat_out | UNVERIFIED | None | missing | 指定提交无该验证脚本检查，不能用外部脚本代填 |
| vv_ledger / cc_struct_tpfa/1/aux / source_power | UNVERIFIED | None | missing | 指定提交无该验证脚本检查，不能用外部脚本代填 |
| vv_recompute / cc_struct_tpfa/1/aux / die | UNVERIFIED | None | missing | 指定提交无该验证脚本检查，不能用外部脚本代填 |
| vv_tie / cc_struct_tpfa/1/aux / die | UNVERIFIED | None | missing | 指定提交无该验证脚本检查，不能用外部脚本代填 |
| wiener / cc_struct_tpfa/1/cell/eigen1 / lower | UNVERIFIED | None | checker-lock.md:61 | 代码无实现，条文仅见 checker-lock.md:61，缺eigen1/lower判据（eigen1/lower），条文见 checker-lock.md:61 |
| wiener / cc_struct_tpfa/1/cell/eigen1 / upper | UNVERIFIED | None | checker-lock.md:61 | 代码无实现，条文仅见 checker-lock.md:61，缺eigen1/upper判据（eigen1/upper），条文见 checker-lock.md:61 |
| wiener / cc_struct_tpfa/1/cell/eigen2 / lower | UNVERIFIED | None | checker-lock.md:61 | 代码无实现，条文仅见 checker-lock.md:61，缺eigen2/lower判据（eigen2/lower），条文见 checker-lock.md:61 |
| wiener / cc_struct_tpfa/1/cell/eigen2 / upper | UNVERIFIED | None | checker-lock.md:61 | 代码无实现，条文仅见 checker-lock.md:61，缺eigen2/upper判据（eigen2/upper），条文见 checker-lock.md:61 |
| wiener / cc_struct_tpfa/1/cell/eigen3 / lower | UNVERIFIED | None | checker-lock.md:61 | 代码无实现，条文仅见 checker-lock.md:61，缺eigen3/lower判据（eigen3/lower），条文见 checker-lock.md:61 |
| wiener / cc_struct_tpfa/1/cell/eigen3 / upper | UNVERIFIED | None | checker-lock.md:61 | 代码无实现，条文仅见 checker-lock.md:61，缺eigen3/upper判据（eigen3/upper），条文见 checker-lock.md:61 |

Rows marked VERIFIED by that source still require independent verification and method dual signatures of the same SHA-256; this inventory does not promote them.

Source: `screen-checks-hmm.json`, SHA-256 `e014fd5753cc87ce44fed7736dc09fdbaee22ca8dab5faf3d75cd574fb3f44f3`; source commit `b816c3afccc27b9d5f6a6377c361361d16cbc122`; capability UNVERIFIED.

| Check / scope / component | Status | Code provenance | Contract provenance | Missing evidence / conflict |
|---|---|---|---|---|
| adiabatic_abs / fvm_hmm_face/1/physical / xmax | UNVERIFIED | solvers/fvm/tests/test_fvm_thermal.cpp:157-160 | checker-lock.md:25 | 仅逐面绝热断言≤1e-12 W，无xmax侧合计绝对门，条文仅见 checker-lock.md:25 |
| adiabatic_abs / fvm_hmm_face/1/physical / xmin | UNVERIFIED | solvers/fvm/tests/test_fvm_thermal.cpp:157-160 | checker-lock.md:25 | 仅逐面绝热断言≤1e-12 W，无xmin侧合计绝对门，条文仅见 checker-lock.md:25 |
| adiabatic_abs / fvm_hmm_face/1/physical / ymax | UNVERIFIED | solvers/fvm/tests/test_fvm_thermal.cpp:157-160 | checker-lock.md:25 | 仅逐面绝热断言≤1e-12 W，无ymax侧合计绝对门，条文仅见 checker-lock.md:25 |
| adiabatic_abs / fvm_hmm_face/1/physical / ymin | UNVERIFIED | solvers/fvm/tests/test_fvm_thermal.cpp:157-160 | checker-lock.md:25 | 仅逐面绝热断言≤1e-12 W，无ymin侧合计绝对门，条文仅见 checker-lock.md:25 |
| binding / fvm_hmm_face/1/method / lock | UNVERIFIED | None | checker-lock.md:52 | 缺 lock 的完整筛查绑定与拒绝分支（method/lock），条文见 checker-lock.md:78 |
| binding / fvm_hmm_face/1/method / method | UNVERIFIED | None | checker-lock.md:78 | 缺 method 的完整筛查绑定与拒绝分支（method/method），条文见 checker-lock.md:78 |
| binding / fvm_hmm_face/1/method / operator | UNVERIFIED | solvers/fvm/src/thermal.cpp:296-350,408-425 | checker-lock.md:78 | 原行补偿重算，未查改源后的绑定 |
| binding / fvm_hmm_face/1/method / preview | UNVERIFIED | None | checker-lock.md:78 | 缺 preview 的完整筛查绑定与拒绝分支（method/preview），条文见 checker-lock.md:78 |
| binding / fvm_hmm_face/1/method / sources | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:78 | 按选中CV累加，未查重复源或两类矩 |
| capacity / fvm_hmm_face/1/method / cells | UNVERIFIED | None | contract-draft.md:106-109,178 | 无53000格预留及能力检查 |
| face / fvm_hmm_face/1/original / hi | UNVERIFIED | solvers/fvm/src/thermal.cpp:678-699 | checker-lock.md:34 | 高侧独算后只核相对跳差，无高侧独立误差门 |
| face / fvm_hmm_face/1/original / jump | UNVERIFIED | solvers/fvm/tests/test_fvm_thermal.cpp:57-64 | checker-lock.md:34 | 仅归一化跳差≤1e-9，缺W绝对跳差门 |
| field / fvm_hmm_face/1/original / candidates | UNVERIFIED | None | checker-lock.md:102 | 代码无实现，缺该范围的独立检查（original/candidates），条文见 checker-lock.md:102 |
| field / fvm_hmm_face/1/original / mean | UNVERIFIED | None | checker-lock.md:102 | 代码无实现，缺该范围的独立检查（original/mean），条文见 checker-lock.md:102 |
| field / fvm_hmm_face/1/original / outside_spot | UNVERIFIED | None | checker-lock.md:102 | 代码无实现，缺该范围的独立检查（original/outside_spot），条文见 checker-lock.md:102 |
| field / fvm_hmm_face/1/original / peak | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:1212-1214,1335-1337 | checker-lock.md:102 | 仅全域最大，缺逐片读出 |
| field / fvm_hmm_face/1/original / peak_x | UNVERIFIED | None | checker-lock.md:102 | 代码无实现，缺该范围的独立检查（original/peak_x），条文见 checker-lock.md:102 |
| field / fvm_hmm_face/1/original / peak_y | UNVERIFIED | None | checker-lock.md:102 | 代码无实现，缺该范围的独立检查（original/peak_y），条文见 checker-lock.md:102 |
| field / fvm_hmm_face/1/original / peak_z | UNVERIFIED | None | checker-lock.md:102 | 代码无实现，缺该范围的独立检查（original/peak_z），条文见 checker-lock.md:102 |
| field / fvm_hmm_face/1/original / probe | UNVERIFIED | None | checker-lock.md:102 | 代码无实现，缺该范围的独立检查（original/probe），条文见 checker-lock.md:102 |
| field / fvm_hmm_face/1/original / support | UNVERIFIED | None | checker-lock.md:102 | 代码无实现，缺该范围的独立检查（original/support），条文见 checker-lock.md:102 |
| global_abs / fvm_hmm_face/1/physical / package | UNVERIFIED | solvers/fvm/src/thermal.cpp:702-738 | checker-lock.md:24 | 仅有符号分账及相对不平衡，无整包瓦数绝对门 |
| load_moment / fvm_hmm_face/1/background / x | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺background的load_moment判据 |
| load_moment / fvm_hmm_face/1/background / y | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺background的load_moment判据 |
| load_moment / fvm_hmm_face/1/background / z | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺background的load_moment判据 |
| load_moment / fvm_hmm_face/1/die / x | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺die的load_moment判据 |
| load_moment / fvm_hmm_face/1/die / y | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺die的load_moment判据 |
| load_moment / fvm_hmm_face/1/die / z | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺die的load_moment判据 |
| load_moment / fvm_hmm_face/1/package / x | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺package的load_moment判据 |
| load_moment / fvm_hmm_face/1/package / y | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺package的load_moment判据 |
| load_moment / fvm_hmm_face/1/package / z | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺package的load_moment判据 |
| load_moment / fvm_hmm_face/1/projection / x | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺projection的load_moment判据 |
| load_moment / fvm_hmm_face/1/projection / y | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺projection的load_moment判据 |
| load_moment / fvm_hmm_face/1/projection / z | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺projection的load_moment判据 |
| load_moment / fvm_hmm_face/1/spot / x | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺spot的load_moment判据 |
| load_moment / fvm_hmm_face/1/spot / y | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺spot的load_moment判据 |
| load_moment / fvm_hmm_face/1/spot / z | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺spot的load_moment判据 |
| max_cell_abs / fvm_hmm_face/1/physical / all | UNVERIFIED | solvers/fvm/src/thermal.cpp:707-717 | checker-lock.md:23 | 只见相对单元门，缺瓦数绝对门 |
| moment / fvm_hmm_face/1/background / x | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺background的moment判据 |
| moment / fvm_hmm_face/1/background / y | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺background的moment判据 |
| moment / fvm_hmm_face/1/background / z | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺background的moment判据 |
| moment / fvm_hmm_face/1/die / x | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺die的moment判据 |
| moment / fvm_hmm_face/1/die / y | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺die的moment判据 |
| moment / fvm_hmm_face/1/die / z | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺die的moment判据 |
| moment / fvm_hmm_face/1/package / x | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺package的moment判据 |
| moment / fvm_hmm_face/1/package / y | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺package的moment判据 |
| moment / fvm_hmm_face/1/package / z | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺package的moment判据 |
| moment / fvm_hmm_face/1/projection / x | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺projection的moment判据 |
| moment / fvm_hmm_face/1/projection / y | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺projection的moment判据 |
| moment / fvm_hmm_face/1/projection / z | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺projection的moment判据 |
| moment / fvm_hmm_face/1/spot / x | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺spot的moment判据 |
| moment / fvm_hmm_face/1/spot / y | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺spot的moment判据 |
| moment / fvm_hmm_face/1/spot / z | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺spot的moment判据 |
| original_relative / fvm_hmm_face/1/equation / nonzero | CONFLICT | tests/solve/test_fvm_thermal_floor.cpp:23,333-396 | checker-lock.md:22 | 测试更严，生产按实际配置，缺独立3e-10门 |
| peak_risk / fvm_hmm_face/1/die / position | UNVERIFIED | None | checker-lock.md:69 | 代码无实现，条文仅见 checker-lock.md:69，缺die/position判据（die/position），条文见 checker-lock.md:69 |
| peak_risk / fvm_hmm_face/1/die / temperature | UNVERIFIED | None | checker-lock.md:69 | 代码无实现，条文仅见 checker-lock.md:69，缺die/temperature判据（die/temperature），条文见 checker-lock.md:69 |
| power / fvm_hmm_face/1/background / W | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺background的power判据 |
| power / fvm_hmm_face/1/die / W | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺die的power判据 |
| power / fvm_hmm_face/1/package / W | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺package的power判据 |
| power / fvm_hmm_face/1/projection / W | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺projection的power判据 |
| power / fvm_hmm_face/1/spot / W | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:101 | 仅按选中CV体积算密度并累加，缺spot的power判据 |
| recovery / fvm_hmm_face/1/original / elimination | UNVERIFIED | solvers/fvm/src/thermal.cpp:296-350 | checker-lock.md:102 | 有自由列装配和边界项，缺消元逐项独立比较门 |
| remainder / fvm_hmm_face/1/die / background | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:195-204 | checker-lock.md:32 | 仅按选中CV体积算密度并累加，缺die的remainder判据 |
| temperature / fvm_hmm_face/1/outlet / absolute_K | UNVERIFIED | solvers/fvm/src/thermal.cpp:656-677 | checker-lock.md:102 | 仅恢复绝对温度，缺环境温升及摄氏转换 |
| temperature / fvm_hmm_face/1/outlet / missing | UNVERIFIED | solvers/fvm/src/thermal.cpp:181-192 | checker-lock.md:102 | 内部参考可按面积或固定格体积选取，未见读出REFERENCE_MISSING |
| temperature / fvm_hmm_face/1/outlet / native | UNVERIFIED | apps/chipcae-solve/src/fvm_pipeline.cpp:390-395 | checker-lock.md:102 | 只见相对T_ref的力学温差，缺出口datum换算 |
| temperature / fvm_hmm_face/1/outlet / summary | UNVERIFIED | None | checker-lock.md:102 | 代码无实现，缺该范围的独立检查（outlet/summary），条文见 checker-lock.md:102 |
| vv_cg / fvm_hmm_face/1/aux / solver | UNVERIFIED | None | missing | 指定提交无该验证脚本检查，不能用外部脚本代填 |
| vv_input / fvm_hmm_face/1/aux / json | UNVERIFIED | None | missing | 指定提交无该验证脚本检查，不能用外部脚本代填 |
| vv_ledger / fvm_hmm_face/1/aux / heat_in | UNVERIFIED | None | missing | 指定提交无该验证脚本检查，不能用外部脚本代填 |
| vv_ledger / fvm_hmm_face/1/aux / heat_out | UNVERIFIED | None | missing | 指定提交无该验证脚本检查，不能用外部脚本代填 |
| vv_ledger / fvm_hmm_face/1/aux / source_power | UNVERIFIED | None | missing | 指定提交无该验证脚本检查，不能用外部脚本代填 |
| vv_recompute / fvm_hmm_face/1/aux / die | UNVERIFIED | None | missing | 指定提交无该验证脚本检查，不能用外部脚本代填 |
| vv_tie / fvm_hmm_face/1/aux / die | UNVERIFIED | None | missing | 指定提交无该验证脚本检查，不能用外部脚本代填 |

Rows marked VERIFIED by that source still require independent verification and method dual signatures of the same SHA-256; this inventory does not promote them.
