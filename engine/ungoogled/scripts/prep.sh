#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
# prep.sh: prepares and audits the Stage 1b FSDG / GNU Guix-parity
# ungoogled-chromium + CEF + Progressive Browser engine tree (zero depot_tools,
# zero Google prebuilt toolchains/sysroot).
#
# Modes:
#   --mode=patch-audit : fast CI verification of cryptographic pins (SHA-256 +
#                        commit SHAs), GN FSDG invariants, system_libs.txt vs
#                        upstream replace_gn_files.py, FSDG prune+audit
#                        self-test, and live hunk-level patch application
#                        against upstream Chromium tag sources (0 conflicts).
#   --mode=full        : downloads & SHA-256 verifies Chromium lite tarball,
#                        runs ungoogled-chromium pruning/patching/domain-sub,
#                        applies filtered CEF + PB patch series, runs FSDG
#                        pruning + system library unbundling + FSDG source
#                        audit gate, and runs system `gn gen` with system
#                        clang/lld/rustc/bindgen.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ENGINE_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
REPO_ROOT="$(cd "${ENGINE_DIR}/../.." && pwd)"
# shellcheck source=../versions.env
source "${ENGINE_DIR}/versions.env"

MODE="patch-audit"
WORK_DIR="${PWD}/work-ungoogled"
TARGET_CPU="x64"
PROFILE="full"
TARGET="linux-cef"
ANDROID_NDK_ROOT=""

for arg in "$@"; do
  case "$arg" in
    --mode=*) MODE="${arg#*=}" ;;
    --work-dir=*) WORK_DIR="${arg#*=}" ;;
    --cpu=*) TARGET_CPU="${arg#*=}" ;;
    --profile=*) PROFILE="${arg#*=}" ;;
    --target=*) TARGET="${arg#*=}" ;;
    --android-ndk-root=*) ANDROID_NDK_ROOT="${arg#*=}" ;;
    *)
      echo "Unknown argument: $arg" >&2
      exit 2
      ;;
  esac
done

mkdir -p "${WORK_DIR}"

echo "=== Progressive Browser Stage 1b FSDG Prep (${MODE}) ==="
echo "Chromium:           ${PB_CHROMIUM_VERSION}"
echo "Tarball SHA-256:    ${PB_CHROMIUM_TARBALL_SHA256}"
echo "ungoogled-chromium: ${PB_UNGOOGLED_TAG} (${PB_UNGOOGLED_COMMIT})"
echo "CEF branch:         ${PB_CEF_BRANCH} (${PB_CEF_COMMIT})"
echo "Target:             ${TARGET}"
echo "Profile:            ${PROFILE}"
echo "Target CPU:         ${TARGET_CPU}"

# 1. Clone pinned ungoogled-chromium and CEF revisions and verify exact commit SHAs.
UC_DIR="${WORK_DIR}/ungoogled-chromium"
CEF_DIR="${WORK_DIR}/cef"

clone_pinned() {
  local repo="$1" ref="$2" expected_sha="$3" dst="$4"
  if [ ! -d "${dst}/.git" ]; then
    git clone --depth 1 --branch "${ref}" "${repo}" "${dst}"
  fi
  local got_sha
  got_sha="$(git -C "${dst}" rev-parse HEAD)"
  if [ "${got_sha}" != "${expected_sha}" ]; then
    echo "Fetching exact pinned commit ${expected_sha} (branch tip was ${got_sha})..."
    git -C "${dst}" fetch --depth 1 origin "${expected_sha}"
    git -C "${dst}" checkout --detach "${expected_sha}"
    got_sha="$(git -C "${dst}" rev-parse HEAD)"
  fi
  if [ "${got_sha}" != "${expected_sha}" ]; then
    echo "ERROR: ${dst} commit mismatch: expected ${expected_sha}, got ${got_sha}" >&2
    exit 1
  fi
  echo "Verified pinned git commit for $(basename "${dst}"): ${got_sha}"
}

clone_pinned "${PB_UNGOOGLED_REPO}" "${PB_UNGOOGLED_TAG}" "${PB_UNGOOGLED_COMMIT}" "${UC_DIR}"
clone_pinned "${PB_CEF_REPO}" "${PB_CEF_BRANCH}" "${PB_CEF_COMMIT}" "${CEF_DIR}"

