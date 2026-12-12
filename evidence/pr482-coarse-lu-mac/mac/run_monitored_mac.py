#!/usr/bin/env python3
"""macOS 版监控驱动（对应盒子版 run_monitored.py）。用法：run_monitored_mac.py <日志文件> <命令...>

门值与盒子版一致，只换平台取数方式：
  - 开跑前：1 分钟负载 <= 6 且可用内存 >= 4 GiB 才开跑；最多等 WAIT_START_S 秒（默认 600），等不到就停线，退出码 99、不开跑。
  - 运行中：任一进程 RSS >= RSS_LIMIT_MIB（默认 15360，简报写明的真实板峰值门）或可用内存 < 4 GiB 就 SIGTERM 整个进程组并停线（退出码 99）。
  - 超门即停：不换小网格，不改参数，不重跑。
Linux 的 /proc/meminfo、/proc/<pid>/status 换成 vm_stat 与 ps -axo；峰值 RSS 另用 wait4 的 ru_maxrss（macOS 单位字节）取精确值。
"""
import json
import os
import signal
import subprocess
import sys
import time
from pathlib import Path

RSS_LIMIT_MIB = int(os.environ.get("RSS_LIMIT_MIB", "15360"))
AVAIL_FLOOR_KIB = 4 * 1024 * 1024
WAIT_START_S = int(os.environ.get("WAIT_START_S", "600"))
LOAD_LIMIT = 6.0


def available_kib():
    out = subprocess.run(["vm_stat"], capture_output=True, text=True, check=True).stdout
    lines = out.splitlines()
    page = int(lines[0].split("page size of")[1].split("bytes")[0])
    pages = {}
    for line in lines[1:]:
        if ":" in line:
            k, v = line.split(":", 1)
            v = v.strip().rstrip(".")
            if v.isdigit():
                pages[k.strip()] = int(v)
    free = pages.get("Pages free", 0) + pages.get("Pages inactive", 0) + pages.get("Pages speculative", 0) + pages.get("Pages purgeable", 0)
    return free * page // 1024


def process_table():
    out = subprocess.run(["ps", "-axo", "pid=,ppid=,rss=,comm="], capture_output=True, text=True).stdout
    table = {}
    for line in out.splitlines():
        parts = line.split(None, 3)
        if len(parts) < 4:
            continue
        try:
            table[int(parts[0])] = (int(parts[1]), int(parts[2]), os.path.basename(parts[3].strip()))
        except ValueError:
            continue
    return table  # rss 单位 KiB


def main():
    log = Path(sys.argv[1])
    command = sys.argv[2:]
    started = time.monotonic()
    while True:
        avail = available_kib()
        load = os.getloadavg()[0]
        if load <= LOAD_LIMIT and avail >= AVAIL_FLOOR_KIB:
            break
        if time.monotonic() - started > WAIT_START_S:
            report = dict(command=command, exit_code=None, wall_s=0.0, started=False,
                          stopped=f"开跑前资源门不满足：load1={load:.2f}（<=6），可用内存 {avail} KiB（>=4194304），已等 {WAIT_START_S}s；未开跑",
                          processes={})
            log.with_suffix(log.suffix + ".resources.json").write_text(json.dumps(report, indent=2, ensure_ascii=False))
            print(json.dumps({k: v for k, v in report.items() if k != "processes"}, ensure_ascii=False), flush=True)
            sys.exit(99)
        time.sleep(10)
    peaks = {}
    stop = None
    status = None
    rusage = None
    t0 = time.monotonic()
    with log.open("w") as output:
        child = subprocess.Popen(command, stdout=output, stderr=subprocess.STDOUT, start_new_session=True)
        while True:
            pid, st, ru = os.wait4(child.pid, os.WNOHANG)
            if pid == child.pid:
                status, rusage = st, ru
                break
            table = process_table()
            descendants = {child.pid}
            for _ in range(20):
                added = {p for p, (pp, _, _) in table.items() if pp in descendants}
                if added <= descendants:
                    break
                descendants |= added
            for p in descendants:
                if p in table:
                    _, rss, name = table[p]
                    old = peaks.get(str(p), {}).get("rss_kib", 0)
                    peaks[str(p)] = {"name": name, "rss_kib": max(rss, old)}
                    if rss >= RSS_LIMIT_MIB * 1024 and not stop:
                        stop = f"RSS limit reached: {p} {name} {rss} KiB (limit {RSS_LIMIT_MIB} MiB)"
            avail = available_kib()
            active = any(table.get(p, (0, 0, ""))[2].startswith("chipcae") for p in descendants)
            if active and avail < AVAIL_FLOOR_KIB and not stop:
                stop = f"available memory below 4 GiB: {avail} KiB"
            if stop:
                try:
                    os.killpg(child.pid, signal.SIGTERM)
                except ProcessLookupError:
                    pass
                _, status, rusage = os.wait4(child.pid, 0)
                break
            time.sleep(0.1)
    child.returncode = os.waitstatus_to_exitcode(status)
    rc = child.returncode
    report = dict(command=command, exit_code=rc, started=True, wall_s=time.monotonic() - t0, stopped=stop,
                  ru_maxrss_bytes=rusage.ru_maxrss, ru_maxrss_mib=rusage.ru_maxrss / (1024 * 1024), processes=peaks)
    log.with_suffix(log.suffix + ".resources.json").write_text(json.dumps(report, indent=2))
    print(json.dumps({k: v for k, v in report.items() if k != "processes"}), flush=True)
    sys.exit(99 if stop else rc)


if __name__ == "__main__":
    main()
