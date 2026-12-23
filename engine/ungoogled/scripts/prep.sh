#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
# prep.sh: prepares and audits the Stage 1b ungoogled-chromium + CEF + PB tree.
# Modes:
#   --mode=patch-audit : fast CI verification of pinned revisions, args.gn,
#                        and live hunk-level patch application against upstream
#                        Chromium tag sources (0 conflicts required).
#   --mode=full        : downloads Chromium lite tarball, prunes binaries, runs
#                        domain substitution, applies filtered u-c + CEF + PB
#                        patch series, and runs gn gen.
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

# 4. Live hunk-level verification against upstream Chromium tag sources.
REPORT="${WORK_DIR}/patch-overlap-report.md"
python3 - "${ENGINE_DIR}" "${UC_DIR}" "${CEF_DIR}" "${PB_CHROMIUM_VERSION}" "${WORK_DIR}/hunk-check" "${REPORT}" <<'PY'
import base64, os, shutil, subprocess, sys, urllib.request

engine_dir, uc_dir, cef_dir, chromium_ver, check_dir, report_path = sys.argv[1:7]

def read_list(path):
    if not os.path.exists(path):
        return []
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            s = line.split("#", 1)[0].strip()
            if s:
                out.append(s)
    return out

def parse_patch_by_file(path, base_prefix=""):
    with open(path, encoding="utf-8", errors="ignore") as f:
        lines = f.readlines()
    sections = {}
    cur_file = None
    buf = []
    def flush():
        if cur_file and buf:
            sections.setdefault(cur_file, []).append("".join(buf))
    i = 0
    while i < len(lines):
        if lines[i].startswith("--- ") and i + 1 < len(lines) and lines[i+1].startswith("+++ "):
            flush()
            buf = [lines[i], lines[i+1]]
            target = lines[i+1][4:].strip().split("\t", 1)[0]
            if target.startswith("b/"):
                target = target[2:]
            elif target.startswith("a/"):
                target = target[2:]
            if target == "/dev/null":
                cur_file = None
            else:
                cur_file = os.path.normpath(os.path.join(base_prefix, target)) if base_prefix else target
            i += 2
            continue
        if lines[i].startswith("diff --git "):
            flush()
            cur_file = None
            buf = []
        elif cur_file is not None:
            buf.append(lines[i])
        i += 1
    flush()
    return sections

excl_uc = set(read_list(os.path.join(engine_dir, "exclude_uc_patches.txt")))
excl_cef = set(read_list(os.path.join(engine_dir, "exclude_cef_patches.txt")))
pb_series = read_list(os.path.join(engine_dir, "patches/series"))
uc_series = [p for p in read_list(os.path.join(uc_dir, "patches/series")) if p not in excl_uc]

ns = {}
with open(os.path.join(cef_dir, "patch/patch.cfg"), encoding="utf-8") as f:
    exec(f.read(), ns)
cef_entries = [p for p in ns["patches"] if p["name"] not in excl_cef]

uc_by_file = {}
for rel in uc_series:
    full = os.path.join(uc_dir, "patches", rel)
    if not os.path.exists(full):
        sys.exit(f"Missing u-c patch in series: {rel}")
    for fn, chunks in parse_patch_by_file(full).items():
        for c in chunks:
            uc_by_file.setdefault(fn, []).append((rel, c))

cef_by_file = {}
for entry in cef_entries:
    name = entry["name"]
    base_prefix = entry.get("path", "")
    full = os.path.join(cef_dir, "patch/patches", name + ".patch")
    if not os.path.exists(full):
        continue
    for fn, chunks in parse_patch_by_file(full, base_prefix).items():
        for c in chunks:
            cef_by_file.setdefault(fn, []).append((name, base_prefix, c))

pb_by_file = {}
for rel in pb_series:
    full = os.path.join(engine_dir, "patches", rel)
    if not os.path.exists(full):
        sys.exit(f"Missing PB patch in series: {rel}")
    for fn, chunks in parse_patch_by_file(full).items():
        for c in chunks:
            pb_by_file.setdefault(fn, []).append((rel, c))

overlap = sorted(set(uc_by_file) & set(cef_by_file))
targets = sorted(set(overlap) | set(pb_by_file))

if os.path.exists(check_dir):
    shutil.rmtree(check_dir)
os.makedirs(check_dir, exist_ok=True)

failures = []
verified_files = 0
for fn in targets:
    url = f"https://chromium.googlesource.com/chromium/src/+/refs/tags/{chromium_ver}/{fn}?format=TEXT"
    dst = os.path.join(check_dir, fn)
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    with urllib.request.urlopen(url, timeout=20) as r:
        raw = base64.b64decode(r.read())
    with open(dst, "wb") as out:
        out.write(raw)

    ok = True
    for pname, diff in uc_by_file.get(fn, []):
        p = subprocess.run(["patch", "-p1", "--batch", "--no-backup-if-mismatch", "-f"],
                           input=diff.encode(), cwd=check_dir, capture_output=True)
        if p.returncode != 0:
            failures.append((fn, f"u-c:{pname}", p.stdout.decode(errors="ignore")))
            ok = False
            break
    if ok:
        for pname, base_prefix, diff in cef_by_file.get(fn, []):
            cwd = os.path.join(check_dir, base_prefix) if base_prefix else check_dir
            p = subprocess.run(["patch", "-p0", "--batch", "--no-backup-if-mismatch", "-f"],
                               input=diff.encode(), cwd=cwd, capture_output=True)
            if p.returncode != 0:
                failures.append((fn, f"cef:{pname}", p.stdout.decode(errors="ignore")))
                ok = False
                break
    if ok:
        for pname, diff in pb_by_file.get(fn, []):
            p = subprocess.run(["patch", "-p1", "--batch", "--no-backup-if-mismatch", "-f"],
                               input=diff.encode(), cwd=check_dir, capture_output=True)
            if p.returncode != 0:
                failures.append((fn, f"pb:{pname}", p.stdout.decode(errors="ignore")))
                ok = False
                break
    if ok:
        verified_files += 1

