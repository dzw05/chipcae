# 结构化铜走线映射 v1

启用 `CHIPCAE_ENABLE_ECAD`，链接 `chipcae_mesh_background`，包含
`chipcae/mesh/background/trace_mapping.hpp`。入口为
`chipcae::mesh::trace::map_traces`，返回 `mesh::Expected<Mapping>`。

## 输入及边界

- 复用 [ODB++ 与 IPC-2581 导入](../../docs/geometry/odbpp-import.md) 的
  `load_stack`、`read_polyset` 产物。传入原始版图字节、按材料 ID 索引的正标量导热率
  （W/(m·K)）及三个严格递增的格面坐标数组（m）。层从 z=0 向正方向累加，
  z 格须在叠层内，可跨层。调用方指定矩形求解域，层基体覆盖整个矩形。
  板外轮廓、芯片替换、区域材料及热源由上层处理。
- 同一图形内部按 NonZero 规则处理重叠和反绕孔。铜面开缝用实际负环或分离多边形。
  导入的竖向过孔层已含截面，端点焊盘使用实际平面图形。不要再补一遍通孔。
  缺少截面的纯分数输入无法判定连通，返回错误。
- 额外 `Column` 的起止层名均包含在实体内，可逆序。截面使用同一 DBU，
  每个 `Column` 为一个独立填充集合。焊球可用一系列不同层段的截面表达。
  体积以输入棱柱为准。每层支持一种夹杂材料，与已有铜图形重叠时取并集，
  材料冲突报错。导入的阻焊开窗按填充材料计算，单独处理，不算铜。
- 原图为目录时，调用方提供确定顺序、含文件名及字节边界的归档。
  检查导入报告中的未解析项。哈希只标识传入字节，不证明导入完整性。

## 逐格算法

投影前仅在计算副本上吸附格线。令 ε 为输入类型 `Real` 的机器 epsilon。
在舍入到最近值时，单次相对舍入量约为 ε/2。对 x、y，用格线米值除以 DBU
得到 q，两次输入舍入加一次除法取预算 `2 ε |q|`。仅当预算小于半个 DBU 且
最近整数在预算内时才吸附。对 z，取最近的累计层顶 H（第 n 层，n 从 1 起）。
厚度均为正，n 个厚度输入、n−1 次累加和格线输入的舍入预算取
`(n+1) ε H`，仅在此范围内吸附。吸附后仍须严格递增，合并格面会报错。
覆盖率和层交叠权重用吸附后的坐标，体积按原求解格体积乘以权重和覆盖率计算。
扫掠中任何正长度空隙仍阻断直通。

按 z 实交厚度和 y 包围盒筛选环。在 DBU 坐标中复用列参考实现的四半平面裁剪。
对两个投影方向分别按顶点和边交点分段。每段内边序固定，区间高度为仿射函数，
用梯形公式精确积分。各层独立维护绕数，并集只计一次。面内直通比例为整条线均
被覆盖的横截面宽度占比。厚向直通比例为所有相交层的金属截面公共面积占比。
点接触或边接触没有正截面。裁剪与扫掠的插值按所用轴从小到大取端点，
命中端点时直接用端点值，绕数仍按原有向边计算。

令 εw 为 `long double` 的机器 epsilon。单位格内，四次裁剪和一次扫掠插值
各按六次算术操作估计，连同平均和积分，取 `32 εw` 作为直通截面分辨下限。
这是局部舍入预算，不保证任意复杂多边形的累计误差上界。面内直通占比和
厚向公共占比不超过该值时，直通面积、相应贯通位和直通并联贡献一并清零，
总铜量仍计入混合。比较已积分的铜占比和最大面内直通占比时，各预留
两个 εw，即差值大于 `4 εw` 才置 `unconfirmed`。

对单层铜占比 f、直通占比 c、基体与金属导热率 b 和 m，面内使用
`c m + (1-c)^2 / ((1-f)/b + (f-c)/m)`，零余量时省略第二项。
各层面内按厚度加权并联。厚向公共截面的各层金属先串联，再与其余体积的
串联等效并联。每格检查全体相的 Wiener 界。`scalar` 选择各相串联下界，
会丢失方向增益。`inplane2_kz` 返回 `UNSUPPORTED`。

## 交接给 cc_struct_tpfa/1

`raw_sha256` 为原图 SHA-256。`layout_signature` 绑定来源与规范几何，
`material_signature` 绑定版图、相参数、等效方法与材料表，
`projection_signature` 绑定输入格线的原始浮点位、格索引及诊断量。
`projection.grid` 和求解器文件也保留原坐标。两个网格即使吸附后相同，
原格线不同仍有不同的投影签名。复用时核对总签名 `signature`。
索引按 `(i*ny+j)*nz+k`，与旧 Morton 列编号不同。以下假定已引入求解器的
`Problem` 和 `Tensor`，`m` 是映射成功的结果。

