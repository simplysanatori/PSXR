#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Gets the PS1 and PSP cores this commit is made with (the cores/ submodules), and of the PSP core's own
# submodules only what the libretro core is built from: PPSSPP's test suites are left out.
#   scripts/get-cores.sh [ps1|psp ...]   (default both)
set -euo pipefail
cd "$(dirname "$0")/.."
[ $# -gt 0 ] || set -- ps1 psp
for core in "$@"; do
  git submodule update --init --depth 1 "cores/$core"
done
case " $* " in *" psp "*) ;; *) exit 0 ;; esac
git -C cores/psp submodule update --init --recursive --depth 1 --jobs 4 \
  libretro/libretro-common ext/armips ext/glslang ext/SPIRV-Cross ext/discord-rpc ext/rapidjson ext/miniupnp ext/zstd \
  ext/cpu_features ext/rcheevos ext/libchdr ext/libadrenotools ext/OpenXR-SDK ext/lua ext/freetype ext/nanosvg \
  ext/aemu_postoffice ext/oboe