# 2. Verify Chromium tarball availability and official SHA-256 checksum match.
echo "Verifying Chromium lite tarball availability and upstream SHA-256..."
curl -fsSI --retry 3 --retry-delay 5 "${PB_CHROMIUM_TARBALL_URL}" | head -n 5
UPSTREAM_SHA256="$(curl -fsSL --retry 3 --retry-delay 5 "${PB_CHROMIUM_TARBALL_HASHES_URL}" | awk '$1 == "sha256" { print $2 }')"
if [ "${UPSTREAM_SHA256}" != "${PB_CHROMIUM_TARBALL_SHA256}" ]; then
  echo "ERROR: Chromium tarball SHA-256 mismatch!" >&2
  echo "  pinned:   ${PB_CHROMIUM_TARBALL_SHA256}" >&2
  echo "  upstream: ${UPSTREAM_SHA256}" >&2
  exit 1
fi
echo "Verified upstream Chromium SHA-256 matches versions.env: ${UPSTREAM_SHA256}"

# 3. Validate base GN arguments + all 9 modular (target x profile) combinations.
python3 "${SCRIPT_DIR}/compose_args.py" --engine-dir "${ENGINE_DIR}" --validate-all

# 4. Validate system_libs.txt against upstream Chromium's replace_gn_files.py.
python3 - "${ENGINE_DIR}/system_libs.txt" "${PB_CHROMIUM_VERSION}" <<'PY'
import ast, base64, sys, time, urllib.error, urllib.request
libs_path, ver = sys.argv[1:3]
req = [l.split("#", 1)[0].strip() for l in open(libs_path, encoding="utf-8") if l.split("#", 1)[0].strip()]
url = f"https://chromium.googlesource.com/chromium/src/+/refs/tags/{ver}/build/linux/unbundle/replace_gn_files.py?format=TEXT"
for attempt in range(5):
    try:
        src = base64.b64decode(urllib.request.urlopen(url, timeout=25).read()).decode("utf-8")
        break
    except (urllib.error.HTTPError, urllib.error.URLError, TimeoutError, OSError) as e:
        if attempt < 4:
            time.sleep(2 ** (attempt + 1))
            continue
        raise
tree = ast.parse(src)
repl = None
for node in tree.body:
    if isinstance(node, ast.Assign):
        for t in node.targets:
            if isinstance(t, ast.Name) and t.id == "REPLACEMENTS":
                repl = ast.literal_eval(node.value)
if not isinstance(repl, dict):
    sys.exit("Failed to parse REPLACEMENTS dict from upstream replace_gn_files.py")
missing = [lib for lib in req if lib not in repl]
if missing:
    sys.exit(f"Unsupported libraries in system_libs.txt for Chromium {ver}: {missing}")
print(f"Verified all {len(req)} unbundled system libraries against Chromium {ver} replace_gn_files.py")
PY

# 5. Run FSDG & GNU Guix policy + synthetic prune/audit self-test.
FSDG_REPORT="${WORK_DIR}/fsdg-audit-report.md"
python3 "${SCRIPT_DIR}/audit_fsdg_sources.py" \
  --repo-root "${REPO_ROOT}" \
  --self-test \
  --report "${FSDG_REPORT}"

# 6. Live hunk-level verification against upstream Chromium tag sources
#    (run in patch-audit mode; full mode patches the entire unpacked tarball directly).
REPORT="${WORK_DIR}/patch-overlap-report.md"
if [ "${MODE}" = "patch-audit" ]; then
python3 - "${ENGINE_DIR}" "${UC_DIR}" "${CEF_DIR}" "${PB_CHROMIUM_VERSION}" "${WORK_DIR}/hunk-check" "${REPORT}" <<'PY'
import base64, os, shutil, subprocess, sys, time, urllib.error, urllib.request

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
uc_series = read_list(os.path.join(uc_dir, "patches/series"))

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
        if rel in excl_uc and fn.startswith("chrome/browser/ui/views/"):
            continue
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
    for attempt in range(5):
        try:
            with urllib.request.urlopen(url, timeout=25) as r:
                raw = base64.b64decode(r.read())
            break
        except urllib.error.HTTPError as e:
            if e.code in (429, 500, 502, 503, 504) and attempt < 4:
                time.sleep(2 ** (attempt + 1))
                continue
            raise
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
fi

