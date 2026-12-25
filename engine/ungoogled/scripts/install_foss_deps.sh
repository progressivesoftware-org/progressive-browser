#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
# install_foss_deps.sh: provisions pure FOSS system build dependencies and
# unbundled Linux libraries on Ubuntu 24.04 (x86_64 / arm64) without any
# Google prebuilt toolchains, sysroots, or depot_tools.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../versions.env
source "${SCRIPT_DIR}/../versions.env"

FOSS_TOOLS_DIR="${HOME}/.local/pb-foss-tools"
mkdir -p "${FOSS_TOOLS_DIR}/bin"

echo "=== Freeing runner disk space ==="
sudo rm -rf \
  /usr/share/dotnet \
  /usr/local/lib/android \
  /opt/ghc \
  /opt/hostedtoolcache/CodeQL \
  /usr/share/swift \
  /usr/local/share/boost \
  /usr/local/.ghcup \
  /usr/share/miniconda || true
df -h

if ! swapon --show | grep -q '/swapfile'; then
  echo "=== Provisioning 8 GB swapfile ==="
  sudo fallocate -l 8G /swapfile
  sudo chmod 600 /swapfile
  sudo mkswap /swapfile
  sudo swapon /swapfile
fi
free -h

echo "=== Installing pure FOSS system toolchain & unbundled libraries ==="
sudo apt-get update
sudo apt-get install -y --no-install-recommends \
  ca-certificates curl gnupg lsb-release git python3 ninja-build \
  xz-utils zstd pkg-config nodejs gperf bison flex binutils bindgen \
  libglib2.0-dev libnss3-dev libnspr4-dev libatk1.0-dev libatk-bridge2.0-dev \
  libatspi2.0-dev libcups2-dev libdrm-dev libgbm-dev libpango1.0-dev \
  libcairo2-dev libdbus-1-dev libpci-dev libcap-dev libexpat1-dev libffi-dev \
  libx11-dev libxcomposite-dev libxdamage-dev libxfixes-dev libxrandr-dev \
  libxi-dev libxcursor-dev libxext-dev libxtst-dev libxkbcommon-dev \
  libxshmfence-dev libxss-dev libxt-dev libevdev-dev libinput-dev \
  libwayland-dev libegl-dev libgl-dev mesa-common-dev libgl1-mesa-dev \
  libgles2-mesa-dev libva-dev libvulkan-dev libelf-dev libbz2-dev \
  libpam0g-dev libsqlite3-dev libssl-dev libsystemd-dev uuid-dev \
  libasound2-dev libpulse-dev libudev-dev libpipewire-0.3-dev \
  libbrotli-dev libdav1d-dev libflac-dev libfontconfig-dev \
  libfreetype-dev libharfbuzz-dev libjpeg-turbo8-dev libminizip-dev \
  libpng-dev libwebp-dev libxml2-dev libxslt1-dev libopus-dev \
  zlib1g-dev libzstd-dev

# Pure-FOSS distro JS tooling (zero bundled esbuild/rollup/tsgo binaries).
sudo apt-get install -y --no-install-recommends esbuild node-typescript rollup || true
if ! command -v go >/dev/null 2>&1; then
  sudo apt-get install -y --no-install-recommends golang-go
fi

# Additional pure-FOSS host tools when cross-targeting Android (android-content).
if [ "${PB_TARGET:-}" = "android-content" ]; then
  sudo apt-get install -y --no-install-recommends \
    openjdk-17-jdk-headless aapt aidl zipalign dexdump android-sdk-platform-23
fi

