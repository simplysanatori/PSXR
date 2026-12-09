#!/bin/bash
# PSXR: builds the mock OpenXR runtime (copied from Azahar VR tools/xrmock/build.sh, without its
# headset and bench locks: run it through ~/.local/share/af-bench/build.sh).
#   src/vr/tools/xrmock/build.sh OUT_DIR
# Writes OUT_DIR/libxrmock.so and OUT_DIR/runtime.json (for XR_RUNTIME_JSON). Needs a C compiler,
# the Vulkan headers (3rdparty/vulkan) and the OpenXR headers (3rdparty/openxr).
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../../.." && pwd)
OUT=${1:?usage: build.sh OUT_DIR}
CC=${CC:-$(command -v clang || command -v gcc)}
mkdir -p "$OUT"
# -z nodelete: loaders may unload the runtime with the last XrInstance and load it again; the
# mock's state must outlive that (Azahar's note).
$CC -O1 -g -Wall -Wextra -shared -fPIC -Wl,-z,nodelete -o "$OUT/libxrmock.so" "$HERE/xrmock.c" \
    "$HERE/xrmock_vk.c" -I "$ROOT/3rdparty/openxr/include" -I "$ROOT/3rdparty/vulkan/include" -I "$HERE" -lm -lpthread
sed "s#@LIB@#$OUT/libxrmock.so#" "$HERE/runtime.json.in" > "$OUT/runtime.json"
echo "$OUT/runtime.json"
