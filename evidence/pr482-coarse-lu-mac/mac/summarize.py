#!/usr/bin/env python3
"""只做摘录，不做判定：把原始日志和监控/钩子输出里验收要的项抄成 summary.md，原始文件另行上传。
用法：summarize.py <运行目录>（含 run.log、run.log.resources.json、coarse.jsonl）"""
import json
import re
import sys
from pathlib import Path

d = Path(sys.argv[1])
out = ["# PR482 粗层 LU 实板 Mac 实测摘录（只摘录，验收由线性求解器按原始日志做）", ""]
res = d / "run.log.resources.json"
if res.is_file():
    r = json.loads(res.read_text())
    out += ["## 运行与资源", "- 是否开跑：%s" % r.get("started"), "- 退出码：%s" % r.get("exit_code"),
            "- 墙钟秒：%s" % r.get("wall_s"), "- 停线原因：%s" % r.get("stopped"),
            "- 峰值 RSS（wait4 ru_maxrss，MiB）：%s" % r.get("ru_maxrss_mib"),
            "- 采样到的各进程峰值 RSS（KiB）：%s" % json.dumps(r.get("processes"), ensure_ascii=False), ""]
else:
    out += ["## 运行与资源", "- 缺少 run.log.resources.json（监控驱动未运行或未写出）", ""]
coarse = d / "coarse.jsonl"
out.append("## 粗层 LU（钩子输出，coarse_n=n，coarse_nnz=nnz，coarse_factor_nnz=factor_nnz，coarse_factor_seconds=setup_s）")
if coarse.is_file() and coarse.read_text().strip():
    for line in coarse.read_text().splitlines():
        out.append("- " + line)
else:
    out.append("- 无记录（粗层 LU 未建立或钩子未触发；不得推断）")
out.append("")
log = d / "run.log"
pats = [("热场退出诊断（含 Dot2：rho_double）", r"FVM_THERMAL_EXIT"), ("热场重启真残差", r"FVM_LINEAR_RESTART"),
        ("力学线性事件", r"VEM_LINEAR"), ("KSP 收敛/发散原因行", r"(Linear solver has converged|Linear solver did not converge|DIVERGED)"),
        ("run_config/levels", r"^(levels=|run_config)")]
if log.is_file():
    lines = log.read_text(errors="replace").splitlines()
    for title, pat in pats:
        hits = [l for l in lines if re.search(pat, l)]
        out.append("## %s（%d 行，全部列出，每行最多 600 字符）" % (title, len(hits)))
        out += ["- " + l[:600] for l in hits] or ["- 无"]
        out.append("")
else:
    out.append("## 日志\n- 缺少 run.log")
(d / "summary.md").write_text("\n".join(out) + "\n")
print("\n".join(out)[:4000])
