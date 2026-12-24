# Trace evidence 文件读回

`chipcae::coupling::read_trace_evidence(evidence, {nx, ny, nz})` 读取
`chipcae.screen-trace-evidence/1` 的 `evidence.json` 和十一个二进制数组。
开启 `CHIPCAE_ENABLE_JSONCONS` 后，耦合工程提供 `chipcae::trace_reader`。
独立热核工程用 `CHIPCAE_ENABLE_TRACE_READER=ON` 开启同一目标及回归测试。
不修改 #572，也不改变原生 Mapping 路径。

六个单元字段只在读入边界执行一次：

```
native[(i*ny+j)*nz+k] = exported[(j*nx+i)*nz+k]
```

校验数组 rank、shape、dtype、C 序、声明 length、实际文件长度和完整读取；
轴长度与接收网格维数一致，坐标有限且严格递增。张量 shape 为 `[材料数,3]`，
层体积长度与 layers 元数据一致，材料 ID 必须落在张量表内。
二进制按声明的小端读取；轴和张量分量保持 xyz。错误抛出带字段上下文的
`std::runtime_error`，不返回部分数据。本接口不认证 evidence 的哈希签名。

调用热核时，把 conductivity 每三个值组成一个 Triple，使用 `Tensor::diag3`，
将 x/y/z、material、direction 直接交给 `mapped_problem`；direction_count
取非零 direction 的个数。fraction 等保留字段不作为热源。热源仍用物理 xyz 盒定义。
真实数据不随代码提交。回归只生成临时合成 7×4×3 网格，检查偏置铜带、六个字段、
真实求解热点，以及漏转/重复转坐标负例和 shape/dtype/order/length/截断拒绝。
