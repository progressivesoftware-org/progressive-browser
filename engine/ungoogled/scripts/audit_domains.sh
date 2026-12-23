#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
# audit_domains.sh: audits a built engine Release/ directory (or binary) for
# forbidden residual Google telemetry, Safe Browsing, sync, and update domains.
set -euo pipefail

TARGET_DIR="${1:?usage: audit_domains.sh <release_dir_or_binary>}"

FORBIDDEN_DOMAINS=(
  "clients2.google.com"
  "clients2.googleusercontent.com"
  "clientservices.googleapis.com"
  "update.googleapis.com"
  "safebrowsing.googleapis.com"
  "sb-ssl.google.com"
  "optimizationguide-pa.googleapis.com"
  "mtalk.google.com"
  "redirector.gvt1.com"
  "dl.google.com"
  "chrome.google.com/webstore"
)

echo "=== Progressive Browser Privacy Domain Audit: ${TARGET_DIR} ==="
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
  printf "  %-40s %s matches\n" "${domain}" "${count}"
  if [ "${count}" -gt 0 ]; then
    hits=$((hits + count))
  fi
done

echo "Total forbidden domain hits: ${hits}"
if [ "${hits}" -gt 0 ]; then
  echo "WARNING: residual Google endpoints detected (expected in Stage 1a stock CEF; must be 0 in Stage 1b ungoogled builds)."
  if [ "${PB_AUDIT_STRICT:-0}" = "1" ]; then
    exit 1
  fi
fi
