#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
# setup_foss_android_ndk.sh: populates Chromium 158's expected
# //third_party/android_toolchain/ndk layout using strictly pure-FOSS
# source-built components from j4niwzis/minimal-android-ndk.cpp + system
# LLVM/Clang + system OpenJDK + system aapt2 (zero Google binary NDK/SDK).
#
# Invoked strictly AFTER audit_fsdg_sources.py verifies 0 blobs in src/.
set -euo pipefail

SRC_DIR="${1:?usage: setup_foss_android_ndk.sh <src_dir> <mandk_root> <clang_prefix> [api_level]}"
MANDK_ROOT="${2:?missing mandk_root}"
CLANG_PREFIX="${3:?missing clang_prefix}"
API_LEVEL="${4:-29}"

if [ ! -d "${MANDK_ROOT}/sysroot/usr/include" ]; then
  echo "ERROR: pure-FOSS minimal-android-ndk sysroot not found at ${MANDK_ROOT}/sysroot" >&2
  exit 1
fi

NDK_DIR="${SRC_DIR}/third_party/android_toolchain/ndk"
PREBUILT="${NDK_DIR}/toolchains/llvm/prebuilt/linux-x86_64"
SYSROOT_DST="${PREBUILT}/sysroot"

echo "=== Building pure-FOSS Android NDK layout shim at ${NDK_DIR} ==="
echo "  MANDK_ROOT:   ${MANDK_ROOT}"
echo "  CLANG_PREFIX: ${CLANG_PREFIX}"
echo "  API_LEVEL:    ${API_LEVEL}"

ensure_symlink() {
  local src="$1" dst="$2"
  if [ -L "${dst}" ] && [ "$(readlink "${dst}")" = "${src}" ]; then
    return 0
  fi
  rm -rf "${dst}"
  ln -sfn "${src}" "${dst}"
}

mkdir -p "${SYSROOT_DST}/usr/lib"

if [ ! -f "${NDK_DIR}/source.properties" ]; then
  cat > "${NDK_DIR}/source.properties" <<'EOF'
Pkg.Desc = Progressive Browser Pure-FOSS AOSP NDK (minimal-android-ndk.cpp)
Pkg.Revision = 28.0.0
EOF
fi

ensure_symlink "${CLANG_PREFIX}/bin" "${PREBUILT}/bin"
ensure_symlink "${CLANG_PREFIX}/lib" "${PREBUILT}/lib64"

# Populate sysroot/usr/include as a directory of per-entry symlinks so we can
# expose pure-FOSS ICU C headers (<unicode/*.h> used via dlopen by Skia's
# SkFontMgr_android_ndk.cpp), Vulkan headers, and AOSP API 36/37 weak-import
# media headers (<media/NdkMediaCodecInfo.h>, <media/NdkMediaCodecStore.h>)
# without mutating the cached minimal-android-ndk sysroot.
if [ -L "${SYSROOT_DST}/usr/include" ]; then
  rm -f "${SYSROOT_DST}/usr/include"
fi
mkdir -p "${SYSROOT_DST}/usr/include"
for inc_item in "${MANDK_ROOT}/sysroot/usr/include/"*; do
  [ -e "${inc_item}" ] || continue
  base="$(basename "${inc_item}")"
  if [ "${base}" = "media" ]; then
    if [ -L "${SYSROOT_DST}/usr/include/media" ]; then
      rm -f "${SYSROOT_DST}/usr/include/media"
    fi
    mkdir -p "${SYSROOT_DST}/usr/include/media"
    for mitem in "${inc_item}/"*; do
      [ -e "${mitem}" ] || continue
      ensure_symlink "${mitem}" "${SYSROOT_DST}/usr/include/media/$(basename "${mitem}")"
    done
  elif [ "${base}" = "android" ]; then
    if [ -L "${SYSROOT_DST}/usr/include/android" ]; then
      rm -f "${SYSROOT_DST}/usr/include/android"
    fi
    mkdir -p "${SYSROOT_DST}/usr/include/android"
    for aitem in "${inc_item}/"*; do
      [ -e "${aitem}" ] || continue
      abase="$(basename "${aitem}")"
      case "${abase}" in
        hardware_buffer.h|data_space.h|native_window.h|keycodes.h)
          # Managed below with AOSP API 35/36 enum backports (mtime-preserving).
          ;;
        *)
          ensure_symlink "${aitem}" "${SYSROOT_DST}/usr/include/android/${abase}"
          ;;
      esac
    done
  elif [ "${base}" = "linux" ]; then
    if [ -L "${SYSROOT_DST}/usr/include/linux" ]; then
      rm -f "${SYSROOT_DST}/usr/include/linux"
    fi
    mkdir -p "${SYSROOT_DST}/usr/include/linux"
    for litem in "${inc_item}/"*; do
      [ -e "${litem}" ] || continue
      lbase="$(basename "${litem}")"
      if [ "${lbase}" != "userfaultfd.h" ]; then
        ensure_symlink "${litem}" "${SYSROOT_DST}/usr/include/linux/${lbase}"
      fi
    done
  else
    ensure_symlink "${inc_item}" "${SYSROOT_DST}/usr/include/${base}"
  fi
