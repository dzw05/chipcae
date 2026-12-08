#!/usr/bin/env bash
# Source from a gate step. Record failing phase status before propagating it.
set -euo pipefail
phase() {
  local label=$1 start status=0
  shift
  start=$(date +%s)
  "$@" || status=$?
  echo "$label: seconds=$(( $(date +%s) - start )), exit=$status" | tee -a "$EVIDENCE/timings.txt"
  return "$status"
}
