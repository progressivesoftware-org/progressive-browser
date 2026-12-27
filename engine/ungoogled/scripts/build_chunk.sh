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
  REPO_SRC_ENGINE="${SCRIPT_DIR}/../../../src/engine"
  mkdir -p "${SRC_DIR}/pb_content/include"
  for h in pb_engine_capi.h pb_features.h pb_image_filter.h pb_net_guard.h; do
    if [ -f "${REPO_SRC_ENGINE}/${h}" ] && ! cmp -s "${REPO_SRC_ENGINE}/${h}" "${SRC_DIR}/pb_content/include/${h}"; then
      cp -f "${REPO_SRC_ENGINE}/${h}" "${SRC_DIR}/pb_content/include/${h}"
      echo "Synced updated include/${h} into resumed source tree"
    fi
  done
  # Ensure resumed direct //content/ shared-library builds disable
  # PartitionAlloc malloc interposition (avoids IsManagedByPartitionAlloc crashes
  # when libpb_content.so is dlopen()'d into a glibc/Bionic host executable).
  python3 - "${OUT_DIR}/args.gn" <<'PY'
import pathlib, re, sys
p = pathlib.Path(sys.argv[1])
if p.is_file():
    txt = p.read_text(encoding="utf-8")
    orig = txt
    for k, v in (
        ("use_partition_alloc_as_malloc", "false"),
        ("enable_backup_ref_ptr_support", "false"),
    ):
        pat = re.compile(rf"^{k}\s*=.*$", re.MULTILINE)
        if pat.search(txt):
            txt = pat.sub(f"{k} = {v}", txt)
        else:
            if txt and not txt.endswith("\n"):
                txt += "\n"
            txt += f"{k} = {v}\n"
    if txt != orig:
        p.write_text(txt, encoding="utf-8")
        print(f"Synced shared-library PartitionAlloc flags into {p}")
PY
fi
if [ "${PB_TARGET:-}" != "linux-cef" ] && [ -d "${SRC_DIR}" ]; then
  # Idempotently sync Chromium 158 API compatibility fixes into resumed trees
  # so resuming from an earlier checkpoint recompiles only the fixed objects.
  python3 - "${SRC_DIR}" <<'PY'
import pathlib, sys
root = pathlib.Path(sys.argv[1])
def sync_fix(rel, old, new):
    p = root / rel
    if not p.is_file():
        return
    txt = p.read_text(encoding="utf-8")
    if old in txt and new not in txt:
        p.write_text(txt.replace(old, new, 1), encoding="utf-8")
        print(f"Synced Cr158 API fix into resumed {rel}")
sync_fix(
    "third_party/blink/renderer/core/css/media_values.cc",
    "    return ColorSpaceGamut::kSRGB;",
    "    return ColorSpaceGamut::SRGB;",
)
sync_fix(
    "third_party/blink/renderer/core/css/remote_font_face_source.cc",
    "font->Url().ProtocolIsInHTTPFamily()",
    "font->Url().ProtocolIsInHttpFamily()",
)
sync_fix(
    "third_party/blink/renderer/core/html/media/html_media_element.cc",
    'mime_type.ContainsIgnoringASCIICase("codecs=")',
    'mime_type.FindIgnoringAsciiCase("codecs=") != String::npos',
)
sync_fix(
    "third_party/blink/renderer/modules/webgl/webgl_rendering_context_base.cc",
    """      const size_t nbytes = std::min<size_t>(
          buffer_size.ValueOrDie(),
          pixels->byteLength() - offset_in_bytes.ValueOrDie());
      base::span<uint8_t> dst = UNSAFE_TODO(base::span<uint8_t>(data, nbytes));
      const size_t step = (nbytes > 4096u) ? 16u : 4u;
      for (size_t i = 0; i < nbytes; i += step) {
        uint8_t v = dst[i];
        if (v > 1u && v < 254u) {
          uint64_t mix = kPbWebGlSeed ^ (static_cast<uint64_t>(i) * 0x9e3779b97f4a7c15ULL);
          dst[i] = static_cast<uint8_t>(v + ((mix & 1u) ? 1 : -1));
        }
      }""",
    """      const size_t read_limit = static_cast<size_t>(buffer_size.ValueOrDie());
      const size_t offset_bytes =
          static_cast<size_t>(offset_in_bytes.ValueOrDie());
      const size_t avail_bytes = pixels->byteLength();
      const size_t nbytes =
          offset_bytes < avail_bytes
              ? std::min<size_t>(read_limit, avail_bytes - offset_bytes)
              : 0u;
      if (nbytes > 0u) {
        base::span<uint8_t> dst = UNSAFE_TODO(base::span<uint8_t>(data, nbytes));
        const size_t step = (nbytes > 4096u) ? 16u : 4u;
        for (size_t i = 0; i < nbytes; i += step) {
          uint8_t v = dst[i];
          if (v > 1u && v < 254u) {
            uint64_t mix = kPbWebGlSeed ^ (static_cast<uint64_t>(i) * 0x9e3779b97f4a7c15ULL);
            dst[i] = static_cast<uint8_t>(v + ((mix & 1u) ? 1 : -1));
          }
        }
      }""",
)
PY
fi
if [ "${PB_TARGET:-}" = "android-content" ]; then
  CLANG_REAL="$(readlink -f "${CC}")"
  CLANG_PREFIX="$(cd "$(dirname "${CLANG_REAL}")/.." && pwd)"
  MANDK_ROOT="${PB_ANDROID_NDK_ROOT:-${HOME}/.cache/pb-android-arm64-v8a-api28}"
  chmod +x "${SCRIPT_DIR}/setup_foss_android_ndk.sh"
  "${SCRIPT_DIR}/setup_foss_android_ndk.sh" "${SRC_DIR}" "${MANDK_ROOT}" "${CLANG_PREFIX}" 28