done
# Backport Linux 6.8 UFFDIO_MOVE UAPI definitions (used by Chromium 158
# sandbox/linux/seccomp-bpf-helpers/baseline_policy_android.cc) into copied
# linux/userfaultfd.h (mtime-preserving).
python3 - "${MANDK_ROOT}/sysroot/usr/include/linux/userfaultfd.h" "${SYSROOT_DST}/usr/include/linux/userfaultfd.h" <<'PY'
import os, sys
src, dst = sys.argv[1:3]
if os.path.isfile(src):
    if not (os.path.isfile(dst) and not os.path.islink(dst) and "UFFDIO_MOVE" in open(dst, encoding="utf-8", errors="ignore").read()):
        if os.path.islink(dst):
            os.unlink(dst)
        txt = open(src, encoding="utf-8").read()
        if "UFFDIO_MOVE" not in txt:
            replacements = [
                ("#define _UFFDIO_ZEROPAGE (0x04)", "#define _UFFDIO_ZEROPAGE (0x04)\n#define _UFFDIO_MOVE (0x05)"),
                ("#define UFFDIO_ZEROPAGE _IOWR(UFFDIO, _UFFDIO_ZEROPAGE, struct uffdio_zeropage)",
                 "#define UFFDIO_ZEROPAGE _IOWR(UFFDIO, _UFFDIO_ZEROPAGE, struct uffdio_zeropage)\n#define UFFDIO_MOVE _IOWR(UFFDIO, _UFFDIO_MOVE, struct uffdio_move)"),
                ("#define UFFD_FEATURE_WP_ASYNC (1 << 15)", "#define UFFD_FEATURE_WP_ASYNC (1 << 15)\n#define UFFD_FEATURE_MOVE (1 << 16)"),
                ("#define UFFD_USER_MODE_ONLY 1",
                 "struct uffdio_move {\n  __u64 dst;\n  __u64 src;\n  __u64 len;\n"
                 "#define UFFDIO_MOVE_MODE_DONTWAKE ((__u64) 1 << 0)\n"
                 "#define UFFDIO_MOVE_MODE_ALLOW_SRC_HOLES ((__u64) 1 << 1)\n"
                 "  __u64 mode;\n  __s64 move;\n};\n#define UFFD_USER_MODE_ONLY 1"),
            ]
            for old, new in replacements:
                assert old in txt, f"Expected anchor not found in {src}: {old!r}"
                txt = txt.replace(old, new, 1)
        with open(dst, "w", encoding="utf-8") as f:
            f.write(txt)
        st = os.stat(src)
        os.utime(dst, (st.st_atime, st.st_mtime))
        print("  Backported Linux 6.8 UFFDIO_MOVE UAPI into linux/userfaultfd.h")
PY
# Backport pure-FOSS AOSP API 35/36 enum constants into copied android/*.h headers
# (preserves mtime across chunk restores once patched).
python3 - "${MANDK_ROOT}/sysroot/usr/include/android" "${SYSROOT_DST}/usr/include/android" <<'PY'
import os, shutil, sys