if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
  cat "${FSDG_REPORT}" >> "${GITHUB_STEP_SUMMARY}"
  if [ -f "${REPORT}" ]; then
    echo "" >> "${GITHUB_STEP_SUMMARY}"
    cat "${REPORT}" >> "${GITHUB_STEP_SUMMARY}"
  fi
fi

if [ "${MODE}" = "patch-audit" ]; then
  echo "FSDG & live hunk patch audit PASSED with 0 conflicts."
  exit 0
fi

# 7. Full FSDG build preparation: download & verify SHA-256, ungoogle, patch,
#    FSDG prune, unbundle system libraries, strict FSDG source audit, system gn gen.
SRC_DIR="${WORK_DIR}/src"
TARBALL="${WORK_DIR}/chromium-${PB_CHROMIUM_VERSION}-lite.tar.xz"

if [ ! -d "${SRC_DIR}/chrome" ]; then
  echo "Downloading Chromium ${PB_CHROMIUM_VERSION} lite tarball..."
  curl -fsSL --retry 5 --retry-delay 10 --retry-all-errors \
    -o "${TARBALL}" "${PB_CHROMIUM_TARBALL_URL}"
  echo "${PB_CHROMIUM_TARBALL_SHA256}  ${TARBALL}" | sha256sum -c -
  mkdir -p "${SRC_DIR}"
  tar -xJf "${TARBALL}" --strip-components=1 -C "${SRC_DIR}"
  rm -f "${TARBALL}"
fi

echo "Running ungoogled-chromium binary pruning..."
python3 "${UC_DIR}/utils/prune_binaries.py" "${SRC_DIR}" "${UC_DIR}/pruning.list"

echo "Applying ungoogled-chromium patches (stripping conflicting Views UI hunks)..."
python3 - "${UC_DIR}/patches" "${ENGINE_DIR}/exclude_uc_patches.txt" <<'PY'
import os, sys
pdir, excl_path = sys.argv[1:3]
excl = {l.split("#", 1)[0].strip() for l in open(excl_path, encoding="utf-8") if l.split("#", 1)[0].strip()}
for rel in sorted(excl):
    full = os.path.join(pdir, rel)
    if not os.path.exists(full):
        continue
    lines = open(full, encoding="utf-8", errors="ignore").readlines()
    out = []
    skip = False
    i = 0
    while i < len(lines):
        if lines[i].startswith("--- ") and i + 1 < len(lines) and lines[i + 1].startswith("+++ "):
            target = lines[i + 1][4:].strip().split("\t", 1)[0]
            if target.startswith(("a/", "b/")):
                target = target[2:]
            skip = target.startswith("chrome/browser/ui/views/")
            if not skip:
                out.append(lines[i])
                out.append(lines[i + 1])
            i += 2
            continue
        if not skip:
            out.append(lines[i])
        i += 1
    with open(full, "w", encoding="utf-8") as f:
        f.writelines(out)
    print(f"Stripped chrome/browser/ui/views/ hunks from {rel}")
PY
python3 "${UC_DIR}/utils/patches.py" apply "${SRC_DIR}" "${UC_DIR}/patches"

echo "Running ungoogled-chromium domain substitution..."
python3 "${UC_DIR}/utils/domain_substitution.py" apply \
  -r "${UC_DIR}/domain_regex.list" \
  -f "${UC_DIR}/domain_substitution.list" \
  -c "${WORK_DIR}/domsubcache.tar.gz" \
  "${SRC_DIR}"

# Resolve pure FOSS system Clang toolchain early so CEF tools/clang_util.py
# and Chromium gn gen both use distro/upstream LLVM (zero third_party/llvm-build).
CLANG_BIN="${CC:-}"
if [ -z "${CLANG_BIN}" ]; then
  for cand in clang-23 clang-22 clang-21 clang-20 clang-19 clang; do
    if command -v "${cand}" >/dev/null 2>&1; then
      CLANG_BIN="$(command -v "${cand}")"
      break
    fi
  done