else
  # Ensure resumed Linux unbundle trees carry the latest opus_utils & libxml2
  # 2.9/2.12+ compatibility fixes without disturbing unrelated file mtimes.
  python3 - "${SRC_DIR}" <<'PY'
import os, pathlib, sys
root = pathlib.Path(sys.argv[1])
def patch_file(rel, old, new):
    p = root / rel
    if not p.is_file():
        return
    txt = p.read_text(encoding="utf-8")
    if old in txt and new not in txt:
        p.write_text(txt.replace(old, new), encoding="utf-8")
        print(f"Synced Linux system-unbundle compat fix into {rel}")
patch_file(
    "third_party/iamf_tools/src/iamf/cli/codec/opus_utils.cc",
    '#include "include/opus_defines.h"',
    '#include "third_party/opus/src/include/opus_defines.h"',
)
patch_file(
    "third_party/blink/renderer/core/xml/parser/xml_document_parser.cc",
    "  if (RuntimeEnabledFeatures::XMLNoExternalEntitiesEnabled()) {\n    options |= XML_PARSE_NO_XXE;\n  }",
    "#ifdef XML_PARSE_NO_XXE\n  if (RuntimeEnabledFeatures::XMLNoExternalEntitiesEnabled()) {\n    options |= XML_PARSE_NO_XXE;\n  }\n#endif",
)
patch_file(
    "third_party/blink/renderer/core/xml/xslt_processor.h",
    "  static void ParseErrorFunc(void* user_data, const xmlError*);",
    "#if LIBXML_VERSION >= 21200\n  static void ParseErrorFunc(void* user_data, const xmlError*);\n#else\n  static void ParseErrorFunc(void* user_data, xmlError*);\n#endif",
)
patch_file(
    "third_party/blink/renderer/core/xml/xslt_processor_libxslt.cc",
    "void XSLTProcessor::ParseErrorFunc(void* user_data, const xmlError* error) {",
    "#if LIBXML_VERSION >= 21200\nvoid XSLTProcessor::ParseErrorFunc(void* user_data, const xmlError* error) {\n#else\nvoid XSLTProcessor::ParseErrorFunc(void* user_data, xmlError* error) {\n#endif",
)
if os.environ.get("PB_TARGET") == "linux-content":
    patch_file(
        "v8/src/common/thread-local-storage.h",
        "#if defined(COMPONENT_BUILD) || defined(V8_TLS_USED_IN_LIBRARY)",
        "#if defined(COMPONENT_BUILD) || defined(V8_TLS_USED_IN_LIBRARY) || defined(V8_TARGET_OS_LINUX)",
    )
    patch_file(
        "components/gwp_asan/client/thread_local_state.h",
        "#elif BUILDFLAG(IS_POSIX) && defined(COMPONENT_BUILD)",
        "#elif BUILDFLAG(IS_POSIX)",
    )
PY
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
