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

按 z 实交厚度和 y 包围盒筛选环。在 DBU 坐标中复用列参考实现的四半平面裁剪。
对两个投影方向分别按顶点和边交点分段。每段内边序固定，区间高度为仿射函数，
用梯形公式精确积分。各层独立维护绕数，并集只计一次。面内直通比例为整条线均
被覆盖的横截面宽度占比。厚向直通比例为所有相交层的金属截面公共面积占比。
点接触或边接触没有正截面。

对单层铜占比 f、直通占比 c、基体与金属导热率 b 和 m，面内使用
`c m + (1-c)^2 / ((1-f)/b + (f-c)/m)`，零余量时省略第二项。
各层面内按厚度加权并联。厚向公共截面的各层金属先串联，再与其余体积的
串联等效并联。每格检查全体相的 Wiener 界。`scalar` 选择各相串联下界，
会丢失方向增益。`inplane2_kz` 返回 `UNSUPPORTED`。

## 交接给 cc_struct_tpfa/1

`raw_sha256` 为原图 SHA-256。`layout_signature` 绑定来源与规范几何，
`material_signature` 绑定版图、相参数、等效方法与材料表，
`projection_signature` 记录坐标、格索引及诊断量。复用时核对总签名 `signature`。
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