fi
CLANG_VER_SUFFIX="${CLANG_BIN##*/clang}"
CLANGXX_BIN="${CXX:-$(command -v "clang++${CLANG_VER_SUFFIX}" || command -v clang++)}"
LLVM_AR_BIN="${AR:-$(command -v "llvm-ar${CLANG_VER_SUFFIX}" || command -v llvm-ar || command -v ar)}"
LLVM_NM_BIN="${NM:-$(command -v "llvm-nm${CLANG_VER_SUFFIX}" || command -v llvm-nm || command -v nm)}"
CLANG_FMT_BIN="$(command -v "clang-format${CLANG_VER_SUFFIX}" || command -v clang-format || true)"

if [ "${TARGET}" = "linux-cef" ]; then
  echo "Integrating filtered CEF into src/cef..."
  rm -rf "${SRC_DIR}/cef"
  cp -a "${CEF_DIR}" "${SRC_DIR}/cef"
  echo "Pointing CEF tools/clang_util.py to system Clang (${CLANG_BIN})..."
  python3 - "${SRC_DIR}/cef/tools/clang_util.py" "${CLANG_BIN}" "${CLANG_FMT_BIN}" <<'PY'
import sys
path, clang_bin, fmt_bin = sys.argv[1:4]
txt = open(path, encoding="utf-8").read()
txt = txt.replace(
    "clang_exe = os.path.join(llvm_bin_dir, 'clang')",
    f"clang_exe = {clang_bin!r}",
)
if fmt_bin:
    txt = txt.replace(
        "clang_format_exe = 'clang-format'",
        f"clang_format_exe = {fmt_bin!r}",
    )
open(path, "w", encoding="utf-8").write(txt)
PY
  echo "Relaxing CEF's proprietary Widevine assert in src/cef/BUILD.gn (strict FSDG zero-DRM)..."
  python3 - "${SRC_DIR}/cef/BUILD.gn" <<'PY'
import sys
p = sys.argv[1]
txt = open(p, encoding="utf-8").read()
txt = txt.replace("assert(enable_widevine)", "# FSDG zero-DRM: assert(enable_widevine) disabled by Progressive Browser")
open(p, "w", encoding="utf-8").write(txt)
PY
  echo "Generating CEF translated version & API headers..."
  (cd "${SRC_DIR}/cef" && python3 tools/version_manager.py -u --fast-check)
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
  rm -rf "${SRC_DIR}/cef/.git"
else
  echo "Staging direct //content/ C-ABI embedder into src/pb_content (${TARGET}, profile=${PROFILE})..."
  rm -rf "${SRC_DIR}/pb_content"
  mkdir -p "${SRC_DIR}/pb_content/include"
  cp -a "${ENGINE_DIR}/pb_content/." "${SRC_DIR}/pb_content/"
  cp -a "${REPO_ROOT}/src/engine/pb_engine_capi.h" \
        "${REPO_ROOT}/src/engine/pb_features.h" \
        "${REPO_ROOT}/src/engine/pb_filter_list.h" \
        "${REPO_ROOT}/src/engine/pb_image_filter.h" \
        "${REPO_ROOT}/src/engine/pb_net_guard.h" \
        "${REPO_ROOT}/src/engine/pb_page_inject.h" \
        "${REPO_ROOT}/src/engine/pb_sha256.h" \
        "${REPO_ROOT}/src/engine/pb_librejs.h" \
        "${REPO_ROOT}/src/engine/pb_ext_manifest.h" \
        "${REPO_ROOT}/src/engine/pb_ext_store.h" \
        "${REPO_ROOT}/src/engine/pb_ext_shim.h" \
        "${REPO_ROOT}/src/engine/pb_zip.h" \
        "${SRC_DIR}/pb_content/include/"
  if [ "${TARGET}" = "linux-content" ]; then
    # Linux libpb_content.so is a dlopen()-loaded shared library: switch V8 TLS
    # from local-exec (R_X86_64_TPOFF32, illegal in -shared) to local-dynamic
    # and switch gwp_asan off static initial-exec TLS (matching CEF's Linux fixes).
    python3 - "${SRC_DIR}" <<'PY'