```cpp
Problem problem;
problem.x = m.projection.grid.x;
problem.y = m.projection.grid.y;
problem.z = m.projection.grid.z;
problem.material = m.projection.material;
for (const auto& k : m.materials)
    problem.materials.push_back({m.kind == trace::Kind::scalar ? Tensor::scalar : Tensor::diag3, k});
```

使用前展示 `direction_warning()`，核对 `direction_count` 及逐格 `direction`。斜向铜环触及的格标
**方向性未表达、需局部精算或升级**，diag3 无法表达横向耦合。
`through` 只证明格内直通截面。`unconfirmed` 表示剩余铜的曲折路径未确认。
单格等效不能恢复跨格接触位置，开缝、相邻错位过孔和热点应局部细化复核。

## 结构化网格的局部复核

包含 `chipcae/mesh/background/trace_analysis.hpp`。下例的前七个参数与
`map_traces` 相同。返回 `mesh::Expected<trace::Analysis>`，失败时读取
`error().reason`，不要消费部分结果。

```cpp
auto result = trace::analyze_traces(stack, polyset, columns, conductivity, grid,
                                    trace::Kind::diag3, raw_layout, true);
if (!result)
    return result.error();
const auto& a = result.value();
const auto& m = a.mapping;
for (std::size_t c = 0; c < a.refinement.size(); ++c) {
    const auto r = a.refinement[c];
    if (r.axes || m.projection.direction[c])
        request_local_review(c, r.axes, r.level); // 由调用方处理
}
```

- `refinement[c].axes` 非零时，`warning()` 返回**需局部细化或局部精算**。位 1、2 分别指
  扫描线沿 x、y 遇到间断。区域是格号 c 对应的六个格面围成的盒子。
  同格不同层、不同缝按位合并，级别取最大值。方向告警独立保留。
  N1 使用全域共形网格，调用方可重建轴并重新投影，或提取带周边区域的局部模型。
- 在每层并集内，取扫描线上两段铜之间的正长度空隙。跨一个格面时，按同层
  相邻格面对的两段余隙之和估计，只标有余隙的一侧或两侧。此项仅用来告警。
  平行线间距与断缝可能有相同几何，两侧余隙也可能横向错位，因此允许多标。
  连续斜带的外缘不参与跨面配对。已经隔着完整空格的两段铜不再跨格搜索。
  无标记不证明全局连通，斜向断带、弯折、盲端和错位接触仍应检查
  `direction`、`unconfirmed` 与原版图。
- 缝宽 g 和较大面内格宽 H 均用 m。建议级别
  `L = max(1, ceil(log2(4 H / g)))`，按每级 x、y 各二分，目标在缝宽内放下
  至少四格。斜边采用扫描分段中点的宽度估计。0 表示无缝隙建议，超过 31 级用
  255 表示直接局部精算。先核算网格预算，过大时改用局部模型。
  此处不分配细网格。级别是几何估计，决策敏感量应再做网格收敛检查。

### 可选面间热阻修正

末参 `strip_correction` 默认关闭，关闭时保持原材料和签名。开启仅接受
`diag3`，材料签名加入 `strip-resistance/1`。在发现格内间断的轴向上，
对没有平面斜向告警的层，按扫描分段把相对两面之间的热阻串并联。
令 w 为分段占横截面的比例，u 为线上金属长度比例，采用

```text
k_strip = Σ w / ((1-u)/b + u/m)
R_faces = D / (A k_strip)
```

D 为两面距离，A 为截面积。纯基体带也计入。只要 u 小于 1，就保留对应
介质段的热阻。各层按厚度并联，结果写入对应的对角分量，N1 仍按两侧半格
热阻之和算内部面导通。没有新增三维走线格或额外的面接触热阻。
铜量、直通位和 kz 沿用原算法。仅跨格面配对得到的告警不触发修正。
该近似忽略条带间横向扩散，热点和绕流可能仍有较大误差，保留升级标记。

### 斜向候选的边界

`diag3` 分析时可从 `a.candidates` 按升序格号取候选
`{xx, xy, yy, kz}`，yx 等于 xy。每格至多一项。剔除裁剪生成的格面边，
用物理坐标计算层内边的单位切向 t。部分覆盖的斜向层只有在内部界面平行
且切向有两个非零分量时才提供层合估计。相反绕向不影响结果。
取 `p=(1-f)b+fm`、`s=1/((1-f)/b+f/m)`，用
`K = s I + (p-s) t tᵀ` 旋转并、串联主值。各层面内矩阵按厚度加权，
非斜层沿用其对角分量，kz 沿用原厚向等效。没有可辨认的斜层、界面冲突
或矩阵未通过正定检查时不生成候选。候选缺失不能解释为 xy 必然为零。

