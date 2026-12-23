#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
# prep.sh: prepares and audits the Stage 1b ungoogled-chromium + CEF tree.
# Modes:
#   --mode=patch-audit : fast CI verification of pinned revisions, args.gn, and
#                        file-level overlap between ungoogled-chromium and CEF.
#   --mode=full        : downloads Chromium lite tarball, prunes binaries, runs
#                        domain substitution, applies patch sets, and runs gn gen.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ENGINE_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
# shellcheck source=../versions.env
source "${ENGINE_DIR}/versions.env"

MODE="patch-audit"
WORK_DIR="${PWD}/work-ungoogled"
TARGET_CPU="x64"

for arg in "$@"; do
  case "$arg" in
    --mode=*) MODE="${arg#*=}" ;;
    --work-dir=*) WORK_DIR="${arg#*=}" ;;
    --cpu=*) TARGET_CPU="${arg#*=}" ;;
    *)
      echo "Unknown argument: $arg" >&2
      exit 2
      ;;
  esac
done

mkdir -p "${WORK_DIR}"

echo "=== Progressive Browser Stage 1b Prep (${MODE}) ==="
echo "Chromium:           ${PB_CHROMIUM_VERSION}"
echo "ungoogled-chromium: ${PB_UNGOOGLED_TAG}"
echo "CEF branch:         ${PB_CEF_BRANCH}"
echo "Target CPU:         ${TARGET_CPU}"

# 1. Clone pinned ungoogled-chromium and CEF metadata (shallow).
UC_DIR="${WORK_DIR}/ungoogled-chromium"
CEF_DIR="${WORK_DIR}/cef"

if [ ! -d "${UC_DIR}/.git" ]; then
  git clone --depth 1 --branch "${PB_UNGOOGLED_TAG}" "${PB_UNGOOGLED_REPO}" "${UC_DIR}"
fi
if [ ! -d "${CEF_DIR}/.git" ]; then
  git clone --depth 1 --branch "${PB_CEF_BRANCH}" "${PB_CEF_REPO}" "${CEF_DIR}"
fi

# 2. Verify Chromium tarball availability (HEAD check).
echo "Checking Chromium lite tarball availability..."
curl -fsSI --retry 3 --retry-delay 5 "${PB_CHROMIUM_TARBALL_URL}" | head -n 5

# 3. Validate GN arguments baseline syntax (key = value).
python3 - "${ENGINE_DIR}/args.gn" <<'PY'
import re, sys
path = sys.argv[1]
seen = set()
with open(path, encoding="utf-8") as f:
    for lineno, raw in enumerate(f, 1):
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        if not re.match(r"^[a-zA-Z0-9_]+\s*=\s*.+$", line):
            sys.exit(f"Invalid GN assignment at {path}:{lineno}: {raw!r}")
        key = line.split("=", 1)[0].strip()
        if key in seen:
            sys.exit(f"Duplicate GN argument {key!r} at {path}:{lineno}")
        seen.add(key)
print(f"Validated {len(seen)} GN arguments in {path}")
PY

# 4. Compute exact file-level overlap between ungoogled-chromium and CEF patches.
REPORT="${WORK_DIR}/patch-overlap-report.md"
python3 - "${UC_DIR}/patches" "${CEF_DIR}/patch/patches" "${REPORT}" <<'PY'
import os, re, sys

uc_root, cef_root, report_path = sys.argv[1:4]

def collect_touched(root):
    touched = {}
    patch_count = 0
    for dirpath, _, filenames in os.walk(root):
        for fn in sorted(filenames):
            if not fn.endswith(".patch"):
                continue
            patch_count += 1
            rel_patch = os.path.relpath(os.path.join(dirpath, fn), root)
            with open(os.path.join(dirpath, fn), encoding="utf-8", errors="ignore") as f:
                for line in f:
                    if line.startswith("+++ "):
                        target = line[4:].strip().split("\t", 1)[0]
                        if target == "/dev/null":
                            continue
                        if target.startswith("b/"):
                            target = target[2:]
                        touched.setdefault(target, set()).add(rel_patch)
    return patch_count, touched