src_dir, dst_dir = sys.argv[1:3]
patches = [
    (
        "hardware_buffer.h",
        "AHARDWAREBUFFER_FORMAT_YCbCr_P210",
        "    AHARDWAREBUFFER_FORMAT_YCbCr_P010               = 0x36,",
        "    AHARDWAREBUFFER_FORMAT_YCbCr_P010               = 0x36,\n"
        "    AHARDWAREBUFFER_FORMAT_YCbCr_P210               = 0x3c,",
    ),
    (
        "data_space.h",
        "ADATASPACE_DISPLAY_BT2020",
        "    ADATASPACE_BT2020_ITU_HLG = 302383104, // ADATASPACE_STANDARD_BT2020 | ADATASPACE_TRANSFER_HLG |\n"
        "                                           // ADATASPACE_RANGE_LIMITED",
        "    ADATASPACE_BT2020_ITU_HLG = 302383104, // ADATASPACE_STANDARD_BT2020 | ADATASPACE_TRANSFER_HLG |\n"
        "                                           // ADATASPACE_RANGE_LIMITED\n"
        "    ADATASPACE_DISPLAY_BT2020 = 142999552,",
    ),
    (
        "native_window.h",
        "ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_GTE",
        "    ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE = 1",
        "    ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE = 1,\n"
        "    ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_GTE = 2",
    ),
    (
        "keycodes.h",
        "AKEYCODE_F24",
        "    AKEYCODE_SCREENSHOT = 318,",
        "    AKEYCODE_SCREENSHOT = 318,\n"
        "    AKEYCODE_DICTATE = 319,\n"
        "    AKEYCODE_NEW = 320,\n"
        "    AKEYCODE_CLOSE = 321,\n"
        "    AKEYCODE_DO_NOT_DISTURB = 322,\n"
        "    AKEYCODE_PRINT = 323,\n"
        "    AKEYCODE_LOCK = 324,\n"
        "    AKEYCODE_FULLSCREEN = 325,\n"
        "    AKEYCODE_F13 = 326,\n"
        "    AKEYCODE_F14 = 327,\n"
        "    AKEYCODE_F15 = 328,\n"
        "    AKEYCODE_F16 = 329,\n"
        "    AKEYCODE_F17 = 330,\n"
        "    AKEYCODE_F18 = 331,\n"
        "    AKEYCODE_F19 = 332,\n"
        "    AKEYCODE_F20 = 333,\n"
        "    AKEYCODE_F21 = 334,\n"
        "    AKEYCODE_F22 = 335,\n"
        "    AKEYCODE_F23 = 336,\n"
        "    AKEYCODE_F24 = 337,",
    ),
]
for fn, marker, needle, repl in patches:
    src = os.path.join(src_dir, fn)
    dst = os.path.join(dst_dir, fn)
    if not os.path.isfile(src):
        continue
    if os.path.isfile(dst) and not os.path.islink(dst) and marker in open(dst, encoding="utf-8", errors="ignore").read():
        continue
    if os.path.islink(dst):
        os.unlink(dst)
    txt = open(src, encoding="utf-8").read()
    if marker not in txt:
        assert needle in txt, f"Expected anchor not found in {src}: {needle!r}"
        txt = txt.replace(needle, repl, 1)
    with open(dst, "w", encoding="utf-8") as f:
        f.write(txt)
    st = os.stat(src)
    os.utime(dst, (st.st_atime, st.st_mtime))
    print(f"  Backported AOSP API 35/36 enum ({marker}) into android/{fn}")
PY
if [ -d "${SRC_DIR}/third_party/icu/source/common/unicode" ]; then
  ensure_symlink "${SRC_DIR}/third_party/icu/source/common/unicode" "${SYSROOT_DST}/usr/include/unicode"
  echo "  Linked sysroot/usr/include/unicode -> third_party/icu/source/common/unicode"
fi
if [ -d "${SRC_DIR}/third_party/vulkan-headers/src/include/vulkan" ] && [ ! -e "${SYSROOT_DST}/usr/include/vulkan" ]; then
  ensure_symlink "${SRC_DIR}/third_party/vulkan-headers/src/include/vulkan" "${SYSROOT_DST}/usr/include/vulkan"
fi
if [ -d "${SYSROOT_DST}/usr/include/media" ]; then
  if [ ! -f "${SYSROOT_DST}/usr/include/media/NdkMediaCodecInfo.h" ]; then
    cat > "${SYSROOT_DST}/usr/include/media/NdkMediaCodecInfo.h" <<'EOF'
#ifndef _PB_NDK_MEDIA_CODEC_INFO_H
#define _PB_NDK_MEDIA_CODEC_INFO_H
#include <stddef.h>
#include <stdint.h>
#include <sys/cdefs.h>
#include <android/versioning.h>
#include <media/NdkMediaError.h>

__BEGIN_DECLS

typedef struct AMediaCodecInfo AMediaCodecInfo;
typedef struct ACodecEncoderCapabilities ACodecEncoderCapabilities;

media_status_t AMediaCodecInfo_getEncoderCapabilities(
    const AMediaCodecInfo* info,
    const ACodecEncoderCapabilities** outEncoderCaps) __INTRODUCED_IN(36);