# Prefer modern open-source upstream LLVM/Clang 23 (Apache-2.0, matching GNU Guix
# chromium.scm for Chromium 158 C++23 & UBSan flags) from apt.llvm.org, with
# graceful fallback to Clang 22 / 21 / distro clang.
CODENAME="$(lsb_release -cs)"
if ! command -v clang-23 >/dev/null 2>&1; then
  echo "Installing upstream FOSS LLVM/Clang 23 from apt.llvm.org (${CODENAME})..."
  if curl -fsSL --connect-timeout 20 --max-time 60 https://apt.llvm.org/llvm-snapshot.gpg.key | sudo gpg --batch --yes --dearmor -o /usr/share/keyrings/llvm-archive-keyring.gpg; then
    echo "deb [signed-by=/usr/share/keyrings/llvm-archive-keyring.gpg] https://apt.llvm.org/${CODENAME}/ llvm-toolchain-${CODENAME}-23 main" \
      | sudo tee /etc/apt/sources.list.d/llvm-23.list >/dev/null
    if sudo apt-get update && sudo apt-get install -y --no-install-recommends clang-23 lld-23 llvm-23 clang-format-23 libclang-23-dev libclang-rt-23-dev; then
      echo "Installed upstream LLVM/Clang 23 + libclang + compiler-rt."
    else
      echo "LLVM 23 repo unavailable; falling back to LLVM 21 / distro clang."
      sudo rm -f /etc/apt/sources.list.d/llvm-23.list
      echo "deb [signed-by=/usr/share/keyrings/llvm-archive-keyring.gpg] https://apt.llvm.org/${CODENAME}/ llvm-toolchain-${CODENAME}-21 main" \
        | sudo tee /etc/apt/sources.list.d/llvm-21.list >/dev/null
      if sudo apt-get update && sudo apt-get install -y --no-install-recommends clang-21 lld-21 llvm-21 clang-format-21 libclang-21-dev libclang-rt-21-dev; then
        echo "Installed upstream LLVM/Clang 21 + libclang + compiler-rt."
      else
        sudo rm -f /etc/apt/sources.list.d/llvm-21.list
        sudo apt-get update
        sudo apt-get install -y --no-install-recommends clang lld llvm clang-format libclang-dev libclang-rt-dev || \
          sudo apt-get install -y --no-install-recommends clang lld llvm clang-format
      fi
    fi
  else
    sudo apt-get install -y --no-install-recommends clang lld llvm clang-format
  fi
fi

# Ensure Chromium's build/config/clang/BUILD.gn can locate libclang_rt.builtins.a
# under lib/<triple>/libclang_rt.builtins.a even on Debian/Ubuntu's lib/linux/ layout.
CLANG_BIN="$(command -v clang-23 || command -v clang-22 || command -v clang-21 || command -v clang)"
CLANG_REAL="$(readlink -f "${CLANG_BIN}")"
CLANG_PREFIX="$(cd "$(dirname "${CLANG_REAL}")/.." && pwd)"
CLANG_MAJOR="$("${CLANG_BIN}" -dumpversion | cut -d. -f1)"
# Ensure unversioned `ld.lld` / `lld` resolve to our system LLVM lld so
# `-fuse-ld=lld` works both from /usr/bin/clang++-23 and clang_base_path.
if [ -x "${CLANG_PREFIX}/bin/ld.lld" ]; then
  sudo ln -sf "${CLANG_PREFIX}/bin/ld.lld" /usr/local/bin/ld.lld
  sudo ln -sf "${CLANG_PREFIX}/bin/lld" /usr/local/bin/lld
  if [ ! -e /usr/bin/ld.lld ]; then
    sudo ln -sf "${CLANG_PREFIX}/bin/ld.lld" /usr/bin/ld.lld
  fi
fi
UNAME_ARCH="$(uname -m)"
RT_TRIPLE="${UNAME_ARCH}-unknown-linux-gnu"
RT_LIB_ROOT="${CLANG_PREFIX}/lib/clang/${CLANG_MAJOR}/lib"
if [ ! -e "${RT_LIB_ROOT}/${RT_TRIPLE}/libclang_rt.builtins.a" ]; then
  if [ -f "${RT_LIB_ROOT}/linux/libclang_rt.builtins-${UNAME_ARCH}.a" ]; then
    sudo mkdir -p "${RT_LIB_ROOT}/${RT_TRIPLE}"
    sudo ln -sf "${RT_LIB_ROOT}/linux/libclang_rt.builtins-${UNAME_ARCH}.a" \
      "${RT_LIB_ROOT}/${RT_TRIPLE}/libclang_rt.builtins.a"
    echo "Linked compiler-rt builtins -> ${RT_LIB_ROOT}/${RT_TRIPLE}/libclang_rt.builtins.a"
  fi
fi

# Provision official Rust Foundation toolchain matching Chromium 158 (with rustc-dev
# for building FOSS Apache-2.0 Crubit cc_bindings_from_rs from source).
if [ -d "${HOME}/.cargo/bin" ]; then
  export PATH="${HOME}/.cargo/bin:${PATH}"
fi
if command -v rustup >/dev/null 2>&1 && [ -n "${PB_RUST_TOOLCHAIN:-}" ]; then
  echo "=== Provisioning official Rust Foundation toolchain ${PB_RUST_TOOLCHAIN} ==="
  rustup toolchain install "${PB_RUST_TOOLCHAIN}" --profile minimal \
    --component rustc-dev --component llvm-tools --component rustfmt
  rustup default "${PB_RUST_TOOLCHAIN}"
  if [ "${PB_TARGET:-}" = "android-content" ]; then
    rustup target add aarch64-linux-android armv7-linux-androideabi
  fi
