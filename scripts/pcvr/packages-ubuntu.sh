#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The Ubuntu 24.04 packages the Linux x86_64 build needs (compiler, X11, Wayland, sound), as root or with
# sudo. The libraries that ship with PSXR come from build-dependencies-qt.sh, not from here.
set -euo pipefail
SUDO=; [ "$(id -u)" = 0 ] || SUDO=sudo
export DEBIAN_FRONTEND=noninteractive
$SUDO apt-get update
$SUDO apt-get install -y --no-install-recommends \
  build-essential ccache clang-18 lld-18 llvm-18 cmake curl wget ca-certificates git file nasm ninja-build patch patchelf \
  pkg-config perl python3 xz-utils zip unzip autoconf automake libtool extra-cmake-modules gettext \
  libasound2-dev libaio-dev libarchive-dev libcurl4-openssl-dev libdbus-1-dev libdecor-0-dev libegl-dev libgl-dev libevdev-dev \
  libfontconfig-dev libfreetype-dev libfuse2t64 libgtk-3-dev libgudev-1.0-dev libharfbuzz-dev libinput-dev \
  libopengl-dev libpcap-dev libpipewire-0.3-dev libpulse-dev libssl-dev libudev-dev libva-dev libvulkan-dev \
  libwayland-dev wayland-protocols libx11-dev libx11-xcb-dev libxcb1-dev libxcb-composite0-dev libxcb-cursor-dev \
  libxcb-damage0-dev libxcb-glx0-dev libxcb-icccm4-dev libxcb-image0-dev libxcb-keysyms1-dev libxcb-present-dev \
  libxcb-randr0-dev libxcb-render0-dev libxcb-render-util0-dev libxcb-shape0-dev libxcb-shm0-dev libxcb-sync-dev \
  libxcb-util-dev libxcb-xfixes0-dev libxcb-xinput-dev libxcb-xkb-dev libxext-dev libxkbcommon-dev \
  libxkbcommon-x11-dev libxrandr-dev libxi-dev zlib1g-dev