media_status_t ACodecEncoderCapabilities_getSupportedLayeringSchemas(
    const ACodecEncoderCapabilities* caps,
    const char* const** outSchemas,
    size_t* outCount) __INTRODUCED_IN(37);

__END_DECLS
#endif
EOF
    touch -r "${MANDK_ROOT}/sysroot/usr/include/media/NdkMediaCodec.h" "${SYSROOT_DST}/usr/include/media/NdkMediaCodecInfo.h" 2>/dev/null || true
    echo "  Created weak-import API 36/37 stub media/NdkMediaCodecInfo.h"
  fi
  if [ ! -f "${SYSROOT_DST}/usr/include/media/NdkMediaCodecStore.h" ]; then
    cat > "${SYSROOT_DST}/usr/include/media/NdkMediaCodecStore.h" <<'EOF'
#ifndef _PB_NDK_MEDIA_CODEC_STORE_H
#define _PB_NDK_MEDIA_CODEC_STORE_H
#include <sys/cdefs.h>
#include <android/versioning.h>
#include <media/NdkMediaCodecInfo.h>
#include <media/NdkMediaError.h>

__BEGIN_DECLS

media_status_t AMediaCodecStore_getCodecInfo(
    const char* name,
    const AMediaCodecInfo** outCodecInfo) __INTRODUCED_IN(36);

__END_DECLS
#endif
EOF
    touch -r "${MANDK_ROOT}/sysroot/usr/include/media/NdkMediaCodec.h" "${SYSROOT_DST}/usr/include/media/NdkMediaCodecStore.h" 2>/dev/null || true
    echo "  Created weak-import API 36 stub media/NdkMediaCodecStore.h"
  fi
fi

# Mirror per-triple sysroot libs and expose API level aliases (21..35) so
# --target=aarch64-linux-android28 finds our AOSP CRT/stubs cleanly.
for triple_dir in "${MANDK_ROOT}/sysroot/usr/lib/"*; do
  [ -d "${triple_dir}" ] || continue
  triple="$(basename "${triple_dir}")"
  mkdir -p "${SYSROOT_DST}/usr/lib/${triple}"
  # Symlink top-level libraries/files in triple dir (preserving mtime if unchanged)
  for item in "${triple_dir}/"*; do
    [ -e "${item}" ] || continue
    base="$(basename "${item}")"
    ensure_symlink "${item}" "${SYSROOT_DST}/usr/lib/${triple}/${base}"
  done
  # Find highest built numeric API directory inside minimal-android-ndk sysroot
  src_api_dir=""
  for cand in "${triple_dir}/"[0-9]*; do
    if [ -d "${cand}" ]; then
      src_api_dir="${cand}"
    fi
  done
  if [ -n "${src_api_dir}" ]; then
    for api in 21 24 26 27 28 29 30 31 33 34 35 "${API_LEVEL}"; do
      if [ ! -e "${SYSROOT_DST}/usr/lib/${triple}/${api}" ]; then
        ensure_symlink "${src_api_dir}" "${SYSROOT_DST}/usr/lib/${triple}/${api}"
      fi
    done
    echo "  Linked ${triple} API aliases -> ${src_api_dir}"
  fi
  # Chromium //base links `-latomic` unconditionally on Android; on AArch64
  # atomics are emitted inline/via compiler-rt, so provide an empty libatomic.a
  # if minimal-android-ndk does not ship one (preserve mtime across chunks).
  if [ ! -e "${SYSROOT_DST}/usr/lib/${triple}/libatomic.a" ] && [ -x "${CLANG_PREFIX}/bin/llvm-ar" ]; then
    "${CLANG_PREFIX}/bin/llvm-ar" rcs "${SYSROOT_DST}/usr/lib/${triple}/libatomic.a"
    echo "  Created stub ${triple}/libatomic.a (AArch64 inline/compiler-rt atomics)"
  fi
  # Distro Clang defaults to CLANG_DEFAULT_RTLIB=libgcc and passes `-lgcc` to
  # ld.lld on --target=aarch64-linux-android28 even with --unwindlib=none.
  # Point libgcc.a at source-built compiler-rt Android builtins (static archive
  # so ld.lld pulls only unresolved builtins with zero duplicate symbols).
  if [ ! -e "${SYSROOT_DST}/usr/lib/${triple}/libgcc.a" ]; then
    RT_BUILTINS="$(find "${MANDK_ROOT}" -name 'libclang_rt.builtins-*-android.a' -type f 2>/dev/null | head -n 1 || true)"
    if [ -n "${RT_BUILTINS}" ]; then
      ensure_symlink "${RT_BUILTINS}" "${SYSROOT_DST}/usr/lib/${triple}/libgcc.a"
      echo "  Linked ${triple}/libgcc.a -> ${RT_BUILTINS}"
    elif [ -x "${CLANG_PREFIX}/bin/llvm-ar" ]; then
      "${CLANG_PREFIX}/bin/llvm-ar" rcs "${SYSROOT_DST}/usr/lib/${triple}/libgcc.a"
      echo "  Created stub ${triple}/libgcc.a"
    fi
  fi