import pathlib, sys
root = pathlib.Path(sys.argv[1])
def sub(rel, old, new):
    p = root / rel
    if not p.is_file():
        return
    txt = p.read_text(encoding="utf-8")
    if old in txt and new not in txt:
        p.write_text(txt.replace(old, new, 1), encoding="utf-8")
        print(f"Applied linux-content shared-library TLS fix to {rel}")
sub(
    "v8/src/common/thread-local-storage.h",
    "#if defined(COMPONENT_BUILD) || defined(V8_TLS_USED_IN_LIBRARY)",
    "#if defined(COMPONENT_BUILD) || defined(V8_TLS_USED_IN_LIBRARY) || defined(V8_TARGET_OS_LINUX)",
)
sub(
    "components/gwp_asan/client/thread_local_state.h",
    "#elif BUILDFLAG(IS_POSIX) && defined(COMPONENT_BUILD)",
    "#elif BUILDFLAG(IS_POSIX)",
)
PY
  fi
fi

# Apply Progressive Browser's own patch series (skipping CEF-only compat patches
# on direct //content/ targets).
while IFS= read -r patch_file; do
  patch_file="${patch_file%%#*}"
  patch_file="${patch_file//[[:space:]]/}"
  [ -z "${patch_file}" ] && continue
  if [ "${TARGET}" != "linux-cef" ] && [[ "${patch_file}" == 0001-cef-* || "${patch_file}" == 0002-cef-* ]]; then
    echo "Skipping CEF-only patch on ${TARGET}: ${patch_file}"
    continue
  fi
  echo "Applying PB patch: ${patch_file}"
  patch -d "${SRC_DIR}" -p1 < "${ENGINE_DIR}/patches/${patch_file}"
done < "${ENGINE_DIR}/patches/series"

# 8. GNU Guix / FSDG source pruning + system library unbundling (Linux).
if [ "${TARGET}" = "android-content" ]; then
  echo "Running FSDG pruning for Android (denied paths + opaque blobs; bundled FOSS libs kept for Android)..."
  python3 "${SCRIPT_DIR}/prune_fsdg.py" \
    --src "${SRC_DIR}" \
    --denied-list "${ENGINE_DIR}/fsdg_denied_paths.txt" \
    --skip-system-libs
else
  echo "Running FSDG pruning (Guix %denied-files + bundled libs + opaque blobs)..."
  python3 "${SCRIPT_DIR}/prune_fsdg.py" \
    --src "${SRC_DIR}" \
    --denied-list "${ENGINE_DIR}/fsdg_denied_paths.txt" \
    --system-libs "${ENGINE_DIR}/system_libs.txt"

  echo "Replacing bundled GN files with system library shims..."
  mapfile -t SYS_LIBS < <(grep -v '^[[:space:]]*#' "${ENGINE_DIR}/system_libs.txt" | awk 'NF {print $1}')
  python3 "${SRC_DIR}/build/linux/unbundle/replace_gn_files.py" \
    --system-libraries "${SYS_LIBS[@]}"
fi

# 9. Strict pre-build FSDG source tree audit gate (must find 0 blobs/denied paths).
python3 "${SCRIPT_DIR}/audit_fsdg_sources.py" \
  --repo-root "${REPO_ROOT}" \
  --tree "${SRC_DIR}" \
  --report "${FSDG_REPORT}"

# Link system nodejs, python3, gperf, and FOSS-built Crubit into the paths
# Chromium build scripts expect (symlinks only, created strictly after the
# FSDG source tree audit passes with 0 blobs).
if command -v node >/dev/null 2>&1; then
  mkdir -p "${SRC_DIR}/third_party/node/linux/node-linux-x64/bin" \
           "${SRC_DIR}/third_party/node/linux/node-linux-arm64/bin"
  ln -sf "$(command -v node)" "${SRC_DIR}/third_party/node/linux/node-linux-x64/bin/node"
  ln -sf "$(command -v node)" "${SRC_DIR}/third_party/node/linux/node-linux-arm64/bin/node"
fi
if command -v python3 >/dev/null 2>&1; then
  mkdir -p "${SRC_DIR}/third_party/cpython3/host/bin"
  ln -sf "$(command -v python3)" "${SRC_DIR}/third_party/cpython3/host/bin/python3"
