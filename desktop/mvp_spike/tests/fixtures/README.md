此目录只有 synthetic 合成夹具。网格为 2×1×1，两个不相交的单 cell die，温度手填 301/302 K；不代表求解结果或真实工程签认。

legacy 文件使用现有 `cc_struct_tpfa/1-K-v2` 头和旧三元组、温度后 EOF，即定稿所谓 v1/legacy 结果路径，不接受另造的 v1 magic。explicit6 文件保持几何、温度与总功率，三元组为零，温度后增加 bc6/1。两个 synthetic 源分别为体源 1 W 和 xmax 面源 2 W。源和 host ID 仅属于此合成数据，不映射或猜测真实 RB1 ID。

测试中的写回器仅用于验证 17 位文本往返；生产代码只有解码与分类。负例由测试内具名修改生成，不覆盖任何既有 fixture、golden 或阈值。
