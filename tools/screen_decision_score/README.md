# 改版决策评分器验收测试（TEST-FIRST）

本提交只有验收测试、独立 CMake 注册及合成输入，没有评分实现。
运行简报中的叶目录 CMake/CTest 命令；测试通过私有 CLI 调用未来的 score.py。
所有期望来自简报规则；fixtures/expected.json 的三版计数事前手算。

阶段指标键固定为 mislocation、false_drop、missed_peak、reversal、unconfirmed、coverage。
每项分母固定为问题总数，比例为未约分的 num/N；thresholds 为 UNVERIFIED。
清单外 qid 去重后按 UTF-8 字节排序；身份不折叠大小写、空白或 Unicode。
错误应非零退出，stderr 包含输入文件名及字段路径，且不产生新输出文件。
资源字段要求有限非负浮点 wall_s 和正整数 peak_rss_bytes（进程峰值 RSS 字节）。

fixtures/generate.py 可确定性生成万题输入，不导入评分器、不计算黄金答案。
万题用例只记录耗时，不设性能门；不运行任何热解。
A10 文件目前尚未合入，后续实现须逐条核对。本轮不声称正式验卡通过。