fi
if command -v gperf >/dev/null 2>&1; then
  mkdir -p "${SRC_DIR}/third_party/gperf/cipd/bin"
  ln -sf "$(command -v gperf)" "${SRC_DIR}/third_party/gperf/cipd/bin/gperf"
fi
if command -v go >/dev/null 2>&1; then
  GO_ROOT="$(go env GOROOT)"
  mkdir -p "${SRC_DIR}/third_party/dawn/tools/golang"
  rm -rf "${SRC_DIR}/third_party/dawn/tools/golang/linux-amd64" \
         "${SRC_DIR}/third_party/dawn/tools/golang/linux-arm64"
  ln -sfn "${GO_ROOT}" "${SRC_DIR}/third_party/dawn/tools/golang/linux-amd64"
  ln -sfn "${GO_ROOT}" "${SRC_DIR}/third_party/dawn/tools/golang/linux-arm64"
  echo "Linked pure-FOSS system Go GOROOT (${GO_ROOT}) for Dawn codegen"
fi
if command -v rustc >/dev/null 2>&1; then
  mkdir -p "${SRC_DIR}/third_party/rust-toolchain/bin"
  ln -sf "$(command -v rustc)" "${SRC_DIR}/third_party/rust-toolchain/bin/rustc"
fi
if [ -x /usr/local/pb-crubit/bin/cc_bindings_from_rs ] && [ -d /usr/local/pb-crubit/lib/third_party/crubit ]; then
  mkdir -p "${SRC_DIR}/third_party/rust-toolchain/crubit/bin" \
           "${SRC_DIR}/third_party/rust-toolchain/crubit/lib/third_party"
  ln -sf /usr/local/pb-crubit/bin/cc_bindings_from_rs \
    "${SRC_DIR}/third_party/rust-toolchain/crubit/bin/cc_bindings_from_rs"
  ln -sfn /usr/local/pb-crubit/lib/third_party/crubit \
    "${SRC_DIR}/third_party/rust-toolchain/crubit/lib/third_party/crubit"
fi
if command -v esbuild >/dev/null 2>&1 && [ -d "${SRC_DIR}/third_party/devtools-frontend/src" ]; then
  ESBUILD_BIN="$(command -v esbuild)"
  mkdir -p "${SRC_DIR}/third_party/devtools-frontend/src/third_party/esbuild"
  ln -sf "${ESBUILD_BIN}" "${SRC_DIR}/third_party/devtools-frontend/src/third_party/esbuild/esbuild"
  ESBUILD_JS_DIR="$(find /usr/lib /usr/share -maxdepth 4 -type d -path '*/nodejs/esbuild' 2>/dev/null | head -n 1 || true)"
  if [ -n "${ESBUILD_JS_DIR}" ]; then
    mkdir -p "${SRC_DIR}/third_party/devtools-frontend/src/node_modules"
    ln -sfn "${ESBUILD_JS_DIR}" "${SRC_DIR}/third_party/devtools-frontend/src/node_modules/esbuild"
    echo "Linked pure-FOSS system esbuild JS module (${ESBUILD_JS_DIR}) + binary (${ESBUILD_BIN})"
  fi
fi
if command -v rollup >/dev/null 2>&1; then
  ROLLUP_BIN="$(command -v rollup)"
  ROLLUP_DST="${SRC_DIR}/third_party/node/node_modules/@rollup/wasm-node/dist/bin/rollup"
  mkdir -p "$(dirname "${ROLLUP_DST}")"
  cat > "${ROLLUP_DST}" <<EOF
#!/usr/bin/env node
// Pure-FOSS shim delegating Chromium's pruned @rollup/wasm-node to distro rollup.
const { spawnSync } = require('node:child_process');
const raw = process.argv.slice(2);
const ver = spawnSync('${ROLLUP_BIN}', ['--version'], { encoding: 'utf8' }).stdout || '';
const isV3 = /rollup v3\\./i.test(ver);
const args = [];
for (let i = 0; i < raw.length; i++) {
  if (isV3 && raw[i] === '--importAttributesKey') { i++; continue; }
  args.push(raw[i]);
}
const res = spawnSync('${ROLLUP_BIN}', args, { stdio: 'inherit' });
process.exit(res.status ?? 1);
EOF
  chmod +x "${ROLLUP_DST}"
  echo "Wired pure-FOSS system rollup (${ROLLUP_BIN}) into ${ROLLUP_DST}"
