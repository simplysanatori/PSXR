#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# What PSXR needs on a PC beyond PCSX2's own dependency scripts, into the same prefix:
#   scripts/pcvr/build-extra-deps.sh <prefix>
# Both systems: glslang with SPIRV-Tools (Custom Shader; the commits PCSX2's shaderc is made from), static.
# Linux: the OpenXR loader. Windows (Git's bash, after vcvars64): the OpenXR loader as Khronos ships it, xz,
# libarchive (7z and rar packs) and curl with Windows' own TLS. Ubuntu's packages have the last three.
# Downloads are checked against their SHA-256 and kept in $PSXR_DOWNLOADS (default: beside the work folder).
set -euo pipefail
PREFIX=${1:?usage: build-extra-deps.sh PREFIX}
mkdir -p "$PREFIX"
PREFIX=$(cd "$PREFIX" && pwd)
WORK=${PSXR_WORK:-$PWD/extra-deps-build}
DL=${PSXR_DOWNLOADS:-$WORK/downloads}
mkdir -p "$WORK" "$DL"
WORK=$(cd "$WORK" && pwd)
DL=$(cd "$DL" && pwd)
WINDOWS=
case "$(uname -s)" in MINGW* | MSYS* | CYGWIN*) WINDOWS=1 ;; esac

GLSLANG=275822a6261ee689aadb1da5f09a0ec2f058685c
SPIRV_HEADERS=58006c901d1d5c37dece6b6610e9af87fa951375
SPIRV_TOOLS=6337eb62cadd7d124ac6789bf39c0f71148f0a73
OPENXR=1.1.65
XZ=5.8.5
LIBARCHIVE=3.8.12
CURL=8.24.0

fetch() { # FILE SHA256 URL
  if ! echo "$2  $DL/$1" | sha256sum -c --quiet - 2> /dev/null; then
    curl -fL --retry 5 --retry-delay 5 -o "$DL/$1" "$3"
    echo "$2  $DL/$1" | sha256sum -c -
  fi
}
unpack() { # FILE FOLDER_IN_IT
  rm -rf "${WORK:?}/$2"
  tar -C "$WORK" -xf "$DL/$1"
}
FLAGS=()
if [ -z "$WINDOWS" ]; then
  # No build machine paths in what ships.
  FLAGS=("-DCMAKE_C_FLAGS=-ffile-prefix-map=$WORK=deps" "-DCMAKE_CXX_FLAGS=-ffile-prefix-map=$WORK=deps")
fi
licence() { # FOLDER SOURCE   for the packages (scripts/release/licences.sh)
  local f
  mkdir -p "$PREFIX/share/psxr-licences"
  for f in LICENSE.txt LICENSE COPYING COPYING.adoc; do
    [ -f "$2/$f" ] || continue
    cp "$2/$f" "$PREFIX/share/psxr-licences/$1.txt"
    return
  done
  echo "build-extra-deps: no licence file in $2" >&2
  exit 1
}
make_one() { # FOLDER CMAKE_ARGS...
  local name=$1 src=$WORK/$1 to=$PREFIX
  if [ -n "$WINDOWS" ]; then # C:/... for CMake, not Git's /c/...
    src=$(cygpath -m "$src")
    to=$(cygpath -m "$to")
  fi
  shift
  cmake -S "$src" -B "$src/out" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$to" \
    -DCMAKE_INSTALL_PREFIX="$to" -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_POSITION_INDEPENDENT_CODE=ON "${FLAGS[@]}" "$@"
  cmake --build "$src/out" --parallel ${JOBS:+"$JOBS"}
  cmake --install "$src/out"
  licence "${name%-*}" "$src"
}

fetch glslang.tar.gz 971848a1cc639ce8dc244e778b17efe0f690e32ac398a75e31d1c67ad06d3e0a \
  "https://github.com/KhronosGroup/glslang/archive/$GLSLANG/shaderc-glslang-$GLSLANG.tar.gz"
fetch spirv-headers.tar.gz a6cb1b300bb8171795e116457e858e555334749f9cacaed8068ae0ef8681110c \
  "https://github.com/KhronosGroup/SPIRV-Headers/archive/$SPIRV_HEADERS/shaderc-spirv-headers-$SPIRV_HEADERS.tar.gz"
fetch spirv-tools.tar.gz e156be0bd81c8812f1bff8e520422bfa9df61b3045587b9eb483185f1074a7b2 \
  "https://github.com/KhronosGroup/SPIRV-Tools/archive/$SPIRV_TOOLS/shaderc-spirv-tools-$SPIRV_TOOLS.tar.gz"
