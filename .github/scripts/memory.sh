#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
# Reclaim unused SDK space and configure zram + disk swap on GitHub Actions
# runners for large C++26 module and Skia Android cross-builds.
set -euo pipefail
sudo rm -rf /usr/local/lib/android /usr/share/dotnet /opt/ghc /usr/local/.ghcup
sudo swapoff -a || true
sudo rm -f /mnt/pb.swap

zram() {
  sudo modprobe zram 2>/dev/null ||
    { sudo apt-get install -y "linux-modules-extra-$(uname -r)" >/dev/null && sudo modprobe zram; } || return 1
  local memory device
  memory=$(awk '/^MemTotal:/ { print $2 }' /proc/meminfo)
  device=$(sudo zramctl --find --size "${memory}KiB" --algorithm zstd) || return 1
  sudo mkswap "$device" >/dev/null
  sudo swapon --priority 100 "$device"
  sudo sysctl -q -w vm.swappiness=180 vm.page-cluster=0
}
zram || echo "zram unavailable here: using disk swap only"

sudo fallocate -l "${PB_SWAP_GB:-24}G" /mnt/pb.swap
sudo chmod 600 /mnt/pb.swap
sudo mkswap /mnt/pb.swap >/dev/null
sudo swapon --priority 10 /mnt/pb.swap
swapon --show
free -h
df -h / /mnt