fi
if command -v tsc >/dev/null 2>&1 && [ -d "${SRC_DIR}/third_party/devtools-frontend/src" ]; then
  TSC_BIN="$(command -v tsc)"
  python3 - "${SRC_DIR}" "${TSC_BIN}" <<'PY'
import os, sys
src, tsc_bin = sys.argv[1:3]
ts_py = os.path.join(src, "third_party/devtools-frontend/src/third_party/typescript/typescript.py")
if os.path.exists(ts_py):
    txt = open(ts_py, encoding="utf-8").read()
    if "def GetBinaryPath():" in txt and f"return {tsc_bin!r}" not in txt:
        txt = txt.replace("def GetBinaryPath():\n", f"def GetBinaryPath():\n    return {tsc_bin!r}\n", 1)
        open(ts_py, "w", encoding="utf-8").write(txt)
        print(f"Pointed devtools typescript.py to system tsc ({tsc_bin})")
ts_gni = os.path.join(src, "third_party/devtools-frontend/src/scripts/build/typescript/typescript_vars.gni")
if os.path.exists(ts_gni):
    txt = open(ts_gni, encoding="utf-8").read()
    txt = txt.replace('"//third_party/typescript/linux-amd64/src/lib/tsc"', f'"{tsc_bin}"')
    open(ts_gni, "w", encoding="utf-8").write(txt)
    print(f"Pointed devtools typescript_vars.gni to system tsc ({tsc_bin})")
PY
fi

if [ ! -f "${SRC_DIR}/third_party/test_fonts/test_fonts/Ahem.ttf" ] && [ -f "${SRC_DIR}/third_party/test_fonts/BUILD.gn" ]; then
  echo "Stubbing //third_party/test_fonts (omitted from official Chromium -lite tarball)..."
  cat > "${SRC_DIR}/third_party/test_fonts/BUILD.gn" <<'EOF'
# Stubbed for official chromium-*-lite.tar.xz (layout test fonts omitted).
group("test_fonts") {
}
EOF
fi

# 10. Generate GN build directory using strictly system FOSS toolchains (no depot_tools).
OUT_DIR="${SRC_DIR}/out/Release_${TARGET_CPU}"
mkdir -p "${OUT_DIR}"
COMPOSE_ARGS=(
  --engine-dir "${ENGINE_DIR}"
  --target "${TARGET}"
  --profile "${PROFILE}"
  --cpu "${TARGET_CPU}"
  --out "${OUT_DIR}/args.gn"
)
if [ -n "${ANDROID_NDK_ROOT}" ]; then
  COMPOSE_ARGS+=(--android-ndk-root "${ANDROID_NDK_ROOT}")
fi
python3 "${SCRIPT_DIR}/compose_args.py" "${COMPOSE_ARGS[@]}"

CLANG_REAL="$(readlink -f "${CLANG_BIN}")"
CLANG_PREFIX="$(cd "$(dirname "${CLANG_REAL}")/.." && pwd)"
CLANG_MAJOR="$("${CLANG_BIN}" -dumpversion | cut -d. -f1)"
echo "Using system Clang: ${CLANG_BIN} (real=${CLANG_REAL}, prefix=${CLANG_PREFIX}, major=${CLANG_MAJOR})"

if [ "${TARGET}" = "android-content" ]; then
  if [ -z "${ANDROID_NDK_ROOT}" ]; then
    ANDROID_NDK_ROOT="${HOME}/.cache/pb-android-arm64-v8a-api28"
  fi
  chmod +x "${SCRIPT_DIR}/setup_foss_android_ndk.sh"
  "${SCRIPT_DIR}/setup_foss_android_ndk.sh" "${SRC_DIR}" "${ANDROID_NDK_ROOT}" "${CLANG_PREFIX}" 28
fi

{
  echo "clang_base_path = \"${CLANG_PREFIX}\""
  echo "clang_version = \"${CLANG_MAJOR}\""
} >> "${OUT_DIR}/args.gn"

