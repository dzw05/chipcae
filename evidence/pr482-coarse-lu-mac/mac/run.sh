#!/bin/bash
# 一次性运行脚本（不含重试）。用法：run.sh <chipcae-solve 路径> <运行目录>
# 与盒子 64x48 试跑同一命令：--case case.json --profile profile_r1.json（np1，levels=0，pmg_colagg）。
# 环境与盒子版一致：OMP_NUM_THREADS=1、OPENBLAS_NUM_THREADS=1、PETSC_OPTIONS="-info :ksp"；
# LD_PRELOAD 换为 DYLD_INSERT_LIBRARIES。需要环境变量 CONDA_PREFIX（chipcae-env 的 PETSc/MPI 前缀）。
set -uo pipefail
SOLVE=$1; OUT=$2
HERE=$(cd "$(dirname "$0")" && pwd); EV=$(cd "$HERE/.." && pwd)
mkdir -p "$OUT"
( cd "$EV" && shasum -a 256 -c SHA256SUMS ) || { echo "输入或驱动哈希校验失败，不开跑"; exit 98; }
HOOK="$OUT/libproduct_coarse_metrics.dylib"
mpicxx -std=c++20 -O1 -shared -fPIC -I"$CONDA_PREFIX/include" -L"$CONDA_PREFIX/lib" -lpetsc \
  -Wl,-rpath,"$CONDA_PREFIX/lib" "$HERE/coarse_metrics.cpp" -o "$HOOK" || { echo "钩子编译失败，不开跑"; exit 97; }
shasum -a 256 "$HOOK" "$SOLVE" "$HERE"/*.py "$HERE"/*.cpp > "$OUT/provenance-sha256.txt"
sw_vers > "$OUT/host.txt" 2>&1; sysctl -n machdep.cpu.brand_string hw.ncpu hw.memsize >> "$OUT/host.txt" 2>&1
{ echo "load: $(sysctl -n vm.loadavg)"; vm_stat | head -8; } > "$OUT/preflight.txt" 2>&1
export OMP_NUM_THREADS=1 OPENBLAS_NUM_THREADS=1 PETSC_OPTIONS="-info :ksp"
export DYLD_INSERT_LIBRARIES="$HOOK" PRODUCT_COARSE_METRICS="$OUT/coarse.jsonl"
python3 "$HERE/run_monitored_mac.py" "$OUT/run.log" "$SOLVE" \
  --case "$EV/inputs/case.json" --profile "$EV/inputs/profile_r1.json" --out "$OUT/output"
RC=$?
echo "monitored exit code: $RC" | tee "$OUT/exit-code.txt"
exit "$RC"
