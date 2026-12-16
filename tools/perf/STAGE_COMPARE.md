# 分段报告前后对照

`stage_profile.py` 负责执行计划和测量；`stage_compare.py` 只读取其公开的
`chipcae.stage_profile/0.1` 报告，汇总与比较已有指标，不新增测量或性能阈值。
只用 Python 标准库，支持直接执行和 `tools.perf.stage_compare` 包导入。

```bash
python3 tools/perf/stage_compare.py \
  --before before-1.json --before before-2.json \
  --after after-1.json --after after-2.json \
  --out results/compare.json --markdown results/compare.md
```

`--before`、`--after` 均至少一份，允许重复；`--out` 必需，`--markdown` 可选。
同侧报告的 platform 必须一致；跨侧不同仍成功输出，warnings 恰为
`["platform differs"]`，相同则为 `[]`。

## 汇总与顺序

- 按大小写敏感的阶段 id 分组，重复报告按首次出现顺序取并集，不排序。
- 墙钟取中位数；偶数样本取中间两个的算术平均，单位秒。
- 峰值 RSS 取最大值，单位字节；bytes_out 在同侧该阶段的样本中必须一致。
- 允许各报告阶段集合不同，允许空 stages；不允许空报告组。
- 输出顺序先取改前侧顺序，再追加改后侧首次出现的新阶段。

## JSON 与 Markdown

顶层恰含 `schema, before_runs, after_runs, before_platform, after_platform,
stages, warnings, gate`；schema 为 `chipcae.stage_compare/0.1`。
顶层 runs 是报告份数；`gate: none` 表示只作对照，不作通过或失败判定。

每个阶段恰含 `id, presence, before, after, wall_s_delta, wall_s_ratio,
peak_rss_bytes_delta, peak_rss_ratio, bytes_out_delta`。
before/after 子对象恰含 `runs, wall_s_median, peak_rss_bytes_max, bytes_out`；
其中 runs 为该阶段的实际样本数，可能小于顶层报告份数。
delta 为改后减改前；ratio 为改后除改前，分母为零时为 null。
RSS、写出字节及其差值保持整数精度。
presence 为 `both`、`before_only` 或 `after_only`；缺失侧为 null，
单侧阶段的全部五个 delta/ratio 字段也为 null。

Markdown 使用九列，注明秒/字节单位；阶段 id 转义，null 统一显示 `—`。
表末注明「本表只作前后对照，不是验收门」。

## 校验与落盘

退出码 0 表示对照成功；输入无效为 2；输出文件系统错误为 1。
stderr 用 `missing` 标记缺侧/缺文件，`invalid report` 标记结构、schema、
数值或 bytes_out 不一致；另有 `duplicate stage id`、`stage not ok`、
`overall not passed`、`platform differs within side`。文件校验含路径；
直接调用校验含侧别/报告索引。数值拒绝负数、非有限数、布尔及错误类型。
整数计数不接受浮点值；溢出的派生值拒绝输出，不写 NaN/Infinity。
所有输入校验和输出渲染完成后才创建目录，输入无效保留已有输出。
JSON/Markdown 目的地不得指向同一文件。缺失父目录自动创建，各文件用同目录
临时文件关闭后 `os.replace`，清理临时文件；两份输出不构成跨文件事务，
I/O 失败时可能已更新其中一份，受替换失败影响的原文件仍保留。

报告不含机器或基线 SHA；实测记录应在外部注明机器和基线 SHA，
不得仅凭此表宣称优化结论。比较器不复用 `compare_baseline.py` 的门判定。