if command -v rustc >/dev/null 2>&1; then
  RUST_SYSROOT="$(rustc --print sysroot)"
  RUSTC_VER="$(rustc --version)"
  echo "Using system Rust: ${RUSTC_VER} (sysroot=${RUST_SYSROOT})"
  echo "rust_sysroot_absolute = \"${RUST_SYSROOT}\"" >> "${OUT_DIR}/args.gn"
  echo "rustc_version = \"${RUSTC_VER}\"" >> "${OUT_DIR}/args.gn"
  if [ -x "${SRC_DIR}/third_party/rust-toolchain/crubit/bin/cc_bindings_from_rs" ]; then
    echo "rust_crubit_root = \"//third_party/rust-toolchain/crubit\"" >> "${OUT_DIR}/args.gn"
  fi
  # Detect extra stdlib backtrace rlibs present in official Rust Foundation stdlib
  # (e.g. addr2line, adler2, gimli, miniz_oxide) so prebuilt stdlib linking matches.
  if [ "${TARGET}" = "android-content" ]; then
    RUST_LIBDIR="$(rustc --print target-libdir --target aarch64-linux-android 2>/dev/null || rustc --print target-libdir)"
  else
    RUST_LIBDIR="$(rustc --print target-libdir)"
  fi
  EXTRA_RLIBS="$(python3 - "${RUST_LIBDIR}" <<'PY'
import os, re, sys
libdir = sys.argv[1]
present = set()
if os.path.isdir(libdir):
    for fn in os.listdir(libdir):
        m = re.match(r"^lib([0-9a-z_]+)-[0-9a-f]+\.rlib$", fn)
        if m:
            present.add(m.group(1))
candidates = ["addr2line", "adler2", "gimli", "miniz_oxide"]
found = [c for c in candidates if c in present]
print(",".join(f'"{c}"' for c in found))
PY
)"
  if [ -n "${EXTRA_RLIBS}" ]; then
    echo "added_rust_stdlib_libs = [${EXTRA_RLIBS}]" >> "${OUT_DIR}/args.gn"
    echo "Detected extra Rust stdlib rlibs: [${EXTRA_RLIBS}]"
  fi
fi
if [ -x /usr/local/pb-bindgen/bin/bindgen ] && [ -x /usr/local/pb-bindgen/bin/rustfmt ]; then
  echo "Using unified FOSS bindgen root: /usr/local/pb-bindgen"
  echo "rust_bindgen_root = \"/usr/local/pb-bindgen\"" >> "${OUT_DIR}/args.gn"
elif command -v bindgen >/dev/null 2>&1; then
  BINDGEN_REAL="$(readlink -f "$(command -v bindgen)")"
  BINDGEN_ROOT="$(cd "$(dirname "${BINDGEN_REAL}")/.." && pwd)"
  echo "Using system bindgen: ${BINDGEN_REAL} (root=${BINDGEN_ROOT})"
  echo "rust_bindgen_root = \"${BINDGEN_ROOT}\"" >> "${OUT_DIR}/args.gn"
fi

export CC="${CLANG_BIN}"
export CXX="${CLANGXX_BIN}"
export AR="${LLVM_AR_BIN}"
export NM="${LLVM_NM_BIN}"
export BUILD_CC="${CC}"
export BUILD_CXX="${CXX}"
export BUILD_AR="${AR}"
export BUILD_NM="${NM}"
export RUSTC_BOOTSTRAP=1

if [ "${TARGET}" = "linux-cef" ]; then
  (cd "${SRC_DIR}" && gn gen --script-executable="$(command -v python3)" "${OUT_DIR}")
else
  # Evaluate ONLY //pb_content:* and its transitive //content closure — skips
  # //:gn_all, //chrome, and //chrome/test completely for faster gen and a
  # strictly minimal build graph.
  (cd "${SRC_DIR}" && gn gen --script-executable="$(command -v python3)" \
    --root-target="//pb_content" \
    --root-pattern="//pb_content:*" \
    "${OUT_DIR}")
fi

# Reclaim temporary prep caches before archiving for chunked CI build jobs.
rm -rf "${WORK_DIR}/hunk-check" "${WORK_DIR}/domsubcache.tar.gz" \
       "${WORK_DIR}/uc_series_filtered" "${UC_DIR}" "${CEF_DIR}"
echo "Prepared FSDG-verified build tree at ${OUT_DIR}"
