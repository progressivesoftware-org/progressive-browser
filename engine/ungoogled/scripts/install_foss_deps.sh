#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
# install_foss_deps.sh: provisions pure FOSS system build dependencies and
# unbundled Linux libraries on Ubuntu 24.04 (x86_64 / arm64) without any
# Google prebuilt toolchains, sysroots, or depot_tools.
set -euo pipefail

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
  libcups2-dev libdrm-dev libgbm-dev libpango1.0-dev libcairo2-dev \
  libgtk-3-dev libdbus-1-dev libpci-dev libcap-dev libexpat1-dev libffi-dev \
  libx11-dev libxcomposite-dev libxdamage-dev libxfixes-dev libxrandr-dev \
  libxi-dev libxcursor-dev libxext-dev libxtst-dev libxkbcommon-dev \
  libwayland-dev libegl-dev libgl-dev libva-dev libvulkan-dev \
  libasound2-dev libpulse-dev libudev-dev libpipewire-0.3-dev \
  libbrotli-dev libdav1d-dev libflac-dev libfontconfig-dev \
  libfreetype-dev libharfbuzz-dev libjpeg-turbo8-dev libpng-dev \
  libwebp-dev libxml2-dev libxslt1-dev libopus-dev zlib1g-dev libzstd-dev

# Prefer modern open-source upstream LLVM/Clang 21 (Apache-2.0) from apt.llvm.org
# for Chromium 158 C++20/23 compatibility, with graceful fallback to distro clang.
CODENAME="$(lsb_release -cs)"
if ! command -v clang-21 >/dev/null 2>&1; then
  echo "Installing upstream FOSS LLVM/Clang 21 from apt.llvm.org (${CODENAME})..."
  if curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key | sudo gpg --dearmor -o /usr/share/keyrings/llvm-archive-keyring.gpg; then
    echo "deb [signed-by=/usr/share/keyrings/llvm-archive-keyring.gpg] https://apt.llvm.org/${CODENAME}/ llvm-toolchain-${CODENAME}-21 main" \
      | sudo tee /etc/apt/sources.list.d/llvm-21.list >/dev/null
    if sudo apt-get update && sudo apt-get install -y --no-install-recommends clang-21 lld-21 llvm-21 clang-format-21; then
      echo "Installed upstream LLVM/Clang 21."
    else
      echo "LLVM 21 repo unavailable; falling back to distro clang/lld."
      sudo rm -f /etc/apt/sources.list.d/llvm-21.list
      sudo apt-get update
      sudo apt-get install -y --no-install-recommends clang lld llvm clang-format
    fi
  else
    sudo apt-get install -y --no-install-recommends clang lld llvm clang-format
  fi
fi

# Keep the runner's modern rustup toolchain when present; otherwise install distro rustc.
if [ -d "${HOME}/.cargo/bin" ]; then
  export PATH="${HOME}/.cargo/bin:${PATH}"
fi
if ! command -v rustc >/dev/null 2>&1; then
  sudo apt-get install -y --no-install-recommends rustc cargo
fi

# Build up-to-date FOSS `gn` from official upstream source (~20s with clang++-21)
# because Ubuntu 24.04's packaged generate-ninja lacks Chromium 158's
# `allow_circular_includes_from_allowlist` .gn directive (same approach as GNU Guix).
if [ ! -x /usr/local/bin/gn ]; then
  echo "=== Building current FOSS gn from upstream source ==="
  GN_SRC="${RUNNER_TEMP:-/tmp}/gn-src"
  rm -rf "${GN_SRC}"
  git clone --depth 1 https://gn.googlesource.com/gn "${GN_SRC}"
  GN_CXX="$(command -v clang++-21 || command -v clang++ || command -v g++)"
  GN_AR="$(command -v llvm-ar-21 || command -v llvm-ar || command -v ar)"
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
    sudo install -m 0755 out/gn /usr/local/bin/gn
  )
  rm -rf "${GN_SRC}"
fi
export PATH="/usr/local/bin:${PATH}"

echo "=== Toolchain Summary ==="
for c in clang-21 clang; do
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
