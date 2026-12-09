#!/bin/bash
# Makes the Frame Dev tarball on the desktop from aarch64 builds: psxr-dev-<version>-linux-arm64.tar.gz with
# install.sh at its top level (frame-dev). Nothing is copied to the Frame.
#   steam-frame/make-tarball.sh OUTDIR
# The builds (environment, defaults under ~/Documents/Projects/PSXR/builds):
#   PSXR_HOST_BUILD   the src/vr build (host/psxr-vrhost)                  default rc-aarch64-host
#   PSXR_PS2_BUILD    ARMSX2 with ENABLE_LIBRETRO (bin/armsx2_libretro.so)  default rc-aarch64-ps2
#   PSXR_PS1_BUILD    DuckStation psxr-wave2 (bin/psxr_ps1_libretro.so, bin/resources)  default rc-aarch64-ps1
#   PSXR_PSP_BUILD    PPSSPP psxr/psp-layers (lib/ppsspp_libretro.so)        default rc-aarch64-psp
#   PSXR_PPSSPP_SRC   PPSSPP's tree the PSP build is from, for its assets/ (compatvr.ini)
#                     default worktrees/ppsspp/.claude/worktrees/psp-layers
# The rc-* builds are the release candidate's: psxr/phase1, DuckStation psxr-wave2, PPSSPP psxr/psp-layers.
#   PSXR_ART          the library art (portrait, wide, hero, logo, icon)    default assets/art/final
#   PSXR_SYSROOT      the Frame sysroot, for the libraries the cores need   default ~/frame-build/sysroot
#   PSXR_VERSION      default: git describe of this tree
# Dev art: each picture gets a yellow DEV banner along the bottom (ImageMagick; PSXR_FONT, a bold TTF).
# No BIOS, games, states or keys go in.
set -euo pipefail
OUT=${1:?usage: make-tarball.sh OUTDIR}
TREE=$(cd "$(dirname "$0")/.." && pwd)
P=$HOME/Documents/Projects/PSXR
B=$P/builds
HOST=${PSXR_HOST_BUILD:-$B/rc-aarch64-host}
PS2=${PSXR_PS2_BUILD:-$B/rc-aarch64-ps2}
PS1=${PSXR_PS1_BUILD:-$B/rc-aarch64-ps1}
PSP=${PSXR_PSP_BUILD:-$B/rc-aarch64-psp}
PPSSPP_SRC=${PSXR_PPSSPP_SRC:-$P/worktrees/ppsspp/.claude/worktrees/psp-layers}
ART=${PSXR_ART:-$P/assets/art/final}
SYSROOT=${PSXR_SYSROOT:-$HOME/frame-build/sysroot}
FONT=${PSXR_FONT:-/usr/share/fonts/noto/NotoSans-Bold.ttf}
VERSION=${PSXR_VERSION:-$(git -C "$TREE" describe --tags --always 2> /dev/null || echo dev)}
VERSION=${VERSION//\//-}
STAGE=$OUT/stage
NAME=psxr-dev-$VERSION-linux-arm64
rm -rf "$STAGE"
mkdir -p "$STAGE/bin" "$STAGE/lib" "$STAGE/art" "$STAGE/licenses"

need() { [ -e "$1" ] || { echo "make-tarball: missing $1" >&2; exit 1; }; }
for f in "$HOST/host/psxr-vrhost" "$PS2/bin/armsx2_libretro.so" "$PS1/bin/psxr_ps1_libretro.so" "$PS1/bin/resources" \
         "$PSP/lib/ppsspp_libretro.so" "$PPSSPP_SRC/assets" "$TREE/bin/resources" \
         "$HOST/host/shaders/LICENSES.txt" "$PPSSPP_SRC/assets/compatvr.ini" \
         "$TREE/bin/resources/vr-profiles/LICENSE.md"; do need "$f"; done
file -L "$HOST/host/psxr-vrhost" | grep -q aarch64 || { echo "make-tarball: $HOST/host/psxr-vrhost is not aarch64" >&2; exit 1; }

# The program, stripped (llvm-strip reads any architecture).
STRIP=$(command -v llvm-strip || command -v strip)
"$STRIP" --strip-unneeded -o "$STAGE/bin/psxr-vrhost" "$HOST/host/psxr-vrhost"
for so in "$PS2/bin/armsx2_libretro.so" "$PS1/bin/psxr_ps1_libretro.so" "$PSP/lib/ppsspp_libretro.so"; do
  "$STRIP" --strip-unneeded -o "$STAGE/lib/$(basename "$so")" "$so"
done
# What the cores and the host load that SteamOS doesn't have (S3/S5: shaderc and its parts, plutosvg; the host's
# Shader pass: glslang and its default limits); the rest is the system's.
for l in libshaderc_shared.so.1 libglslang.so.16 libglslang-default-resource-limits.so.16 libSPIRV-Tools-opt.so libSPIRV-Tools.so libplutosvg.so.0 libplutovg.so.1; do
  src=
  for d in "$B/deps-aarch64/lib" "$SYSROOT/usr/lib"; do [ -e "$d/$l" ] && { src=$d/$l; break; }; done
  [ -n "$src" ] || { echo "make-tarball: no $l in deps-aarch64 or the sysroot" >&2; exit 1; }
  cp -L "$src" "$STAGE/lib/$l"
done
cp -a "$PS1/bin/resources" "$STAGE/lib/resources"     # DuckStation: resources next to the core
cp -a "$TREE/bin/resources" "$STAGE/pcsx2-resources"   # ARMSX2: <system>/pcsx2/resources
cp -a "$HOST/host/shaders" "$STAGE/bin/shaders"        # Custom Shader's starter set and LICENSES.txt, next to the host
cp -a "$PPSSPP_SRC/assets" "$STAGE/ppsspp-assets"      # PPSSPP: <system>/PPSSPP
for f in psxr.sh install.sh steam-cef.py set-art.py; do cp "$TREE/steam-frame/$f" "$STAGE/$f"; done
chmod +x "$STAGE/psxr.sh" "$STAGE/install.sh"
cp "$TREE/COPYING.GPLv3" "$STAGE/COPYING"
cp "$TREE"/src/vr/menu/licenses/* "$STAGE/licenses/" 2> /dev/null || true
echo "$VERSION" > "$STAGE/VERSION"

# Dev art: the owner's art with a yellow DEV band along the bottom (frame-dev: never release art on a Dev entry).
IM=magick; command -v magick > /dev/null || IM=convert
banner() { # SRC DST BAND-PERCENT
  local w h bh
  read -r w h < <($IM identify -format '%w %h\n' "$1")
  bh=$((h * $3 / 100))
  $IM "$1" -fill '#f2c200' -draw "rectangle 0,$((h - bh)) $w,$h" \
      -font "$FONT" -fill '#101010' -gravity south -pointsize $((bh * 75 / 100)) -annotate +0+$((bh / 10)) 'DEV' "$2"
}
banner "$ART/portrait.png" "$STAGE/art/p.png" 10   # 10: clear of the wordmark
banner "$ART/wide.png" "$STAGE/art/wide.png" 22
banner "$ART/hero.png" "$STAGE/art/hero.png" 18
banner "$ART/logo.png" "$STAGE/art/logo.png" 20
banner "$ART/icon.png" "$STAGE/art/icon.png" 24

# Every library the program and the cores need is the system's or in lib/ (the sysroot is the Frame's).
missing=0
for f in "$STAGE/bin/psxr-vrhost" "$STAGE"/lib/*.so*; do
  while read -r dep; do
    [ -e "$STAGE/lib/$dep" ] && continue
    found=
    for d in "$SYSROOT/usr/lib" "$SYSROOT/lib"; do [ -e "$d/$dep" ] && { found=1; break; }; done
    [ -n "$found" ] || { echo "make-tarball: $(basename "$f") needs $dep, which is neither in lib/ nor on the Frame" >&2; missing=1; }
  done < <(llvm-readelf -d "$f" 2> /dev/null | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p')
done
[ "$missing" = 0 ] || exit 1

# The cores export only libretro's entry points (retro_*): nothing of their own leaks into the host.
for so in "$STAGE"/lib/armsx2_libretro.so "$STAGE"/lib/psxr_ps1_libretro.so "$STAGE"/lib/ppsspp_libretro.so; do
  extra=$(llvm-nm -D --defined-only "$so" | awk '{print $NF}' | grep -v '^retro_' || true)
  [ -z "$extra" ] || { echo "make-tarball: $(basename "$so") exports more than retro_*: $(echo $extra | head -c 300)" >&2; exit 1; }
done
# Never the player's Lossless.dll (Frame Generation reads their own copy).
if find "$STAGE" -iname 'lossless*.dll' | grep -q .; then echo "make-tarball: a Lossless.dll in the stage" >&2; exit 1; fi

tar -C "$STAGE" -czf "$OUT/$NAME.tar.gz" .
echo "$OUT/$NAME.tar.gz ($(du -h "$OUT/$NAME.tar.gz" | cut -f1))"