done

# Link source-built compiler-rt Android builtins (if present in minimal-android-ndk)
# into Chromium's system Clang resource dir so //build/config/clang resolves them.
CLANG_MAJOR="$("${CLANG_PREFIX}/bin/clang" -dumpversion | cut -d. -f1)"
RT_LINUX_DIR="${CLANG_PREFIX}/lib/clang/${CLANG_MAJOR}/lib/linux"
while IFS= read -r rt_lib; do
  [ -f "${rt_lib}" ] || continue
  base="$(basename "${rt_lib}")"
  if [ ! -e "${RT_LINUX_DIR}/${base}" ]; then
    sudo mkdir -p "${RT_LINUX_DIR}"
    sudo ln -sfn "${rt_lib}" "${RT_LINUX_DIR}/${base}"
    echo "  Linked compiler-rt -> ${RT_LINUX_DIR}/${base}"
  fi
done < <(find "${MANDK_ROOT}" -name 'libclang_rt.*-android.a' -type f 2>/dev/null || true)

# Point Chromium's //third_party/jdk/current to system FOSS OpenJDK (verified to provide javap).
JAVAP_BIN="$(command -v javap 2>/dev/null || find /usr/lib/jvm -path '*/bin/javap' -type f 2>/dev/null | head -n 1 || true)"
if [ -n "${JAVAP_BIN}" ]; then
  JAVAP_REAL="$(readlink -f "${JAVAP_BIN}")"
  JDK_HOME="$(cd "$(dirname "${JAVAP_REAL}")/.." && pwd)"
  mkdir -p "${SRC_DIR}/third_party/jdk"
  rm -rf "${SRC_DIR}/third_party/jdk/current"
  ln -sfn "${JDK_HOME}" "${SRC_DIR}/third_party/jdk/current"
  test -x "${SRC_DIR}/third_party/jdk/current/bin/javap"
  echo "  Linked FOSS OpenJDK -> ${JDK_HOME} (verified javap)"
fi

# Point Chromium's Android SDK build-tools and platform android.jar paths
# to distro pure-FOSS AOSP tools (aidl, aapt2, zipalign, dexdump, android.jar).
SDK_BUILD_TOOLS="${SRC_DIR}/third_party/android_sdk/public/build-tools/37.0.0"
SDK_PLATFORM_DIR="${SRC_DIR}/third_party/android_sdk/public/platforms/android-37.2"
mkdir -p "${SDK_BUILD_TOOLS}" "${SDK_PLATFORM_DIR}"

if command -v aapt2 >/dev/null 2>&1; then
  mkdir -p "${SRC_DIR}/third_party/android_build_tools/aapt2/cipd"
  ln -sfn "$(command -v aapt2)" "${SRC_DIR}/third_party/android_build_tools/aapt2/cipd/aapt2"
  ln -sfn "$(command -v aapt2)" "${SDK_BUILD_TOOLS}/aapt2"
  echo "  Linked system aapt2 -> $(command -v aapt2)"
fi
if command -v aidl >/dev/null 2>&1; then
  AIDL_BIN="$(command -v aidl)"
  if [ ! -f "${SDK_BUILD_TOOLS}/aidl" ] || ! grep -q "PB_FOSS_AIDL_SHIM" "${SDK_BUILD_TOOLS}/aidl" 2>/dev/null; then
    rm -f "${SDK_BUILD_TOOLS}/aidl"
    cat > "${SDK_BUILD_TOOLS}/aidl" <<EOF
#!/usr/bin/env bash
# PB_FOSS_AIDL_SHIM: strips --omit_invocation when distro AOSP aidl (< Android 12) does not recognize it.
set -euo pipefail
args=()
for a in "\$@"; do
  if [ "\$a" = "--omit_invocation" ]; then
    continue
  fi
  args+=("\$a")
done
exec "${AIDL_BIN}" "\${args[@]}"
EOF
    chmod +x "${SDK_BUILD_TOOLS}/aidl"
    echo "  Installed FOSS aidl shim -> ${AIDL_BIN}"
  else
    echo "  Reusing existing FOSS aidl shim (mtime preserved)"
  fi