**候选不进入 v1 材料表、文件或 TPFA 算子**。`Kind::inplane2_kz`
仍返回 `UNSUPPORTED`。候选只用于给定梯度的 `q = -K grad(T)` 对照。
它不能证明铜贯通，也不能替代能表示横向耦合的离散求解。

## 文件接口

### N1 求解输入的映射部分

`write_n1_mapping(std::ostream&, const Mapping&)` 从文件起始写到最后一个
方向位，直接对应 `solve/struct-thermal-n1` 的 `struct_thermal solve`。
采用 ASCII 空白分隔、十进制、点号小数点、双精度往返精度。无行首标签或
额外文件头。以下按读取顺序列出 `cc_struct_tpfa/1` 字段。

| 顺序 | 内容 | 约束 |
|---|---|---|
| 1 | nx ny nz | 三个正的格数，N 为三者乘积 |
| 2 | x、y、z 格面数组 | 分别有 nx+1、ny+1、nz+1 个有限严格递增数，单位 m |
| 3 | kind M | kind 只取 scalar 或 diag3，M 是材料条目数 |
| 4 | M 组 kx ky kz | 正有限值，单位 W/(m·K)，scalar 三项重复 |
| 5 | N 个材料 ID | 零起始，小于 M，顺序为 c=(i×ny+j)×nz+k |
| 6 | direction_count | 后续方向位之和 |
| 7 | N 个 direction | 同一格序，每格 0 或 1 |

调用方提供边界、热源和芯片报告区。紧接第 7 项追加底温 K、环境温度 K、
换热系数 W/(m²·K)，然后是热源数及各源的三维下界、上界（m）和总功率（W），
最后是芯片数及各芯片的名称、三维格号下界、上界（半开）和区内报告格号 c。
以下示例为合成的 1×1×1 m³ 格，实际使用时应替换后缀并核对求解器的规模限制。

```cpp
std::ofstream out("case.in");
if (auto ok = trace::write_n1_mapping(out, m); !ok)
    return ok.error();
out << "300 300 20\n1 0 0 0 1 1 1 1\n1 A 0 0 0 1 1 1 0\n";
out.close(); // 调用方检查流状态
```

### 带诊断的映射归档 trace_field/1

单独用 `write_field(out, a)` 写归档，用 `read_field(in)` 取
`Expected<trace::Field>`。前七项与上表完全一致。其后接
`trace_field/1 cc_struct_tpfa/1 strip_correction signature`，其中开关为 0 或 1，
签名是 Mapping 的 64 位小写十六进制总签名，用于核对来源，未覆盖额外诊断字段。
再按相同格序写 N 组 `through unconfirmed axes level`，只允许空白尾部。
through 是 x、y、z 位掩码 1、2、4，unconfirmed 为 0 或 1。
归档用于保留诊断和组装 C++ Problem，不能直接传给需要边界后缀的 CLI。
读写均返回 Expected，错误路径为 `trace_field`。任一失败均丢弃该次输出。

## 合成对照

金属与基体分别为 100 和 1 W/(m·K)，正方形单位厚度，左右温差 1 K，
上下绝热。沿用 `trace_mapping_reference` 两条各占宽度 20% 的线，
中间断开长度 20%。独立逐线有限体积 160×160 得 0.277714683392 K/W，
以下为相对此参考的误差。80×80 参考为 0.278600469798 K/W。

| 网格与方法 | 热阻 K/W | 相对误差 |
|---|---:|---:|
| 原单格 | 0.683200 | +146.01% |
| 单格条带修正 | 0.396341 | +42.72% |
| 20×20 | 0.286537 | +3.18% |
| 建议 5 级，32×32 | 0.284079 | +2.29% |

单格修正可手算为 `1/(0.4/(0.2+0.8/100)+0.6)`。细化后重新投影，
格面位置会影响结果，误差没有单调保证。上述误差仅适用于该试块。

斜带占比 0.19，施加相同的面内温度梯度 (1,0) K/m。两方向 v1 的
qy 均为 0。候选主值为 19.81 和 1/0.8119 W/(m·K)，+45°、−45° 的
qy 分别为 −9.28916、+9.28916 W/m²。横流对照是局部本构试验，
不使用上下绝热的试块热阻来推断横流。
