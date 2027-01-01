# screen/1 回执读写

独立构建需要 CMake 3.28、C++20、HDF5 C 和 jsoncons（同树版本 1.4）。
聚合工程可通过 add_subdirectory 引入 chipcae::screen_receipt。
测试还需要 Python 3。依赖由 CMAKE_PREFIX_PATH 和 SCREEN_REPO_ROOT 定位。

叶内接口在 include/chipcae/io/screen_receipt/codec.hpp。write_receipt 在独占尝试目录中
暂存输入快照，检查模型及原始记录，写入三个附件，逐文件同步，独占安装，
同步目录，最后安装 receipt.json。read_receipt 只从尝试目录的固定文件名取数，
通过目录描述符拒绝跳转和别名，将原件固定到同级临时目录再散列和解析。
回读需要在尝试目录的上级创建临时目录的权限。调用方负责保证尝试目录独占。

- 写入与回读均要求 context.origin；缺失时返回 INPUT_INVALID（/binding/origin）。
- context 保存 submit_without_case、preview_snapshot 和外部原件。origin 中 case、
  request、intent、start、synced 为原始 UTF-8 字节串。intent 和 start 各含 time_utc。
  请求原件包含实际合并测点，回读核对原提交的测点和全部出处。非合成调用需要外部核签的
  方法原件及两方摘要。库比较摘要和身份，外部签署者身份认证由上层负责。
- geometry.datasets 的每项给出 path、dtype、shape、data。数值按逻辑行序展开。
  HDF5 读写按行切成有限大小的块。结构化方法按轴、输入材料及块重建隐式行和
  面方向。HMM 保留局部面和 CSR 行内顺序，复核边界消元、原行、载荷及恢复。
- 聚合 CTest 逐项执行 fixtures/manifest.json，包括原有全部断言。
  每次运行将回执、外排文件和 summary.json 写入独立的 `acceptance/run-*/` 目录，
  详细日志中的 `OUTPUT` 行给出实际路径。在叶构建目录运行
  `ctest -V --no-tests=error --repeat until-fail:2 -R '^screen_coupling_receipt$'`
  可验证两轮都通过且输出目录不同。单轮内的重复投递仍须拒绝覆盖首包。
  其中的 HMM 回归也可用 screen_receipt_hmm_regression 构建目标单独运行，
  验证单胞制造系统的 HMM 编解码、破坏行、重封的元数据及非中心测点。
  单胞仅用于核验代数关系，不用于产品算例准入。
- 合成驱动提供标明 synthetic-functional-only 的过程标识。结构化样本仅有部分
  数组，按实给温度和分项注入重建其余核账列，按层拆分原来的共用背景标签。
  该样本没有真实粗层或迭代记录。其越门量保留 FAIL，缺锁项保留 UNVERIFIED。
  两个接口的成功仅表示编解码成功，均返回 eligible=false、publication_blocked=true。

## 仍需独立验证

百万条外排仅覆盖 JSONL 排序。整包读写仍保留二进制列和候选 JSON，
回执文档上限 64 MiB，尚不满足百万格整包有界内存要求。尚缺实际求解器
产生的全精度数据、完整粗层和全部锁项的跨叶对照。精度镜像当前覆盖
扩展精度累加的收支，无法据此签认其他原生精度或平台。双签、原始判据冲突、
旧链兼容、Apple arm64 和整进程性能仍待验证。