unpack glslang.tar.gz "glslang-$GLSLANG"
unpack spirv-headers.tar.gz "SPIRV-Headers-$SPIRV_HEADERS"
unpack spirv-tools.tar.gz "SPIRV-Tools-$SPIRV_TOOLS"
rm -rf "$WORK/glslang-$GLSLANG/External/spirv-tools"
mv "$WORK/SPIRV-Tools-$SPIRV_TOOLS" "$WORK/glslang-$GLSLANG/External/spirv-tools"
mv "$WORK/SPIRV-Headers-$SPIRV_HEADERS" "$WORK/glslang-$GLSLANG/External/spirv-tools/external/spirv-headers"
make_one "glslang-$GLSLANG" -DBUILD_SHARED_LIBS=OFF -DENABLE_OPT=ON -DENABLE_GLSLANG_BINARIES=OFF \
  -DGLSLANG_TESTS=OFF -DBUILD_EXTERNAL=ON -DSPIRV_SKIP_TESTS=ON -DSPIRV_SKIP_EXECUTABLES=ON

if [ -z "$WINDOWS" ]; then
  fetch openxr.tar.gz 27aa797baf680c5f836b6138e78e59e2f72d6becfef6d4587ed9a57756d6d3b3 \
    "https://github.com/KhronosGroup/OpenXR-SDK/archive/refs/tags/release-$OPENXR.tar.gz"
  unpack openxr.tar.gz "OpenXR-SDK-release-$OPENXR"
  make_one "OpenXR-SDK-release-$OPENXR" -DBUILD_LOADER=ON -DDYNAMIC_LOADER=ON -DBUILD_WITH_WAYLAND_HEADERS=OFF
else
  fetch openxr-windows.zip 859d7de35b7a968112db770b09ed8bddeed3cb16fd8ae070643a857676bea6fd \
    "https://github.com/KhronosGroup/OpenXR-SDK-Source/releases/download/release-$OPENXR/openxr_loader_windows-$OPENXR.zip"
  mkdir -p "$PREFIX/bin"
  (cd "$WORK" && cmake -E tar xf "$DL/openxr-windows.zip" x64/bin/openxr_loader.dll) # no unzip in Git's bash there
  cp "$WORK/x64/bin/openxr_loader.dll" "$PREFIX/bin/"

  fetch xz.tar.gz 7393bd41ebac79c9817547f27b599a55db5574978f5902453f5a9e6665fec789 \
    "https://github.com/tukaani-project/xz/releases/download/v$XZ/xz-$XZ.tar.gz"
  unpack xz.tar.gz "xz-$XZ"
  make_one "xz-$XZ" -DBUILD_SHARED_LIBS=OFF -DXZ_TOOL_XZ=OFF -DXZ_TOOL_XZDEC=OFF -DXZ_TOOL_LZMADEC=OFF \
    -DXZ_TOOL_LZMAINFO=OFF -DXZ_DOC=OFF -DBUILD_TESTING=OFF

  fetch libarchive.tar.gz 6f7a14d9988277aa115ef9b6c83a4aaae8e0ff0aa5861ed1e743dbd81f4d7454 \
    "https://github.com/libarchive/libarchive/releases/download/v$LIBARCHIVE/libarchive-$LIBARCHIVE.tar.gz"
  unpack libarchive.tar.gz "libarchive-$LIBARCHIVE"
  make_one "libarchive-$LIBARCHIVE" -DBUILD_SHARED_LIBS=ON -DENABLE_TEST=OFF -DENABLE_TAR=OFF -DENABLE_CPIO=OFF \
    -DENABLE_CAT=OFF -DENABLE_UNZIP=OFF -DENABLE_LZMA=ON -DENABLE_ZLIB=ON -DENABLE_ZSTD=ON -DENABLE_BZip2=OFF \
    -DENABLE_LZ4=OFF -DENABLE_LZO=OFF -DENABLE_LIBXML2=OFF -DENABLE_EXPAT=OFF -DENABLE_OPENSSL=OFF -DENABLE_WERROR=OFF

  fetch curl.tar.gz 879678355aba249bff88332d297dae28c606dbd435720faa52d166c2abf15ef4 \
    "https://github.com/curl/curl/releases/download/curl-${CURL//./_}/curl-$CURL.tar.gz"
  unpack curl.tar.gz "curl-$CURL"
  make_one "curl-$CURL" -DBUILD_SHARED_LIBS=ON -DBUILD_STATIC_LIBS=OFF -DBUILD_CURL_EXE=OFF -DBUILD_TESTING=OFF \
    -DBUILD_LIBCURL_DOCS=OFF -DBUILD_MISC_DOCS=OFF -DENABLE_CURL_MANUAL=OFF -DCURL_USE_SCHANNEL=ON -DHTTP_ONLY=ON \
    -DCURL_USE_LIBPSL=OFF -DCURL_USE_LIBSSH2=OFF -DUSE_NGHTTP2=OFF -DUSE_LIBIDN2=OFF -DUSE_WIN32_IDN=ON \
    -DCURL_BROTLI=OFF -DCURL_ZSTD=OFF
fi
echo "extra dependencies in $PREFIX"
