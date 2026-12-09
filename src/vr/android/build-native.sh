#!/usr/bin/env bash
# PSXR android: the native half of the APK, for arm64-v8a with NDK r28c at API 29 (the XR Elite's
# Android 10; the Quest flavour runs the same libraries).
#
#   src/vr/android/build-native.sh [deps|host|ps1|ps2|psp|all]   (default all)
#
# Build dirs under PSXR_ANDROID_BUILD (default ~/frame-build/psxr-android, resolved: CMake's moc and
# relative paths trip on the symlink):
#   deps/          png, jpeg, zstd, lz4, webp, SDL3, freetype, plutosvg, curl, pcap, shaderc (static), from
#                  ARMSX2's .github/workflows/scripts/android/build-dependencies.sh; plus libshaderc_shared.so
#                  (DuckStation dlopens it) and glslang + SPIRV-Tools static in deps-glslang/ (the host's
#                  Shader pass)
#   host/          src/vr -> host/libpsxr.so
#   ps2/           this tree with ENABLE_LIBRETRO -> bin/armsx2_libretro.so
#   ps1/           DuckStation, branch psxr-android -> bin/psxr_ps1_libretro.so, bin/resources
#   psp/           PPSSPP, branch psxr/android -> ppsspp_libretro_android.so
# Compiles go through the bench (~/.local/share/af-bench/build.sh, 4 jobs) when it is there.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
B="$(readlink -f "${PSXR_ANDROID_BUILD:-$HOME/frame-build/psxr-android}")"
NDK="${ANDROID_NDK_ROOT:-$HOME/Android/android-ndk-r28c}"
PS1_SRC="${PSXR_PS1_SRC:-$HOME/Documents/Projects/PSXR/worktrees/duckstation-android}"
PSP_SRC="${PSXR_PPSSPP_SRC:-$HOME/Documents/Projects/PSXR/worktrees/ppsspp-android}"
API=29
BENCH=()
[[ -x "$HOME/.local/share/af-bench/build.sh" ]] && BENCH=(env AF_BENCH_OWNER=psxr-android "$HOME/.local/share/af-bench/build.sh")
mkdir -p "$B"

# No host package ever: pkg-config only sees the deps prefix.
export PKG_CONFIG_LIBDIR="$B/deps/lib/pkgconfig" PKG_CONFIG_PATH=
TC=(-G Ninja "-DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a
    "-DANDROID_PLATFORM=android-$API" -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release)
# No build machine paths in what ships.
flags() { echo "-DCMAKE_C_FLAGS=-ffile-prefix-map=$1=$2" "-DCMAKE_CXX_FLAGS=-ffile-prefix-map=$1=$2"; }

deps() {
    local work="$B/deps-work" d="$B/deps-work/deps-build"
    mkdir -p "$work"
    # ARMSX2's script with 4 jobs, not every core.
    sed 's/^NPROCS=.*/NPROCS="${NPROCS:-4}"/' "$ROOT/.github/workflows/scripts/android/build-dependencies.sh" \
        > "$work/build-deps.sh"
    (cd "$work" && ANDROID_NDK="$NDK" ANDROID_API=$API CMAKE_POLICY_VERSION_MINIMUM=3.5 \
        CFLAGS="-ffile-prefix-map=$d=deps" "${BENCH[@]}" bash "$work/build-deps.sh" "$B/deps")
    "${BENCH[@]}" ninja -C "$d/shaderc/b" -j4 glslang SPIRV glslang-default-resource-limits shaderc_shared
    cp "$d/shaderc/b/libshaderc/libshaderc_shared.so" "$B/deps/lib/"
    local g="$B/deps-glslang" gs="$d/shaderc/third_party/glslang"
    mkdir -p "$g/lib" "$g/include/glslang"
    cp "$d"/shaderc/b/third_party/glslang/glslang/libglslang{,-default-resource-limits}.a \
        "$d/shaderc/b/third_party/glslang/SPIRV/libSPIRV.a" \
        "$d"/shaderc/b/third_party/spirv-tools/source/libSPIRV-Tools.a \
        "$d"/shaderc/b/third_party/spirv-tools/source/opt/libSPIRV-Tools-opt.a "$g/lib/"
    for sub in Public Include MachineIndependent; do
        mkdir -p "$g/include/glslang/$sub"
        cp "$gs/glslang/$sub"/*.h "$g/include/glslang/$sub/"
    done
    mkdir -p "$g/include/glslang/SPIRV"
    cp "$gs"/SPIRV/*.h "$gs"/SPIRV/*.hpp11 "$g/include/glslang/SPIRV/" 2> /dev/null || true
}

host() {
    cmake -S "$ROOT/src/vr" -B "$B/host" "${TC[@]}" "-DCMAKE_FIND_ROOT_PATH=$B/deps-glslang;$B/deps" \
        "-DCMAKE_PREFIX_PATH=$B/deps-glslang;$B/deps" $(flags "$ROOT" psxr)
    "${BENCH[@]}" ninja -C "$B/host" -j4 psxr
}

ps2() {
    cmake -S "$ROOT" -B "$B/ps2" "${TC[@]}" "-DCMAKE_PREFIX_PATH=$B/deps" "-DCMAKE_FIND_ROOT_PATH=$B/deps" \
        -DENABLE_LIBRETRO=ON -DENABLE_QT_UI=OFF -DENABLE_SDL_FRONTEND=OFF -DENABLE_GSRUNNER=OFF -DENABLE_TESTS=OFF \
        -DENABLE_RECOMPILER_TEST_HOOKS=OFF -DENABLE_SETCAP=OFF -DUSE_BACKTRACE=OFF -DX11_API=OFF -DWAYLAND_API=OFF \
        -DDISABLE_ADVANCE_SIMD=TRUE -DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON -DPSXR_VR=OFF $(flags "$ROOT" psxr)
    "${BENCH[@]}" ninja -C "$B/ps2" -j4 armsx2_libretro
}

ps1() {
    cmake -S "$PS1_SRC" -B "$B/ps1" "${TC[@]}" "-DCMAKE_PREFIX_PATH=$B/deps" "-DCMAKE_FIND_ROOT_PATH=$B/deps" \
        -DBUILD_LIBRETRO_CORE=ON -DBUILD_QT_FRONTEND=OFF -DBUILD_NOGUI_FRONTEND=OFF -DBUILD_REGTEST=OFF \
        -DBUILD_TESTS=OFF $(flags "$PS1_SRC" duckstation)
    "${BENCH[@]}" ninja -C "$B/ps1" -j4 psxr-libretro
}

psp() {
    cmake -S "$PSP_SRC" -B "$B/psp" "${TC[@]}" -DLIBRETRO=ON -DUSE_DISCORD=OFF -DUSE_MINIUPNPC=OFF \
        -DUNITTEST=OFF -DHEADLESS=OFF $(flags "$PSP_SRC" ppsspp)
    "${BENCH[@]}" ninja -C "$B/psp" -j4 ppsspp_libretro
}

case "${1:-all}" in
    deps | host | ps1 | ps2 | psp) "$1" ;;
    all) deps; host; ps2; ps1; psp ;;
    *) echo "usage: $0 [deps|host|ps1|ps2|psp|all]" >&2; exit 2 ;;
esac
