# RB1 恒等绑定生成器

启用 CHIPCAE_ENABLE_JSONCONS，目标 rb1_external_field_e2e，仅链接既有 external_field 库。
用法：`rb1_external_field_e2e thermal.json temperature.csv thermal_sha csv_sha NEW_OUTPUT_DIR [--drop-binding]`。
末项开关仅供缺绑定负例，删除 target_id=0 的绑定。失败非零退出，不发布输出目录。
输出目录必须不存在，兄弟 `.staging` 目录也必须不存在；验证成功后整体重命名发布。
BF1_RESULTS 设置时仅向其写 `<输出目录名>-summary.json`；网格、绑定和逐点结果留在输出目录。

## 字节格式 V1（供独立生成器复核）

全部文件 UTF-8（ASCII 子集）、LF 换行、无 BOM、最后一行有 LF，经典 C locale。
所有 ID 为从零起的无符号十进制整数，无前导零，无空白。
网格 mesh.hex8 第一行 `RB1_HEX8_V1 m`，第二行 `NODES N`。
随后每行 `node_id,x,y,z`；坐标为 C++ ostream scientific、setprecision(17)
（小数点后 17 位，有符号两位或更多位指数），保留 IEEE double 的负零。
节点按 x 最慢、z 最快的字典序，node_id=(i*(ny+1)+j)*(nz+1)+k。
再一行 `HEX8 E`，随后每行 `e,material_id,n0,n1,n2,n3,n4,n5,n6,n7`。
e=(i*ny+j)*nz+k，材料来自 material_ids[i][j][k]。
连通性相对单元下角的偏移依次为
000,100,110,010,001,101,111,011。

bindings.csv 首行 `target_id,source_cv_id,weight`。
每行按 target_id 递增，严格写 `e*8+q,e,1.00000000000000000`（实际为整数值，权重固定小数点后17位）。
积分点 q=4*qx+2*qy+qz，qx/qy/qz 各为0或1，对应负/正高斯根；
坐标逐轴为 midpoint(lo,hi) + sign * ((hi-lo)/2)/sqrt(3.0)，单位 m。
不做插值、最近点、平滑或温差变换。

thermal.json 与 temperature.csv 的受信 SHA 必须由调用方提供；生成前复核。
边界轴必须有限严格递增；三维数组形状必须分别等于轴长度减一；
reader 进一步核对 CSV 格心与相邻边界中点（绝对 1e-12 m）、cv_id、材料与温度等。
只有格心或缺轴会拒绝，绝不反推边界；需调用方提供同作业正式边界产物，当前不支持另一种网格输入格式。
网格与绑定 SHA 均对上述完整文件字节计算 SHA-256。
摘要含两源 SHA、目标网格 SHA、绑定 SHA、目标点数、覆盖/缺失/重复、温度范围和 cv27277 温度（夹具不存在则 null）。
独立复核清单必须另附生成器 Git 提交号；真实输入及网格不入仓库。

合成测试 coupling_rb1_binding 验证两次字节/SHA一致、错SHA、删绑定、格心轴拒绝；
测试只生成2×1×1非均匀网格，不含真实数据。