elif ! command -v rustc >/dev/null 2>&1; then
  sudo apt-get install -y --no-install-recommends rustc cargo rustfmt
fi

# Build cryptographically pinned FOSS BSD-3-Clause `bindgen` matching Chromium 158's
# BINDGEN_REVISION (required for Rust Edition 2024 `unsafe extern "C"` blocks;
# Ubuntu 24.04's distro bindgen 0.66 predates Edition 2024).
if [ ! -x "${FOSS_TOOLS_DIR}/bin/bindgen" ]; then
  echo "=== Building pinned FOSS rust-bindgen (${PB_BINDGEN_COMMIT}) from source ==="
  BINDGEN_SRC="${RUNNER_TEMP:-/tmp}/bindgen-src"
  rm -rf "${BINDGEN_SRC}"
  mkdir -p "${BINDGEN_SRC}"
  git -C "${BINDGEN_SRC}" init -q
  git -C "${BINDGEN_SRC}" remote add origin "${PB_BINDGEN_REPO}"
  git -C "${BINDGEN_SRC}" fetch --depth 1 origin "${PB_BINDGEN_COMMIT}"
  git -C "${BINDGEN_SRC}" checkout --detach FETCH_HEAD
  GOT_BINDGEN="$(git -C "${BINDGEN_SRC}" rev-parse HEAD)"
  if [ "${GOT_BINDGEN}" != "${PB_BINDGEN_COMMIT}" ]; then
    echo "ERROR: bindgen commit mismatch: expected ${PB_BINDGEN_COMMIT}, got ${GOT_BINDGEN}" >&2
    exit 1
  fi
  (
    cd "${BINDGEN_SRC}"
    export RUSTUP_TOOLCHAIN="${PB_RUST_TOOLCHAIN:-}"
    cargo build --release -j"$(nproc)" -p bindgen-cli --bin bindgen
    install -m 0755 target/release/bindgen "${FOSS_TOOLS_DIR}/bin/bindgen"
  )
  rm -rf "${BINDGEN_SRC}"
fi

# Assemble a unified /usr/local/pb-bindgen root containing bin/bindgen,
# bin/rustfmt, and lib/ (-> system LLVM libclang.so) as required by
# Chromium 158's //build/rust/rust_bindgen_generator.gni.
sudo mkdir -p /usr/local/pb-bindgen/bin
sudo ln -sf "${FOSS_TOOLS_DIR}/bin/bindgen" /usr/local/pb-bindgen/bin/bindgen
sudo ln -sf "${FOSS_TOOLS_DIR}/bin/bindgen" /usr/local/bin/bindgen
RUSTFMT_BIN="$(rustup which rustfmt 2>/dev/null || command -v rustfmt)"
sudo ln -sf "${RUSTFMT_BIN}" /usr/local/pb-bindgen/bin/rustfmt
sudo ln -sfn "${CLANG_PREFIX}/lib" /usr/local/pb-bindgen/lib

# Build cryptographically pinned FOSS `gn` matching Chromium 158's DEPS
# (`PB_GN_COMMIT`, BSD-3-Clause) because Ubuntu 24.04's generate-ninja is too
# old while bleeding-edge gn HEAD adds newer checks incompatible with M158.
if [ ! -x "${FOSS_TOOLS_DIR}/bin/gn" ]; then
  echo "=== Building pinned FOSS gn (${PB_GN_COMMIT}) from upstream source ==="
  GN_SRC="${RUNNER_TEMP:-/tmp}/gn-src"
  rm -rf "${GN_SRC}"
  mkdir -p "${GN_SRC}"
  git -C "${GN_SRC}" init -q
  git -C "${GN_SRC}" remote add origin "${PB_GN_REPO}"
  git -C "${GN_SRC}" fetch --depth 1 origin "${PB_GN_COMMIT}"
  git -C "${GN_SRC}" checkout --detach FETCH_HEAD
  GOT_GN="$(git -C "${GN_SRC}" rev-parse HEAD)"
  if [ "${GOT_GN}" != "${PB_GN_COMMIT}" ]; then
    echo "ERROR: GN commit mismatch: expected ${PB_GN_COMMIT}, got ${GOT_GN}" >&2
    exit 1
  fi
  GN_CXX="$(command -v clang++-23 || command -v clang++-22 || command -v clang++-21 || command -v clang++ || command -v g++)"
  GN_AR="$(command -v llvm-ar-23 || command -v llvm-ar-22 || command -v llvm-ar-21 || command -v llvm-ar || command -v ar)"
  (
    cd "${GN_SRC}"
    CXX="${GN_CXX}" AR="${GN_AR}" python3 build/gen.py --no-last-commit-position
    cat > out/last_commit_position.h <<'EOF'
#ifndef OUT_LAST_COMMIT_POSITION_H_
#define OUT_LAST_COMMIT_POSITION_H_
#define LAST_COMMIT_POSITION_NUM 2300
#define LAST_COMMIT_POSITION "2300 (progressive-browser-foss)"
#endif
EOF
    ninja -C out -j"$(nproc)" gn
    install -m 0755 out/gn "${FOSS_TOOLS_DIR}/bin/gn"
  )
  rm -rf "${GN_SRC}"