fi
for tool in zipalign dexdump; do
  if command -v "${tool}" >/dev/null 2>&1; then
    ln -sfn "$(command -v "${tool}")" "${SDK_BUILD_TOOLS}/${tool}"
    echo "  Linked system ${tool} -> $(command -v "${tool}")"
  fi
done
if command -v protoc >/dev/null 2>&1; then
  mkdir -p "${SRC_DIR}/third_party/android_build_tools/protoc/cipd"
  ln -sfn "$(command -v protoc)" "${SRC_DIR}/third_party/android_build_tools/protoc/cipd/protoc"
  echo "  Linked system protoc -> $(command -v protoc)"
fi
FOSS_ANDROID_JAR=""
for cand in \
  /usr/lib/android-sdk/platforms/android-*/android.jar \
  /usr/share/java/android-23.jar \
  /usr/share/java/android.jar; do
  if [ -f "${cand}" ]; then
    FOSS_ANDROID_JAR="${cand}"
    break
  fi
done
if [ -n "${FOSS_ANDROID_JAR}" ]; then
  # Copy distro FOSS AOSP android.jar and augment it with source-compiled
  # AOSP API 28..35 JNI stub classes (android.window.InputTransferToken,
  # android.os.Process.isIsolated, android.view.Surface(SurfaceControl))
  # using system OpenJDK javac/jar so generate_jar_jni produces API 35-compatible
  # headers and overload names. Preserve existing augmented jar (and its mtime)
  # across chunk restores.
  if [ ! -f "${SDK_PLATFORM_DIR}/android.jar" ] \
     || ! javap -cp "${SDK_PLATFORM_DIR}/android.jar" android.window.InputTransferToken >/dev/null 2>&1 \
     || ! javap -cp "${SDK_PLATFORM_DIR}/android.jar" android.os.Process 2>/dev/null | grep -q 'isIsolated()' \
     || ! javap -cp "${SDK_PLATFORM_DIR}/android.jar" android.view.Surface 2>/dev/null | grep -q 'SurfaceControl'; then
    cp -f "${FOSS_ANDROID_JAR}" "${SDK_PLATFORM_DIR}/android.jar"
    if command -v javac >/dev/null 2>&1 && command -v jar >/dev/null 2>&1; then
      STUB_TMP="$(mktemp -d)"
      mkdir -p "${STUB_TMP}/src/android/window" "${STUB_TMP}/src/android/view" "${STUB_TMP}/src/android/os" "${STUB_TMP}/cls"
      cat > "${STUB_TMP}/src/android/window/InputTransferToken.java" <<'EOF'
package android.window;
import android.os.IBinder;
import android.os.Parcel;
import android.os.Parcelable;
public final class InputTransferToken implements Parcelable {
  public final long mNativeObject = 0L;
  public InputTransferToken(IBinder token) {}
  public InputTransferToken() {}
  public IBinder getToken() { return null; }
  public int describeContents() { return 0; }
  public void writeToParcel(Parcel dest, int flags) {}
  public int hashCode() { return 0; }
  public boolean equals(Object obj) { return false; }
  public static final Creator<InputTransferToken> CREATOR = new Creator<InputTransferToken>() {
    public InputTransferToken createFromParcel(Parcel in) { return null; }
    public InputTransferToken[] newArray(int size) { return new InputTransferToken[size]; }
  };
}
EOF
      cat > "${STUB_TMP}/src/android/view/SurfaceControl.java" <<'EOF'
package android.view;
import android.os.Parcel;
import android.os.Parcelable;
public final class SurfaceControl implements Parcelable {
  public SurfaceControl() {}
  public void release() {}
  public boolean isValid() { return false; }
  public int describeContents() { return 0; }
  public void writeToParcel(Parcel dest, int flags) {}
  public static final Creator<SurfaceControl> CREATOR = new Creator<SurfaceControl>() {
    public SurfaceControl createFromParcel(Parcel in) { return null; }
    public SurfaceControl[] newArray(int size) { return new SurfaceControl[size]; }
  };
}
EOF
      cat > "${STUB_TMP}/src/android/view/Surface.java" <<'EOF'
