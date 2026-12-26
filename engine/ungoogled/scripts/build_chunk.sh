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

# Resolve and export pure FOSS system Clang toolchain identically to prep.sh so
# any ninja-triggered `gn gen` regeneration under //build/toolchain/linux/unbundle
# retains CC/CXX/AR/NM instead of clearing them.
if [ -z "${CC:-}" ]; then
  for cand in clang-23 clang-22 clang-21 clang-20 clang-19 clang; do
    if command -v "${cand}" >/dev/null 2>&1; then
      CC="$(command -v "${cand}")"
      break
    fi
  done
fi
CLANG_VER_SUFFIX="${CC##*/clang}"
export CC
export CXX="${CXX:-$(command -v "clang++${CLANG_VER_SUFFIX}" || command -v clang++)}"
export AR="${AR:-$(command -v "llvm-ar${CLANG_VER_SUFFIX}" || command -v llvm-ar || command -v ar)}"
export NM="${NM:-$(command -v "llvm-nm${CLANG_VER_SUFFIX}" || command -v llvm-nm || command -v nm)}"
export BUILD_CC="${CC}"
export BUILD_CXX="${CXX}"
export BUILD_AR="${AR}"
export BUILD_NM="${NM}"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC_DIR="$(cd "${OUT_DIR}/../.." && pwd)"
REPO_PB_CONTENT="${SCRIPT_DIR}/../pb_content"
if [ "${PB_TARGET:-}" != "linux-cef" ] && [ -d "${REPO_PB_CONTENT}" ] && [ -d "${SRC_DIR}/pb_content" ]; then
  for f in BUILD.gn pb_content_embedder.h pb_content_main_delegate.cc pb_content_browser_client.cc pb_content_capi.cc pb_content_wasm_stubs.cc; do
    if [ -f "${REPO_PB_CONTENT}/${f}" ] && ! cmp -s "${REPO_PB_CONTENT}/${f}" "${SRC_DIR}/pb_content/${f}"; then
      cp -f "${REPO_PB_CONTENT}/${f}" "${SRC_DIR}/pb_content/${f}"
      echo "Synced updated pb_content/${f} into resumed source tree"
    fi
  done
fi
if [ "${PB_TARGET:-}" = "android-content" ]; then
  CLANG_REAL="$(readlink -f "${CC}")"
  CLANG_PREFIX="$(cd "$(dirname "${CLANG_REAL}")/.." && pwd)"
  MANDK_ROOT="${PB_ANDROID_NDK_ROOT:-${HOME}/.cache/pb-android-arm64-v8a-api28}"
  chmod +x "${SCRIPT_DIR}/setup_foss_android_ndk.sh"
  "${SCRIPT_DIR}/setup_foss_android_ndk.sh" "${SRC_DIR}" "${MANDK_ROOT}" "${CLANG_PREFIX}" 28
fi

echo "=== Progressive Browser Stage 1b Build Chunk ==="
echo "Compiler:   ${CXX}"
echo "Output dir: ${OUT_DIR}"
echo "Target:     ${TARGET}"
echo "Jobs:       -j${JOBS} (nproc=$(nproc))"
echo "Budget:     ${BUDGET_SECONDS}s"
free -h || true

if [ -n "${GITHUB_OUTPUT:-}" ]; then
  echo "ran=true" >> "${GITHUB_OUTPUT}"
fi

set +e
timeout --signal=INT --kill-after=120 "${BUDGET_SECONDS}" \
  ninja -C "${OUT_DIR}" -j"${JOBS}" -k 10 "${TARGET}"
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
  echo "Ninja build failed with exit code ${rc}; checkpointing compiled objects for resume." >&2
  if [ -n "${GITHUB_OUTPUT:-}" ]; then
    echo "status=failed" >> "${GITHUB_OUTPUT}"
  fi
  exit "${rc}"
fi
