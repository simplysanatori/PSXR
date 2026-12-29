#!/bin/bash
# PSXR: the mock OpenXR runtime as a Windows DLL (x64), for the Windows build under Wine or on a PC.
#   src/vr/tools/xrmock/build-windows.sh OUT_DIR
# Writes OUT_DIR/xrmock.dll and OUT_DIR/runtime.json. Needs x86_64-w64-mingw32-gcc (CC), here or in
# a container: podman run --rm -v ROOT:/src:ro -v OUT:/out IMAGE bash /src/src/vr/tools/xrmock/build-windows.sh /out
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../../.." && pwd)
OUT=${1:?usage: build-windows.sh OUT_DIR}
mkdir -p "$OUT"
${CC:-x86_64-w64-mingw32-gcc} -O1 -g -Wall -Wextra -Wno-cast-function-type -D__USE_MINGW_ANSI_STDIO=1 -shared -static \
    -o "$OUT/xrmock.dll" "$HERE/xrmock.c" "$HERE/xrmock_vk.c" \
    -I "$ROOT/3rdparty/openxr/include" -I "$ROOT/3rdparty/vulkan/include" -I "$HERE" -lm -lpthread
# A path next to the .json: the loader takes one relative to it when it has a folder in it.
sed 's#@LIB@#.\\\\xrmock.dll#' "$HERE/runtime.json.in" > "$OUT/runtime.json"
echo "$OUT/runtime.json"