package android.view;
import android.graphics.Canvas;
import android.graphics.Rect;
import android.graphics.SurfaceTexture;
import android.os.Parcel;
import android.os.Parcelable;
public class Surface implements Parcelable {
  public static class OutOfResourcesException extends RuntimeException {
    public OutOfResourcesException() {}
    public OutOfResourcesException(String name) { super(name); }
  }
  public Surface(SurfaceTexture surfaceTexture) {}
  public Surface(SurfaceControl from) {}
  public void release() {}
  public boolean isValid() { return false; }
  public Canvas lockCanvas(Rect inOutDirty) throws OutOfResourcesException, IllegalArgumentException { return null; }
  public Canvas lockHardwareCanvas() { return null; }
  public void unlockCanvasAndPost(Canvas canvas) {}
  public void unlockCanvas(Canvas canvas) {}
  public int describeContents() { return 0; }
  public void readFromParcel(Parcel source) {}
  public void writeToParcel(Parcel dest, int flags) {}
  public String toString() { return ""; }
  protected void finalize() throws Throwable { super.finalize(); }
  public static final Creator<Surface> CREATOR = new Creator<Surface>() {
    public Surface createFromParcel(Parcel in) { return null; }
    public Surface[] newArray(int size) { return new Surface[size]; }
  };
}
EOF
      cat > "${STUB_TMP}/src/android/os/Process.java" <<'EOF'
package android.os;
public class Process {
  public static final int FIRST_APPLICATION_UID = 10000;
  public static final int LAST_APPLICATION_UID = 19999;
  public static final int INVALID_UID = -1;
  public static final int PHONE_UID = 1001;
  public static final int ROOT_UID = 0;
  public static final int SHELL_UID = 2000;
  public static final int SYSTEM_UID = 1000;
  public static final int SIGNAL_KILL = 9;
  public static final int SIGNAL_QUIT = 3;
  public static final int SIGNAL_USR1 = 10;
  public static final int THREAD_PRIORITY_AUDIO = -16;
  public static final int THREAD_PRIORITY_BACKGROUND = 10;
  public static final int THREAD_PRIORITY_DEFAULT = 0;
  public static final int THREAD_PRIORITY_DISPLAY = -4;
  public static final int THREAD_PRIORITY_FOREGROUND = -2;
  public static final int THREAD_PRIORITY_LESS_FAVORABLE = 1;
  public static final int THREAD_PRIORITY_LOWEST = 19;
  public static final int THREAD_PRIORITY_MORE_FAVORABLE = -1;
  public static final int THREAD_PRIORITY_URGENT_AUDIO = -19;
  public static final int THREAD_PRIORITY_URGENT_DISPLAY = -8;
  public static final int THREAD_PRIORITY_VIDEO = -10;
  public Process() {}
  public static final long getElapsedCpuTime() { return 0L; }
  public static final long getStartElapsedRealtime() { return 0L; }
  public static final long getStartUptimeMillis() { return 0L; }
  public static final long getStartRequestedElapsedRealtime() { return 0L; }
  public static final long getStartRequestedUptimeMillis() { return 0L; }
  public static final boolean is64Bit() { return true; }
  public static final int myPid() { return 0; }
  public static final int myTid() { return 0; }
  public static final int myUid() { return 0; }
  public static UserHandle myUserHandle() { return null; }
  public static boolean isApplicationUid(int uid) { return false; }
  public static final boolean isIsolated() { return false; }
  public static boolean isIsolatedUid(int uid) { return false; }
  public static boolean isSdkSandbox() { return false; }
  public static final int getUidForName(String name) { return -1; }
  public static final int getGidForName(String name) { return -1; }
  public static final void setThreadPriority(int tid, int priority) throws IllegalArgumentException, SecurityException {}
  public static final int[] getExclusiveCores() { return new int[0]; }
  public static final void setThreadPriority(int priority) throws IllegalArgumentException, SecurityException {}
  public static final int getThreadPriority(int tid) throws IllegalArgumentException { return 0; }
  public static final boolean supportsProcesses() { return true; }
  public static final void killProcess(int pid) {}
  public static final void sendSignal(int pid, int signal) {}
  public static String myProcessName() { return ""; }
}
EOF
      javac -sourcepath "${STUB_TMP}/src" -cp "${SDK_PLATFORM_DIR}/android.jar" -d "${STUB_TMP}/cls" \
        "${STUB_TMP}/src/android/window/InputTransferToken.java" \
        "${STUB_TMP}/src/android/view/SurfaceControl.java" \
        "${STUB_TMP}/src/android/view/Surface.java" \
        "${STUB_TMP}/src/android/os/Process.java"
      jar uf "${SDK_PLATFORM_DIR}/android.jar" -C "${STUB_TMP}/cls" android
      rm -rf "${STUB_TMP}"
      javap -cp "${SDK_PLATFORM_DIR}/android.jar" android.window.InputTransferToken >/dev/null
      javap -cp "${SDK_PLATFORM_DIR}/android.jar" android.os.Process | grep -q 'isIsolated()'
      javap -cp "${SDK_PLATFORM_DIR}/android.jar" android.view.Surface | grep -q 'SurfaceControl'
      echo "  Augmented FOSS AOSP android.jar (${FOSS_ANDROID_JAR}) with API 28..35 stubs (InputTransferToken, Process.isIsolated, Surface(SurfaceControl))"
    else
      echo "  Copied FOSS AOSP android.jar -> ${FOSS_ANDROID_JAR}"
    fi
  else
    echo "  Reusing existing augmented FOSS AOSP android.jar (mtime preserved)"
  fi
  mkdir -p "${SRC_DIR}/third_party/android_system_sdk/cipd"
  ln -sfn "${SDK_PLATFORM_DIR}/android.jar" "${SRC_DIR}/third_party/android_system_sdk/cipd/android_system.jar"
