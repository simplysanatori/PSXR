#!/bin/bash
# Makes the Frame tarball on the desktop from aarch64 builds: psxr-<version>-linux-arm64.tar.gz with install.sh
# and uninstall.sh at its top level (frame-dev). Nothing is copied to the Frame.
#   steam-frame/make-tarball.sh OUTDIR
# The program is pcsx2-qt (bin/armsx2-qt) with the VR host inside; the PS1 and PSP cores sit in lib/, where it
# looks for them. psxr-vrhost goes in tools/ as a test tool only (no Steam entry runs it).
# The builds (environment, defaults under ~/Documents/Projects/PSXR/builds):
#   PSXR_APP_BUILD    this tree with PSXR_DESKTOP (bin/armsx2-qt, bin/resources, bin/psxr-vrhost, host/shaders)
#                     default desktop-aarch64
#   PSXR_PS2_BUILD    this tree with ENABLE_LIBRETRO (bin/armsx2_libretro.so, for psxr-vrhost)  default desktop-aarch64-libretro
#   PSXR_PS1_BUILD    DuckStation psxr-ps1-fov (bin/psxr_ps1_libretro.so, bin/resources)        default ps1-fov-aarch64
#   PSXR_PSP_BUILD    PPSSPP psxr/psp-fov (lib/ppsspp_libretro.so)                              default psp-fov-aarch64
#   PSXR_PPSSPP_SRC   PPSSPP's tree the PSP build is from, for its assets/ (compatvr.ini)
#                     default worktrees/ppsspp/.claude/worktrees/psp-fov
#   PSXR_ART          the official art (portrait, wide, hero, logo, icon, icon-64/128/256), shipped as it is
#                     default assets/art/final
#   PSXR_SYSROOT      the Frame sysroot, for the libraries the program needs  default ~/frame-build/sysroot
#   PSXR_VERSION      default: psxr-version.txt's
# No BIOS, games, states or keys go in.
set -euo pipefail
OUT=${1:?usage: make-tarball.sh OUTDIR}
TREE=$(cd "$(dirname "$0")/.." && pwd)
P=$HOME/Documents/Projects/PSXR
B=$P/builds
APPB=${PSXR_APP_BUILD:-$B/desktop-aarch64}
PS2=${PSXR_PS2_BUILD:-$B/desktop-aarch64-libretro}
PS1=${PSXR_PS1_BUILD:-$B/ps1-fov-aarch64}
PSP=${PSXR_PSP_BUILD:-$B/psp-fov-aarch64}
PPSSPP_SRC=${PSXR_PPSSPP_SRC:-$P/worktrees/ppsspp/.claude/worktrees/psp-fov}
ART=${PSXR_ART:-$P/assets/art/final}
SYSROOT=${PSXR_SYSROOT:-$HOME/frame-build/sysroot}
VERSION=${PSXR_VERSION:-$(head -n 1 "$TREE/psxr-version.txt")}
VERSION=${VERSION#v}
VERSION=${VERSION//\//-}
[ -n "$VERSION" ] || { echo "make-tarball: no version (set PSXR_VERSION)" >&2; exit 1; }
STAGE=$OUT/stage
NAME=psxr-$VERSION-linux-arm64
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
rm -rf "${STAGE:?}/bin/resources/arcade"                # a memory card with Namco's data on it
[ -d "$APPB/bin/translations" ] && cp -a "$APPB/bin/translations" "$STAGE/bin/translations"
cp -a "$APPB/host/shaders" "$STAGE/bin/shaders"         # Custom Shader's starter set and LICENSES.txt, next to the program
ln -s ../bin/shaders "$STAGE/tools/shaders"             # psxr-vrhost looks next to itself
cp -a "$PS1/bin/resources" "$STAGE/lib/resources"       # DuckStation: resources next to the core
cp -a "$PPSSPP_SRC/assets" "$STAGE/ppsspp-assets"       # PPSSPP: <system>/PPSSPP
for f in psxr.sh psxr-vrhost.sh install.sh uninstall.sh steam-cef.py set-art.py; do cp "$TREE/steam-frame/$f" "$STAGE/$f"; done
mv "$STAGE/psxr-vrhost.sh" "$STAGE/tools/psxr-vrhost.sh"
chmod +x "$STAGE/psxr.sh" "$STAGE/install.sh" "$STAGE/uninstall.sh" "$STAGE/tools/psxr-vrhost.sh"
cp "$TREE/COPYING.GPLv3" "$STAGE/COPYING"
cp "$TREE"/src/vr/menu/licenses/* "$STAGE/licenses/"
# The cores' own licences, from the trees they are built from.
PS1_SRC=$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$PS1/CMakeCache.txt")
cp "$PS1_SRC/LICENSE" "$STAGE/licenses/DuckStation-LICENSE.txt"
cp "$PS1_SRC/dep/astcenc/LICENSE.txt" "$STAGE/licenses/astcenc-LICENSE.txt"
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

# The official art, as it is: the Steam library pictures and the icon in the sizes the dock needs.
for f in portrait wide hero logo icon icon-64 icon-128 icon-256; do
  need "$ART/$f.png"
  cp "$ART/$f.png" "$STAGE/art/$f.png"
done

# The cores export only libretro's entry points (retro_*): nothing of their own leaks into the program.
for so in "$STAGE"/lib/armsx2_libretro.so "$STAGE"/lib/psxr_ps1_libretro.so "$STAGE"/lib/ppsspp_libretro.so; do
  extra=$(llvm-nm -D --defined-only "$so" | awk '{print $NF}' | grep -v '^retro_' || true)
  [ -z "$extra" ] || { echo "make-tarball: $(basename "$so") exports more than retro_*: $(echo $extra | head -c 300)" >&2; exit 1; }
done
# Never the player's Lossless.dll (Frame Generation reads their own copy).
if find "$STAGE" -iname 'lossless*.dll' | grep -q .; then echo "make-tarball: a Lossless.dll in the stage" >&2; exit 1; fi
# PCSX2's game patches: without them the PS2 games' widescreen patches are gone.
[ -s "$STAGE/bin/resources/patches.zip" ] || { echo "make-tarball: no bin/resources/patches.zip" >&2; exit 1; }
# The licences: the program's (GPLv3), the cores', the fonts', the shaders', the VR profiles'.
for f in COPYING licenses/DuckStation-LICENSE.txt licenses/astcenc-LICENSE.txt licenses/PPSSPP-LICENSE.txt bin/shaders/LICENSES.txt \
         bin/resources/vr-profiles/LICENSE.md; do
  [ -s "$STAGE/$f" ] || { echo "make-tarball: no $f" >&2; exit 1; }
done

# No BIOS, game, key or Dev name, and no build machine paths (tools/psxr-vrhost is a test tool on purpose).
"$TREE/scripts/release/check-files.sh" "$STAGE" "$OUT/$NAME.files.txt"

tar -C "$STAGE" -czf "$OUT/$NAME.tar.gz" .
echo "$OUT/$NAME.tar.gz ($(du -h "$OUT/$NAME.tar.gz" | cut -f1))"