uc_count, uc_files = collect_touched(uc_root)
cef_count, cef_files = collect_touched(cef_root)
overlap = sorted(set(uc_files) & set(cef_files))

lines = [
    "## Stage 1b Patch Compatibility Audit (`ungoogled-chromium` vs `CEF`)",
    "",
    f"- **`ungoogled-chromium` patches:** {uc_count} patches touching {len(uc_files)} files",
    f"- **CEF patches:** {cef_count} patches touching {len(cef_files)} files",
    f"- **Overlapping Chromium source files:** **{len(overlap)}**",
    "",
]
if overlap:
    lines.append("| Chromium File | `ungoogled-chromium` Patch(es) | CEF Patch(es) |")
    lines.append("| --- | --- | --- |")
    for path in overlap:
        u = ", ".join(f"`{p}`" for p in sorted(uc_files[path]))
        c = ", ".join(f"`{p}`" for p in sorted(cef_files[path]))
        lines.append(f"| `{path}` | {u} | {c} |")
else:
    lines.append("Zero overlapping files detected.")

text = "\n".join(lines) + "\n"
with open(report_path, "w", encoding="utf-8") as f:
    f.write(text)
print(text)
PY

if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
  cat "${REPORT}" >> "${GITHUB_STEP_SUMMARY}"
fi

if [ "${MODE}" = "patch-audit" ]; then
  echo "Patch audit finished successfully."
  exit 0
fi

# 5. Full build preparation: download Chromium lite tarball, prune, substitute, patch, gn gen.
SRC_DIR="${WORK_DIR}/src"
TARBALL="${WORK_DIR}/chromium-${PB_CHROMIUM_VERSION}-lite.tar.xz"

if [ ! -d "${SRC_DIR}/chrome" ]; then
  echo "Downloading Chromium ${PB_CHROMIUM_VERSION} lite tarball..."
  curl -fsSL --retry 5 --retry-delay 10 --retry-all-errors \
    -o "${TARBALL}" "${PB_CHROMIUM_TARBALL_URL}"
  mkdir -p "${SRC_DIR}"
  tar -xJf "${TARBALL}" --strip-components=1 -C "${SRC_DIR}"
  rm -f "${TARBALL}"
fi

echo "Running ungoogled-chromium binary pruning..."
python3 "${UC_DIR}/utils/prune_binaries.py" "${SRC_DIR}" "${UC_DIR}/pruning.list"

echo "Applying ungoogled-chromium patches..."
python3 "${UC_DIR}/utils/patches.py" apply "${SRC_DIR}" "${UC_DIR}/patches"

echo "Running ungoogled-chromium domain substitution..."
python3 "${UC_DIR}/utils/domain_substitution.py" apply \
  -r "${UC_DIR}/domain_regex.list" \
  -f "${UC_DIR}/domain_substitution.list" \
  -c "${WORK_DIR}/domsubcache.tar.gz" \
  "${SRC_DIR}"

echo "Integrating CEF into src/cef..."
rm -rf "${SRC_DIR}/cef"
cp -a "${CEF_DIR}" "${SRC_DIR}/cef"
(cd "${SRC_DIR}/cef" && python3 tools/patcher.py)

# Apply Progressive Browser's own patch series (conflict fixes + privacy patches).
if [ -f "${ENGINE_DIR}/patches/series" ]; then
  while IFS= read -r patch_file; do
    patch_file="${patch_file%%#*}"
    patch_file="${patch_file//[[:space:]]/}"
    [ -z "${patch_file}" ] && continue
    echo "Applying PB patch: ${patch_file}"
    patch -d "${SRC_DIR}" -p1 < "${ENGINE_DIR}/patches/${patch_file}"
  done < "${ENGINE_DIR}/patches/series"
fi

# Generate GN build directory.
OUT_DIR="${SRC_DIR}/out/Release_${TARGET_CPU}"
mkdir -p "${OUT_DIR}"
cp "${ENGINE_DIR}/args.gn" "${OUT_DIR}/args.gn"
echo "target_cpu = \"${TARGET_CPU}\"" >> "${OUT_DIR}/args.gn"
(cd "${SRC_DIR}" && gn gen "${OUT_DIR}")
echo "Prepared build tree at ${OUT_DIR}"
