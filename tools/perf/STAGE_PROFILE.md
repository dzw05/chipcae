# 全流程分段实测

仅依赖 Python 标准库，支持 Linux 与 macOS 的 Python 3；其他平台校验失败返回 2。
按计划顺序运行命令，每次运行产生一份 JSON 报告，schema 取 `REPORT_SCHEMA`。
Schema ID 以 [stage_profile.py](stage_profile.py) 的 `PLAN_SCHEMA` 与 `REPORT_SCHEMA` 为准；
示例计划的 schema 由 `TestDemoPlan.test_demo_plan_schema_matches_constant` 显式校验。

```sh
python3 tools/perf/stage_profile.py \
  --plan tools/perf/stage_plan_demo_gate.json --out stage-report.json \
  --work stage-work \
  --var BIN_PREVIEW=build/preview/chipcae-preview \
  --var BIN_SOLVE=build/apps/chipcae-solve/chipcae-solve
```

二进制路径须按本机构建位置替换。示例先 preview 后 solve，各自监视一个目录。
case 中的 stack/materials 引用由产品按 case 文件目录解析。
省略 `--work` 时，校验通过后在系统临时根目录独占创建唯一工作目录；运行后保留。
显式工作目录可复用；缺失的 watch 在对应阶段开始前创建，跳过阶段不创建 watch。

计划为 JSON 对象，`schema` 必须等于 `PLAN_SCHEMA`，`stages` 为非空数组。
每个阶段必填非空字符串 `id` 和非空字符串数组 `argv`；id 唯一且区分大小写。
可选 `watch` 为目录字符串，`inputs` 为文件路径字符串数组，`timeout_s` 为有限正数。
默认 watch 为 None、inputs 为 []、timeout_s 为 600.0；布尔值不能作为超时。
内置 `{REPO}` 为脚本所在仓库根，`{WORK}` 为工作目录；禁止用变量覆盖它们。
其他 `{NAME}` 必须由 `--var NAME=VALUE` 提供，名称使用字母/下划线开头的标识符。
赋值在第一个 `=` 切分，保留值中的空格和后续 `=`，同名变量最后一次生效。
仅替换命名 token，不解释普通 Python 字典等花括号，也不递归展开变量值。
相对路径与子进程均基于调用者当前目录；argv 直接执行，不经过 shell。
先完整校验计划，失败时 stderr 输出原因、返回 2，不创建 work/watch/out。

报告顶层仅含 `schema, platform, python, stages, overall, not_measured`。
platform 为 `sys.platform`，python 为 `sys.version.split()[0]`。
阶段仅含 `id, status, exit_code, wall_s, peak_rss_bytes, bytes_in_declared, bytes_out, files_out`。

- `wall_s`：Popen 前至 wait4 回收的 monotonic 秒数；不含目录快照、报告写入或线程清理。
- `peak_rss_bytes`：该子进程 wait4 的 ru_maxrss；Linux KiB 乘 1024，macOS 字节原值。
- `bytes_in_declared`：启动前逐个 stat 已声明文件并累加 st_size；不是实际读取量。
- `bytes_out`：watch 前后快照比较 size/mtime_ns；新增或变化文件的完整最终大小之和。
- `files_out`：这些文件相对 watch 的 POSIX 路径字符串，按 Python 字符串顺序排序。

递归扫描普通文件，排除符号链接文件和目录；删除/未变化文件不计，空文件仍列出。
同大小且 mtime 不变的重写无法检测；不表示累计写入量，也不读取文件内容。
未声明 watch/inputs 对应指标为 0/[]。输入缺失或为目录时不启动子进程。

正常退出为 `ok`；非零退出为 `failed` 并保留退出码（信号终止为负数）。
超时先向直接子进程发 SIGTERM，最多等 1 秒再 SIGKILL，wait4 回收后记 `timeout/null`。
不终止后代进程组。输入不可用记 `input_missing/null`；此类未启动阶段指标为零。
失败后默认后续阶段记 `skipped/null`，所有数值为 0、files_out 为 []。
`--keep-going` 继续后续阶段；任一失败使 overall 为 failed，报告仍写出、CLI 返回 1。
全部成功 overall 为 passed、返回 0。启动、权限/stat、报告写入等系统错误打印到 stderr，
CLI 返回 1 且不发布本次报告；此前的原子报告保留，工作产物保留用于排查。
写报告前创建输出父目录；同目录临时文件关闭后 os.replace，失败清理临时文件。
报告不序列化 argv、环境、工作目录或输入绝对路径。

not_measured 固定为 `["bytes_read_actual","gpu_memory","page_cache_effects"]`：
不测实际读取字节、GPU 显存或页缓存影响，也不隔离机器负载，不宣称性能优化。
本工具只做阶段单次测量；harness.py 负责微基准重复采样与统计，二者不互相依赖。
vv/run_record 的 N20 A 段记录产品产物字节；本报告独立，不修改 vv 或产品契约。
合成子进程单测验证口径；macOS 实际可运行性仍需该平台实测，单位测试不能替代。