fi
FOSS_FRAMEWORK_AIDL=""
for cand in \
  /usr/lib/android-sdk/platforms/android-*/framework.aidl \
  /usr/share/android-sdk/platforms/android-*/framework.aidl; do
  if [ -f "${cand}" ]; then
    FOSS_FRAMEWORK_AIDL="${cand}"
    break
  fi
done
if [ ! -f "${SDK_PLATFORM_DIR}/framework.aidl" ] || ! grep -q "android\.window\.InputTransferToken" "${SDK_PLATFORM_DIR}/framework.aidl" 2>/dev/null; then
  rm -f "${SDK_PLATFORM_DIR}/framework.aidl"
  if [ -n "${FOSS_FRAMEWORK_AIDL}" ]; then
    cp -f "${FOSS_FRAMEWORK_AIDL}" "${SDK_PLATFORM_DIR}/framework.aidl"
    printf '\n// AOSP API 35+ parcelables needed by Chromium 158 //content AIDL\nparcelable android.window.InputTransferToken;\n' \
      >> "${SDK_PLATFORM_DIR}/framework.aidl"
    echo "  Augmented FOSS AOSP framework.aidl (${FOSS_FRAMEWORK_AIDL}) with android.window.InputTransferToken"
  else
    cat > "${SDK_PLATFORM_DIR}/framework.aidl" <<'EOF'
// Minimal FOSS AOSP framework parcelable declarations for aidl preprocessing.
parcelable android.content.ComponentName;
parcelable android.content.Intent;
parcelable android.graphics.Rect;
parcelable android.net.Uri;
parcelable android.os.Bundle;
parcelable android.os.Messenger;
parcelable android.os.ParcelFileDescriptor;
parcelable android.os.ResultReceiver;
parcelable android.view.Surface;
parcelable android.window.InputTransferToken;
EOF
    echo "  Generated minimal FOSS framework.aidl -> ${SDK_PLATFORM_DIR}/framework.aidl"
  fi
else
  echo "  Reusing existing augmented FOSS framework.aidl (mtime preserved)"
fi

# Ensure build/config/gclient_args.gni declares checkout_android = true
# without touching its mtime across chunk restores (avoids ninja gn regen).
GCLIENT_ARGS="${SRC_DIR}/build/config/gclient_args.gni"
mkdir -p "$(dirname "${GCLIENT_ARGS}")"
if [ -f "${GCLIENT_ARGS}" ] && grep -qxE '[[:space:]]*checkout_android[[:space:]]*=[[:space:]]*true[[:space:]]*' "${GCLIENT_ARGS}"; then
  echo "  Preserving existing checkout_android = true in ${GCLIENT_ARGS} (mtime preserved)"
elif [ -f "${GCLIENT_ARGS}" ]; then
  python3 - "${GCLIENT_ARGS}" <<'PY'
import re, sys
p = sys.argv[1]
txt = open(p, encoding="utf-8").read()
if re.search(r"^\s*checkout_android\s*=", txt, re.M):
    txt = re.sub(r"^\s*checkout_android\s*=.*$", "checkout_android = true", txt, flags=re.M)
else:
    txt += "\ncheckout_android = true\n"
open(p, "w", encoding="utf-8").write(txt)
PY
  echo "  Set checkout_android = true in ${GCLIENT_ARGS}"
else
  printf 'checkout_android = true\n' > "${GCLIENT_ARGS}"
  echo "  Created ${GCLIENT_ARGS} with checkout_android = true"
fi
