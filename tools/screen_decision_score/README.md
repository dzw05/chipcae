# 改版决策评分器

仅供独立测试复核；Python 3 标准库，无产品调用和安装规则。

```sh
python3 tools/screen_decision_score/score.py --questions Q.json --report R.json --reference F.json --out O.json
```

输入输出四个 schema 与本卡简报一致。阶段固定 first、review，各自独立；六个指标键依次为
mislocation（位置均非 null 且不同）、false_drop（keep→drop）、missed_peak（新峰参考 worse，漏答/same/better）、
reversal（better/worse 反向）、unconfirmed（缺参考、undecidable、unknown 或非新峰漏答）、coverage（非 unknown 报告）。
未确认禁止计四类错误，覆盖独立计算。新峰漏答且参考非 worse 时不凭空计错或计未确认。
每项 den 固定为清单长度 N，ratio 为未约分的 num/N；空清单拒绝。阈值恒为 UNVERIFIED。
参考 unknown 是合法枚举，按简报不等同于 undecidable。

所有字段严格验证类型、精确键集、schema、枚举及身份唯一性；拒绝非法 UTF-8、JSON、重复对象键、
NaN/Inf 和无效 Unicode 字符串。失败返回 1（参数错误由 argparse 返回 2），stderr 指明文件和字段路径。
校验完成后才生成输出，在同目录临时文件写完后原子替换；失败不留下部分结果，已有输出保留。
qid 和位置精确比较，不裁剪、不改变大小写、不作 Unicode 归一化。
out_of_list 仅收报告中的清单外 qid，跨阶段去重，按 UTF-8 字节排序。

wall_s 从读取输入前单调时钟计时，包含验证、索引、评分和资源采集，不含结果序列化和写盘；
peak_rss_bytes 为评分进程（含解释器）的生命周期峰值 RSS，Linux ru_maxrss 乘 1024，macOS 原值；
其他平台明确失败。读三个文件各一次，两个阶段各遍历清单一次；时间 O(N+R+F)，
清单外排序另计，空间 O(N+R+F)。

独立配置开启 CHIPCAE_BUILD_TESTS；add_subdirectory 时尊重父工程开关。
CTest 聚合 screen_decision_score，TIMEOUT 60，标签 screen;tierA。
fixtures/expected.json 是事前手算值；fixtures/generate.py 只生成合成输入。

本次按计划实现，无范围偏离。A10 acceptance.md 在本工作树尚未合入，暂按本卡简报计数，
合入后仍需逐项核对；未设性能通过线。

计划补充：叶构建生成 score_bench 可执行脚本，供 slot.sh --bench 构建目录 ./score_bench 使用；
该入口生成临时万题输入、仅评分一次并逐项断言，性能不设门限，不增加 CTest 注册。
