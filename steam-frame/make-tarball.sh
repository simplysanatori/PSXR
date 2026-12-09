#!/bin/bash
# Makes the Frame Dev tarball on the desktop from aarch64 builds: psxr-dev-<version>-linux-arm64.tar.gz with
# install.sh at its top level (frame-dev). Nothing is copied to the Frame.
#   steam-frame/make-tarball.sh OUTDIR
# The program is pcsx2-qt (bin/armsx2-qt) with the VR host inside; the PS1 and PSP cores sit in lib/, where it
# looks for them. psxr-vrhost goes in tools/ as a test tool only (no Steam entry runs it).
# The builds (environment, defaults under ~/Documents/Projects/PSXR/builds):
#   PSXR_APP_BUILD    this tree with PSXR_DESKTOP (bin/armsx2-qt, bin/resources, bin/psxr-vrhost, host/shaders)
#                     default desktop-aarch64
#   PSXR_PS2_BUILD    this tree with ENABLE_LIBRETRO (bin/armsx2_libretro.so, for psxr-vrhost)  default desktop-aarch64-libretro
#   PSXR_PS1_BUILD    DuckStation psxr-ps1-fov (bin/psxr_ps1_libretro.so, bin/resources)        default ps1-fov-aarch64
#   PSXR_PSP_BUILD    PPSSPP psxr/psp-fov (lib/ppsspp_libretro.so)                              default rc-aarch64-psp-fov
#   PSXR_PPSSPP_SRC   PPSSPP's tree the PSP build is from, for its assets/ (compatvr.ini)
#                     default worktrees/ppsspp/.claude/worktrees/psp-fov
#   PSXR_ART          the library art (portrait, wide, hero, logo, icon)    default assets/art/final
#   PSXR_SYSROOT      the Frame sysroot, for the libraries the program needs  default ~/frame-build/sysroot
#   PSXR_VERSION      default: git describe of this tree
# Dev art: each picture gets a yellow DEV banner along the bottom (ImageMagick; PSXR_FONT, a bold TTF).
# No BIOS, games, states or keys go in.
set -euo pipefail
OUT=${1:?usage: make-tarball.sh OUTDIR}
TREE=$(cd "$(dirname "$0")/.." && pwd)
P=$HOME/Documents/Projects/PSXR
B=$P/builds
APPB=${PSXR_APP_BUILD:-$B/desktop-aarch64}
PS2=${PSXR_PS2_BUILD:-$B/desktop-aarch64-libretro}
PS1=${PSXR_PS1_BUILD:-$B/ps1-fov-aarch64}
PSP=${PSXR_PSP_BUILD:-$B/rc-aarch64-psp-fov}
PPSSPP_SRC=${PSXR_PPSSPP_SRC:-$P/worktrees/ppsspp/.claude/worktrees/psp-fov}
ART=${PSXR_ART:-$P/assets/art/final}
SYSROOT=${PSXR_SYSROOT:-$HOME/frame-build/sysroot}
FONT=${PSXR_FONT:-/usr/share/fonts/noto/NotoSans-Bold.ttf}
VERSION=${PSXR_VERSION:-$(git -C "$TREE" describe --tags --always 2> /dev/null || echo dev)}
VERSION=${VERSION//\//-}
STAGE=$OUT/stage
NAME=psxr-dev-$VERSION-linux-arm64
rm -rf "$STAGE"
mkdir -p "$STAGE/bin" "$STAGE/lib" "$STAGE/tools" "$STAGE/art" "$STAGE/licenses"

need() { [ -e "$1" ] || { echo "make-tarball: missing $1" >&2; exit 1; }; }
for f in "$APPB/bin/armsx2-qt" "$APPB/bin/resources" "$APPB/bin/psxr-vrhost" "$APPB/host/shaders/LICENSES.txt" \
         "$APPB/bin/resources/vr-profiles/LICENSE.md" "$PS2/bin/armsx2_libretro.so" \
         "$PS1/bin/psxr_ps1_libretro.so" "$PS1/bin/resources" "$PSP/lib/ppsspp_libretro.so" \
         "$PPSSPP_SRC/assets/compatvr.ini"; do need "$f"; done
for f in "$APPB/bin/armsx2-qt" "$APPB/bin/psxr-vrhost"; do
  file -L "$f" | grep -q aarch64 || { echo "make-tarball: $f is not aarch64" >&2; exit 1; }
done

# The programs and the cores, stripped (llvm-strip reads any architecture).
STRIP=$(command -v llvm-strip || command -v strip)
"$STRIP" --strip-unneeded -o "$STAGE/bin/armsx2-qt" "$APPB/bin/armsx2-qt"
"$STRIP" --strip-unneeded -o "$STAGE/tools/psxr-vrhost" "$APPB/bin/psxr-vrhost"
for so in "$PS2/bin/armsx2_libretro.so" "$PS1/bin/psxr_ps1_libretro.so" "$PSP/lib/ppsspp_libretro.so"; do
  "$STRIP" --strip-unneeded -o "$STAGE/lib/$(basename "$so")" "$so"
done
cp -a "$APPB/bin/resources" "$STAGE/bin/resources"      # PCSX2: <program>/resources (vr-profiles in it)
[ -d "$APPB/bin/translations" ] && cp -a "$APPB/bin/translations" "$STAGE/bin/translations"
cp -a "$APPB/host/shaders" "$STAGE/bin/shaders"         # Custom Shader's starter set and LICENSES.txt, next to the program
ln -s ../bin/shaders "$STAGE/tools/shaders"             # psxr-vrhost looks next to itself
cp -a "$PS1/bin/resources" "$STAGE/lib/resources"       # DuckStation: resources next to the core
cp -a "$PPSSPP_SRC/assets" "$STAGE/ppsspp-assets"       # PPSSPP: <system>/PPSSPP
for f in psxr.sh psxr-vrhost.sh install.sh steam-cef.py set-art.py; do cp "$TREE/steam-frame/$f" "$STAGE/$f"; done
mv "$STAGE/psxr-vrhost.sh" "$STAGE/tools/psxr-vrhost.sh"
chmod +x "$STAGE/psxr.sh" "$STAGE/install.sh" "$STAGE/tools/psxr-vrhost.sh"
cp "$TREE/COPYING.GPLv3" "$STAGE/COPYING"
cp "$TREE"/src/vr/menu/licenses/* "$STAGE/licenses/"
# The cores' own licences, from the trees they are built from.
PS1_SRC=$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$PS1/CMakeCache.txt")
cp "$PS1_SRC/LICENSE" "$STAGE/licenses/DuckStation-LICENSE.txt"
cp "$PPSSPP_SRC/LICENSE.TXT" "$STAGE/licenses/PPSSPP-LICENSE.txt"
echo "$VERSION" > "$STAGE/VERSION"

# What the program and the cores load that SteamOS doesn't have: shaderc and its parts (the cores), glslang
# and its default limits (Custom Shader), plutosvg; then anything else a NEEDED entry names that the Frame
# lacks, from deps-aarch64. The rest is the system's.
from_deps() { # LIB: copies it into lib/, or fails
  local src= d
  for d in "$B/deps-aarch64/lib" "$SYSROOT/usr/lib"; do [ -e "$d/$1" ] && { src=$d/$1; break; }; done
  [ -n "$src" ] || return 1
  cp -L "$src" "$STAGE/lib/$1"
}
for l in libshaderc_shared.so.1 libglslang.so.16 libglslang-default-resource-limits.so.16 libSPIRV-Tools-opt.so libSPIRV-Tools.so libplutosvg.so.0 libplutovg.so.1; do
  from_deps "$l" || { echo "make-tarball: no $l in deps-aarch64 or the sysroot" >&2; exit 1; }
done
on_frame() { [ -e "$STAGE/lib/$1" ] || [ -e "$SYSROOT/usr/lib/$1" ] || [ -e "$SYSROOT/lib/$1" ]; }
missing=0
for pass in 1 2 3; do
  missing=0
  for f in "$STAGE/bin/armsx2-qt" "$STAGE/tools/psxr-vrhost" "$STAGE"/lib/*.so*; do
    while read -r dep; do
      on_frame "$dep" && continue
      if [ -e "$B/deps-aarch64/lib/$dep" ]; then cp -L "$B/deps-aarch64/lib/$dep" "$STAGE/lib/$dep"; continue; fi
      echo "make-tarball: $(basename "$f") needs $dep, which is neither in lib/ nor on the Frame" >&2
      missing=1
    done < <(llvm-readelf -d "$f" 2> /dev/null | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p')
  done
  [ "$missing" = 0 ] || exit 1
done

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

# The cores export only libretro's entry points (retro_*): nothing of their own leaks into the program.
for so in "$STAGE"/lib/armsx2_libretro.so "$STAGE"/lib/psxr_ps1_libretro.so "$STAGE"/lib/ppsspp_libretro.so; do
  extra=$(llvm-nm -D --defined-only "$so" | awk '{print $NF}' | grep -v '^retro_' || true)
  [ -z "$extra" ] || { echo "make-tarball: $(basename "$so") exports more than retro_*: $(echo $extra | head -c 300)" >&2; exit 1; }
done
# Never the player's Lossless.dll (Frame Generation reads their own copy).
if find "$STAGE" -iname 'lossless*.dll' | grep -q .; then echo "make-tarball: a Lossless.dll in the stage" >&2; exit 1; fi
# The licences: the program's (GPLv3), the cores', the fonts', the shaders', the VR profiles'.
for f in COPYING licenses/DuckStation-LICENSE.txt licenses/PPSSPP-LICENSE.txt bin/shaders/LICENSES.txt \
         bin/resources/vr-profiles/LICENSE.md; do
  [ -s "$STAGE/$f" ] || { echo "make-tarball: no $f" >&2; exit 1; }
done

tar -C "$STAGE" -czf "$OUT/$NAME.tar.gz" .
echo "$OUT/$NAME.tar.gz ($(du -h "$OUT/$NAME.tar.gz" | cut -f1))"