lines = [
    f"## Stage 1b Live Hunk Verification (Chromium `{chromium_ver}`)",
    "",
    f"- **Active `ungoogled-chromium` patches:** {len(uc_series)} (excluded {len(excl_uc)} Chromium-Views UI patches)",
    f"- **Active CEF patches:** {len(cef_entries)} (excluded {len(excl_cef)} superseded patches)",
    f"- **Progressive Browser patches (`series`):** {len(pb_series)}",
    f"- **Overlapping Chromium files (`u-c` ∩ `CEF`):** {len(overlap)}",
    f"- **Live hunk-verified files (`overlap` ∪ `PB patches`):** **{verified_files}/{len(targets)} CLEAN**",
    f"- **Hunk conflicts:** **{len(failures)}**",
    "",
    "### Progressive Browser Patch Series",
    "",
]
failed_pb = {pname[3:] for _, pname, _ in failures if pname.startswith("pb:")}
for rel in pb_series:
    status = "**FAIL**" if rel in failed_pb else "**PASS**"
    lines.append(f"- `{rel}` — {status}")
if failures:
    lines.append("")
    lines.append("### Hunk Failures")
    for fn, pname, out in failures:
        lines.append(f"- `{fn}` failed at `{pname}`:\n```\n{out.strip()}\n```")

text = "\n".join(lines) + "\n"
with open(report_path, "w", encoding="utf-8") as f:
    f.write(text)
print(text)
if failures:
    sys.exit(f"{len(failures)} patch hunk conflict(s) detected!")
PY

if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
  cat "${REPORT}" >> "${GITHUB_STEP_SUMMARY}"
fi

if [ "${MODE}" = "patch-audit" ]; then
  echo "Live hunk patch audit PASSED with 0 conflicts."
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

echo "Applying filtered ungoogled-chromium patches..."
FILTERED_UC_SERIES="${WORK_DIR}/uc_series_filtered"
python3 - "${UC_DIR}/patches/series" "${ENGINE_DIR}/exclude_uc_patches.txt" "${FILTERED_UC_SERIES}" <<'PY'
import sys
excl = {l.split("#", 1)[0].strip() for l in open(sys.argv[2]) if l.split("#", 1)[0].strip()}
with open(sys.argv[1]) as src, open(sys.argv[3], "w") as dst:
    for line in src:
        s = line.split("#", 1)[0].strip()
        if s and s not in excl:
            dst.write(s + "\n")
PY
cp "${FILTERED_UC_SERIES}" "${UC_DIR}/patches/series"
python3 "${UC_DIR}/utils/patches.py" apply "${SRC_DIR}" "${UC_DIR}/patches"

echo "Running ungoogled-chromium domain substitution..."
python3 "${UC_DIR}/utils/domain_substitution.py" apply \
  -r "${UC_DIR}/domain_regex.list" \
  -f "${UC_DIR}/domain_substitution.list" \
  -c "${WORK_DIR}/domsubcache.tar.gz" \
  "${SRC_DIR}"

echo "Integrating filtered CEF into src/cef..."
rm -rf "${SRC_DIR}/cef"
cp -a "${CEF_DIR}" "${SRC_DIR}/cef"
python3 - "${SRC_DIR}/cef/patch/patch.cfg" "${ENGINE_DIR}/exclude_cef_patches.txt" <<'PY'
import pprint, sys
cfg_path, excl_path = sys.argv[1:3]
excl = {l.split("#", 1)[0].strip() for l in open(excl_path) if l.split("#", 1)[0].strip()}
ns = {}
exec(open(cfg_path).read(), ns)
filtered = [p for p in ns["patches"] if p["name"] not in excl]
with open(cfg_path, "w") as f:
    f.write("patches = " + pprint.pformat(filtered) + "\n")
print(f"Filtered CEF patch.cfg: {len(ns['patches'])} -> {len(filtered)} entries")
PY
(cd "${SRC_DIR}/cef" && python3 tools/patcher.py)

# Apply Progressive Browser's own patch series (CEF compat + privacy patches).
while IFS= read -r patch_file; do
  patch_file="${patch_file%%#*}"
  patch_file="${patch_file//[[:space:]]/}"
  [ -z "${patch_file}" ] && continue
  echo "Applying PB patch: ${patch_file}"
  patch -d "${SRC_DIR}" -p1 < "${ENGINE_DIR}/patches/${patch_file}"
done < "${ENGINE_DIR}/patches/series"

# Generate GN build directory.
OUT_DIR="${SRC_DIR}/out/Release_${TARGET_CPU}"
mkdir -p "${OUT_DIR}"
cp "${ENGINE_DIR}/args.gn" "${OUT_DIR}/args.gn"
echo "target_cpu = \"${TARGET_CPU}\"" >> "${OUT_DIR}/args.gn"
(cd "${SRC_DIR}" && gn gen "${OUT_DIR}")
echo "Prepared build tree at ${OUT_DIR}"