fi
sudo ln -sf "${FOSS_TOOLS_DIR}/bin/gn" /usr/local/bin/gn
export PATH="/usr/local/bin:${PATH}"

# Build pure FOSS Apache-2.0 Crubit `cc_bindings_from_rs` from cryptographically
# pinned source (required by Chromium 158 Blink fonts & CBOR Rust bindings,
# matching Arch Linux PKGBUILD without any Google prebuilt toolchain blobs).
CRUBIT_OUT="${FOSS_TOOLS_DIR}/crubit"
if [ ! -x "${CRUBIT_OUT}/bin/cc_bindings_from_rs" ] || [ ! -f "${CRUBIT_OUT}/lib/third_party/crubit/BUILD.gn" ]; then
  echo "=== Building FOSS Apache-2.0 Crubit cc_bindings_from_rs (${PB_CRUBIT_COMMIT}) ==="
  CRUBIT_SRC="${RUNNER_TEMP:-/tmp}/crubit-src"
  rm -rf "${CRUBIT_SRC}" "${CRUBIT_OUT}"
  mkdir -p "${CRUBIT_SRC}"
  git -C "${CRUBIT_SRC}" init -q
  git -C "${CRUBIT_SRC}" remote add origin "${PB_CRUBIT_REPO}"
  git -C "${CRUBIT_SRC}" fetch --depth 1 origin "${PB_CRUBIT_COMMIT}"
  git -C "${CRUBIT_SRC}" checkout --detach FETCH_HEAD
  GOT_CRUBIT="$(git -C "${CRUBIT_SRC}" rev-parse HEAD)"
  if [ "${GOT_CRUBIT}" != "${PB_CRUBIT_COMMIT}" ]; then
    echo "ERROR: Crubit commit mismatch: expected ${PB_CRUBIT_COMMIT}, got ${GOT_CRUBIT}" >&2
    exit 1
  fi
  RUST_HOST_TRIPLE="$(rustc --print host-tuple 2>/dev/null || rustc -vV | awk '/^host:/ {print $2}')"
  RUST_SYSROOT_CUR="$(rustc --print sysroot)"
  RUSTC_LIBS="${RUST_SYSROOT_CUR}/lib/rustlib/${RUST_HOST_TRIPLE}/lib"
  (
    cd "${CRUBIT_SRC}"
    # Remove Crubit's unpinned rust-toolchain.toml (`channel = "nightly"`) so
    # cargo uses our exact pinned Rust Foundation toolchain (${PB_RUST_TOOLCHAIN})
    # matching Chromium 158's RUST_REVISION & CRUBIT_REVISION.
    rm -f rust-toolchain.toml
    export RUSTUP_TOOLCHAIN="${PB_RUST_TOOLCHAIN:-}"
    export RUSTC_BOOTSTRAP=1
    export RUSTFLAGS="-Clink-args=-Wl,-z,origin -Clink-args=-Wl,-rpath,${RUSTC_LIBS} -Clink-args=-Wl,-rpath,${RUST_SYSROOT_CUR}/lib"
    echo "Building Crubit with: $(rustc --version)"
    cargo build --release -j"$(nproc)" -p cc_bindings_from_rs --bin cc_bindings_from_rs
    mkdir -p "${CRUBIT_OUT}/bin" "${CRUBIT_OUT}/lib/third_party/crubit"
    install -m 0755 target/release/cc_bindings_from_rs "${CRUBIT_OUT}/bin/cc_bindings_from_rs"
    cp -a BUILD.gn LICENSE crubit.gni support "${CRUBIT_OUT}/lib/third_party/crubit/"
  )
  rm -rf "${CRUBIT_SRC}"
fi
sudo ln -sfn "${CRUBIT_OUT}" /usr/local/pb-crubit

echo "=== Toolchain Summary ==="
for c in clang-23 clang-22 clang-21 clang; do
  if command -v "${c}" >/dev/null 2>&1; then
    "${c}" --version | head -n 2
    break
  fi
done
gn --version
ninja --version
node --version
rustc --version
bindgen --version
/usr/local/pb-crubit/bin/cc_bindings_from_rs --help | head -n 3
