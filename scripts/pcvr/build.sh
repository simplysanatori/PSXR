#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds PSXR for PC VR: the PS1 and PSP cores, then the program (pcsx2-qt with the VR layer in it).
#   scripts/pcvr/build.sh BUILDDIR [ps1|psp|app|tests ...]   (default ps1 psp app)
# Linux and Windows (Git's bash, after vcvars64) run the same steps. The environment:
#   PSXR_DEPS      the prefix with the libraries (build-dependencies*, then build-extra-deps.sh)  required
#   PSXR_RELEASE   1 for a release of psxr-version.txt's version; any other build says its commit too
#   PSXR_PS1_SRC   default cores/ps1        PSXR_PSP_SRC   default cores/psp (scripts/get-cores.sh gets both)
#   JOBS           default one per processor
#   CC, CXX        Linux default clang-18 and clang++-18; Windows builds the program and the PS1 core with
#                  clang-cl (CC, CXX) and the PSP core with MSVC's cl, as upstream does
# BUILDDIR/ps1, psp and app are what package.sh packs.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${1:?usage: build.sh BUILDDIR [ps1|psp|app|tests ...]}
shift
[ $# -gt 0 ] || set -- ps1 psp app
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
DEPS=${PSXR_DEPS:?set PSXR_DEPS to the prefix with the libraries}
PS1_SRC=${PSXR_PS1_SRC:-$ROOT/cores/ps1}
PSP_SRC=${PSXR_PSP_SRC:-$ROOT/cores/psp}
WINDOWS=
case "$(uname -s)" in MINGW* | MSYS* | CYGWIN*) WINDOWS=1 ;; esac
if [ -n "$WINDOWS" ]; then # C:/... for CMake, not Git's /c/...
  ROOT=$(cygpath -m "$ROOT")
  OUT=$(cygpath -m "$OUT")
  DEPS=$(cygpath -m "$DEPS")
  PS1_SRC=$(cygpath -m "$PS1_SRC")
  PSP_SRC=$(cygpath -m "$PSP_SRC")
fi

COMMON=(-G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$DEPS")
if command -v ccache > /dev/null; then
  COMMON+=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi
if [ -n "$WINDOWS" ]; then
  : "${CC:=clang-cl}" "${CXX:=clang-cl}"
  PSP_CC=cl PSP_CXX=cl
else
  : "${CC:=clang-18}" "${CXX:=clang++-18}"
  PSP_CC=$CC PSP_CXX=$CXX
  # GNU ld takes the PS1 core's libraries in one order only; lld doesn't mind.
  COMMON+=(-DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld -DCMAKE_SHARED_LINKER_FLAGS=-fuse-ld=lld)
fi
# No build machine paths in what ships.
flags() { # SOURCE NAME
  [ -n "$WINDOWS" ] || printf '%s\n' "-DCMAKE_C_FLAGS=-ffile-prefix-map=$1=$2" "-DCMAKE_CXX_FLAGS=-ffile-prefix-map=$1=$2" \
    "-DCMAKE_ASM_FLAGS=-ffile-prefix-map=$1=$2"
}
# On Windows it goes on after an error, so one run on GitHub lists them all.
build() { cmake --build "$1" --parallel ${JOBS:+"$JOBS"} --target "${@:2}" ${WINDOWS:+-- -k 0}; }

ps1() {
  mapfile -t f < <(flags "$PS1_SRC" duckstation)
  cmake -S "$PS1_SRC" -B "$OUT/ps1" "${COMMON[@]}" "-DCMAKE_C_COMPILER=$CC" "-DCMAKE_CXX_COMPILER=$CXX" "${f[@]}" \
    -DBUILD_LIBRETRO_CORE=ON -DBUILD_QT_FRONTEND=OFF -DBUILD_NOGUI_FRONTEND=OFF -DBUILD_REGTEST=OFF -DBUILD_TESTS=OFF \
    -DENABLE_OPENGL=OFF -DENABLE_VULKAN=ON -DENABLE_X11=OFF -DENABLE_WAYLAND=OFF
  build "$OUT/ps1" psxr-libretro
}

psp() {
  mapfile -t f < <(flags "$PSP_SRC" ppsspp)
  cmake -S "$PSP_SRC" -B "$OUT/psp" "${COMMON[@]}" "-DCMAKE_C_COMPILER=$PSP_CC" "-DCMAKE_CXX_COMPILER=$PSP_CXX" "${f[@]}" \
    -DLIBRETRO=ON -DUSE_DISCORD=OFF -DUSE_MINIUPNPC=OFF -DUSE_SYSTEM_LIBPNG=OFF -DUSE_CCACHE=OFF \
    "-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=$OUT/psp/lib"
  build "$OUT/psp" ppsspp_libretro
}

app_configure() {
  mapfile -t f < <(flags "$ROOT" psxr)
  cmake -S "$ROOT" -B "$OUT/app" "${COMMON[@]}" "-DCMAKE_C_COMPILER=$CC" "-DCMAKE_CXX_COMPILER=$CXX" "${f[@]}" \
    -DPSXR_VR=ON "-DPSXR_RELEASE_BUILD=$([ "${PSXR_RELEASE:-}" = 1 ] && echo ON || echo OFF)" -DPSXR_DESKTOP_TEST_DRIVER=OFF \
    -DDISABLE_ADVANCE_SIMD=TRUE -DENABLE_QT_UI=ON -DENABLE_LIBRETRO=OFF -DENABLE_GSRUNNER=OFF -DENABLE_SETCAP=OFF \
    -DENABLE_TESTS="${TESTS:-OFF}" -DENABLE_RECOMPILER_TEST_HOOKS=OFF \
    "-DCMAKE_INSTALL_PREFIX=$OUT/app/installed"
}
app() {
  app_configure
  build "$OUT/app" pcsx2-qt
}

# The VR layer's own tests (src/vr), built by themselves: no game, no headset.
tests() {
  mapfile -t f < <(flags "$ROOT" psxr)
  cmake -S "$ROOT/src/vr" -B "$OUT/tests" "${COMMON[@]}" "-DCMAKE_C_COMPILER=$CC" "-DCMAKE_CXX_COMPILER=$CXX" "${f[@]}"
  build "$OUT/tests" all
  ctest --test-dir "$OUT/tests" --output-on-failure -j "${JOBS:-4}"
}

for step in "$@"; do
  case "$step" in
    ps1 | psp | app | tests) "$step" ;;
    *) echo "build.sh: no step $step" >&2; exit 2 ;;
  esac
done
