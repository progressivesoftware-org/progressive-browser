#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
# audit_domains.sh: audits a built engine Release/ directory (or binary) for
# forbidden residual Google telemetry, Safe Browsing, Chrome Web Store, DRM /
# Widevine, sync, and update domains — and optionally verifies ELF DT_NEEDED
# linkage against unbundled FOSS system libraries.
set -euo pipefail

CHECK_ELF=""
TARGET_DIR=""

for arg in "$@"; do
  case "$arg" in
    --check-elf-unbundle=*) CHECK_ELF="${arg#*=}" ;;
    *) TARGET_DIR="$arg" ;;
  esac
done

if [ -z "${TARGET_DIR}" ]; then
  echo "usage: audit_domains.sh [--check-elf-unbundle=<libcef.so>] <release_dir_or_binary>" >&2
  exit 2
fi

FORBIDDEN_DOMAINS=(
  "clients1.google.com"
  "clients2.google.com"
  "clients2.googleusercontent.com"
  "clients4.google.com"
  "clientservices.googleapis.com"
  "content-autofill.googleapis.com"
  "update.googleapis.com"
  "safebrowsing.googleapis.com"
  "safebrowsing.google.com"
  "sb-ssl.google.com"
  "optimizationguide-pa.googleapis.com"
  "mtalk.google.com"
  "redirector.gvt1.com"
  "dl.google.com"
  "accounts.google.com"
  "www.googleapis.com"
  "ssl.gstatic.com"
  "www.gstatic.com"
  "chrome.google.com/webstore"
  "chromewebstore.google.com"
  "edl.widevine.com"
  "widevine.com"
  # Third-party tracker endpoints (matched with scheme/subdomain so TLS public-key
  # pinning entries in net/chrome_root_store_data do not trigger false positives).
  "https://www.google-analytics.com"
  "https://ssl.google-analytics.com"
  "https://www.googletagmanager.com"
  "https://doubleclick.net"
  "stats.g.doubleclick.net"
)

echo "=== Progressive Browser FSDG Privacy Domain Audit: ${TARGET_DIR} ==="
hits=0
for domain in "${FORBIDDEN_DOMAINS[@]}"; do
  count=0
  if [ -d "${TARGET_DIR}" ]; then
    count="$(grep -a -r -F -o "${domain}" "${TARGET_DIR}" 2>/dev/null | wc -l || true)"
  elif [ -f "${TARGET_DIR}" ]; then
    count="$(grep -a -F -o "${domain}" "${TARGET_DIR}" 2>/dev/null | wc -l || true)"
  else
    echo "Path not found: ${TARGET_DIR}" >&2
    exit 2
  fi
  printf "  %-42s %s matches\n" "${domain}" "${count}"
  if [ "${count}" -gt 0 ]; then
    hits=$((hits + count))
    if command -v strings >/dev/null 2>&1; then
      if [ -d "${TARGET_DIR}" ]; then
        while IFS= read -r match_file; do
          echo "    -> file: ${match_file}"
          strings -n 6 "${match_file}" | grep -C 5 -F "${domain}" | head -n 15 | sed 's/^/       | /' || true
        done < <(grep -a -r -l -F "${domain}" "${TARGET_DIR}" 2>/dev/null | head -n 5 || true)
      else
        strings -n 6 "${TARGET_DIR}" | grep -F "${domain}" | head -n 5 | sed 's/^/       | /' || true
      fi
    fi
  fi
done

echo "Total forbidden domain hits: ${hits}"
if [ "${hits}" -gt 0 ]; then
  echo "WARNING: residual Google/WebStore/Widevine endpoints detected (must be 0 in Stage 1b FSDG builds)."
  if [ "${PB_AUDIT_STRICT:-0}" = "1" ]; then
    exit 1
  fi
fi

if [ -n "${CHECK_ELF}" ]; then
  echo "=== ELF Unbundled System Library Audit: ${CHECK_ELF} ==="
  if ! command -v readelf >/dev/null 2>&1; then
    echo "ERROR: readelf not installed" >&2
    exit 2
  fi
  needed="$(readelf -d "${CHECK_ELF}" | grep '(NEEDED)' || true)"
  echo "${needed}"
  if echo "${needed}" | grep -qi "widevine"; then
    echo "FAIL: forbidden Widevine linkage detected in ${CHECK_ELF}!" >&2
    exit 1
  fi
  # Note: Chromium 158 decodes/encodes PNG via memory-safe Rust Skia codecs
  # (SK_CODEC_{DE,EN}CODES_PNG_WITH_RUST), so --as-needed drops unused C libpng;
  # verify all actively linked unbundled system libraries instead.
  missing=0
  for expected_soname in libz.so libminizip libjpeg libwebp libfreetype libfontconfig libharfbuzz libxml2 libxslt libopus libFLAC libdav1d libbrotlidec libzstd; do
    if echo "${needed}" | grep -q "${expected_soname}"; then
      printf "  [OK]   unbundled system library linked: %s\n" "${expected_soname}"
    else
      printf "  [MISS] expected system library not in DT_NEEDED: %s\n" "${expected_soname}"
      missing=$((missing + 1))
    fi
  done
  if [ "${missing}" -gt 0 ] && [ "${PB_AUDIT_STRICT:-0}" = "1" ]; then
    echo "FAIL: ${missing} expected system libraries were not dynamically linked." >&2
    exit 1
  fi
fi
