#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
# build_chunk.sh: compiles one time-boxed chunk of Chromium/libcef inside a
# 6-hour GitHub Actions runner job and reports status=completed|running.
set -euo pipefail

OUT_DIR="${1:?usage: build_chunk.sh <out_dir> [target] [jobs] [budget_seconds]}"
TARGET="${2:-cef}"
JOBS="${3:-3}"
BUDGET_SECONDS="${4:-16800}" # 4h 40m leaves ~80m for zstd cache export & upload

export PATH="/usr/local/bin:${HOME}/.cargo/bin:${PATH}"
export RUSTC_BOOTSTRAP=1

echo "=== Progressive Browser Stage 1b Build Chunk ==="
echo "Output dir: ${OUT_DIR}"
echo "Target:     ${TARGET}"
echo "Jobs:       -j${JOBS}"
echo "Budget:     ${BUDGET_SECONDS}s"

set +e
timeout --signal=INT --kill-after=120 "${BUDGET_SECONDS}" \
  ninja -C "${OUT_DIR}" -j"${JOBS}" -k 1 "${TARGET}"
rc=$?
set -e

if [ "${rc}" -eq 0 ]; then
  echo "Ninja target '${TARGET}' completed!"
  if [ -n "${GITHUB_OUTPUT:-}" ]; then
    echo "status=completed" >> "${GITHUB_OUTPUT}"
  fi
  exit 0
elif [ "${rc}" -eq 124 ] || [ "${rc}" -eq 130 ]; then
  echo "Chunk time budget reached (exit ${rc}); checkpointing for next job."
  if [ -n "${GITHUB_OUTPUT:-}" ]; then
    echo "status=running" >> "${GITHUB_OUTPUT}"
  fi
  exit 0
else
  echo "Ninja build failed with exit code ${rc}" >&2
  exit "${rc}"
fi
