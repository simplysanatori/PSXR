#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Packs a Linux x86_64 build (build.sh) as psxr-VERSION-linux-x86_64.AppImage and .tar.gz, with
# SHA256SUMS-linux-x86_64.txt and a list of the files in both:
#   scripts/pcvr/package-linux.sh BUILDDIR OUTDIR
# The two hold the same tree: bin/ (the program, its resources and shaders, system/PPSSPP), lib/ (the PS1 and PSP
# cores, Qt and the other libraries), plugins/ (Qt's), share/. The system brings glibc, the graphics driver, X11
# or Wayland and the OpenXR runtime.
# The environment: PSXR_DEPS as for build.sh, PSXR_PS1_SRC and PSXR_PSP_SRC (licences, PPSSPP's files),
# PSXR_DOWNLOADS (where linuxdeploy is kept; checked against the SHA-256 below).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
BUILD=$(cd "${1:?usage: package-linux.sh BUILDDIR OUTDIR}" && pwd)
mkdir -p "${2:?usage: package-linux.sh BUILDDIR OUTDIR}"
OUT=$(cd "$2" && pwd)
DEPS=${PSXR_DEPS:?set PSXR_DEPS to the prefix with the libraries}
PS1_SRC=${PSXR_PS1_SRC:-$ROOT/cores/ps1}
PSP_SRC=${PSXR_PSP_SRC:-$ROOT/cores/psp}
DL=${PSXR_DOWNLOADS:-$BUILD/downloads}
mkdir -p "$DL"
DL=$(cd "$DL" && pwd)
VERSION=$(head -n 1 "$ROOT/psxr-version.txt")
NAME=psxr-$VERSION-linux-x86_64
WORK=$(mktemp -d "$BUILD/pack.XXXXXX")
trap 'rm -rf "${WORK:?}"' EXIT
STRIP=$(command -v llvm-strip-18 || command -v strip)

fetch() { # FILE SHA256 URL
  if ! echo "$2  $DL/$1" | sha256sum -c --quiet - 2> /dev/null; then
    curl -fL --retry 5 --retry-delay 5 -o "$DL/$1" "$3"
    echo "$2  $DL/$1" | sha256sum -c -
  fi
  [ -x "$DL/$1" ] || chmod +x "$DL/$1"
}
fetch linuxdeploy-x86_64.AppImage c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d \
  https://github.com/linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage
fetch linuxdeploy-plugin-qt-x86_64.AppImage 15106be885c1c48a021198e7e1e9a48ce9d02a86dd0a1848f00bdbf3c1c92724 \
  https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/1-alpha-20250213-1/linuxdeploy-plugin-qt-x86_64.AppImage
fetch linuxdeploy-plugin-appimage-x86_64.AppImage 992d502a248e14ab185448ddf6f6e7d25558cb84d4623c354c3af350c25fccb3 \
  https://github.com/linuxdeploy/linuxdeploy-plugin-appimage/releases/download/1-alpha-20250213-1/linuxdeploy-plugin-appimage-x86_64.AppImage
export APPIMAGE_EXTRACT_AND_RUN=1 # no FUSE on build machines

APP=$WORK/AppDir
U=$APP/usr
mkdir -p "$U/bin/system" "$U/lib" "$U/share/applications" "$U/share/icons/hicolor/256x256/apps" "$U/share/doc/psxr"
"$STRIP" --strip-unneeded -o "$U/bin/psxr" "$BUILD/app/bin/armsx2-qt"
"$STRIP" --strip-unneeded -o "$U/lib/psxr_ps1_libretro.so" "$BUILD/ps1/bin/psxr_ps1_libretro.so"
"$STRIP" --strip-unneeded -o "$U/lib/ppsspp_libretro.so" "$BUILD/psp/lib/ppsspp_libretro.so"
cp "$ROOT/scripts/pcvr/psxr.desktop" "$U/share/applications/psxr.desktop"
cp "$ROOT/scripts/pcvr/psxr.png" "$U/share/icons/hicolor/256x256/apps/psxr.png"

# The libraries: Qt and what the program and the cores name, then what they open by name while running (shaderc
# for all three consoles, the OpenXR loader). linuxdeploy's own strip breaks Qt (patchelf, then strip), so it
# copies from a stripped copy of the prefix.
SDEPS=$WORK/deps
mkdir -p "$SDEPS"
cp -a "$DEPS/." "$SDEPS/"
find "$SDEPS" -type f -name '*.so*' -exec "$STRIP" --strip-unneeded {} +
mkdir -p "$WORK/plugins"
ln -s "$DL/linuxdeploy-plugin-qt-x86_64.AppImage" "$WORK/plugins/linuxdeploy-plugin-qt"
ln -s "$DL/linuxdeploy-plugin-appimage-x86_64.AppImage" "$WORK/plugins/linuxdeploy-plugin-appimage"
cat > "$WORK/qmake" << QMAKE
#!/bin/sh
"$DEPS/bin/qmake" "\$@" | sed 's#$DEPS#$SDEPS#g'
QMAKE
chmod +x "$WORK/qmake"
(cd "$WORK" && PATH="$WORK/plugins:$PATH" LD_LIBRARY_PATH="$SDEPS/lib" QMAKE="$WORK/qmake" NO_STRIP=1 \
  EXTRA_QT_MODULES="svg;waylandclient;waylandcompositor;xcbqpa" EXTRA_PLATFORM_PLUGINS="libqwayland.so;libqxcb.so;libqoffscreen.so" \
  "$DL/linuxdeploy-x86_64.AppImage" --appdir "$APP" --plugin qt \
  --executable "$U/bin/psxr" --deploy-deps-only "$U/lib/psxr_ps1_libretro.so" --deploy-deps-only "$U/lib/ppsspp_libretro.so" \
  --library "$SDEPS/lib/libshaderc_shared.so.1" --library "$SDEPS/lib/libopenxr_loader.so.1" \
  --desktop-file "$U/share/applications/psxr.desktop" --icon-file "$U/share/icons/hicolor/256x256/apps/psxr.png" \
  --custom-apprun "$ROOT/scripts/pcvr/psxr.sh")
ln -sf libshaderc_shared.so.1 "$U/lib/libshaderc_shared.so" # DuckStation's name for it
for so in "$U/lib/psxr_ps1_libretro.so" "$U/lib/ppsspp_libretro.so"; do
  patchelf --set-rpath '$ORIGIN' "$so" # what a core opens comes from lib/, not from the system
done

# The program's own files. AppRun (psxr.sh) starts the program itself: Qt's start hooks are not used.
mkdir -p "$WORK/unused"
for f in apprun-hooks AppRun AppRun.wrapped; do [ ! -e "$APP/$f" ] || mv "$APP/$f" "$WORK/unused/"; done
install -m 755 "$ROOT/scripts/pcvr/psxr.sh" "$APP/AppRun"
[ ! -d "$U/translations" ] || mv "$U/translations" "$WORK/unused-translations"
cp -a "$BUILD/app/bin/resources" "$U/bin/resources"
rm -rf "${U:?}/bin/resources/arcade" # a memory card with Namco's data on it
cp -a "$BUILD/app/bin/translations" "$U/bin/translations"
cp -a "$BUILD/app/host/shaders" "$U/bin/shaders"
cp -a "$BUILD/ps1/bin/resources" "$U/lib/resources"
cp -a "$PSP_SRC/assets" "$U/bin/system/PPSSPP"
bash "$ROOT/scripts/release/licences.sh" "$U/share/doc/psxr" "$PS1_SRC" "$PSP_SRC"
# The licences of the libraries that came from the distribution's packages.
for so in "$U"/lib/*.so*; do
  sys=/usr/lib/x86_64-linux-gnu/${so##*/}
  { [ -e "$sys" ] && [ ! -e "$DEPS/lib/${so##*/}" ]; } || continue
  real=$(basename "$(readlink -f "$sys")") # Debian says /lib or /usr/lib: the name is enough
  pkg=$(dpkg -S "*/x86_64-linux-gnu/$real" 2> /dev/null | awk -F: 'NR == 1 {print $1}' || true)
  { [ -n "$pkg" ] && [ -s "/usr/share/doc/$pkg/copyright" ]; } || { echo "package-linux: no licence for ${so##*/}" >&2; exit 1; }
  cp -L "/usr/share/doc/$pkg/copyright" "$U/share/doc/psxr/libraries/$pkg.txt"
done
echo "$VERSION" > "$U/share/doc/psxr/VERSION"

# Every library a file here names is here, or one the system always has.
missing=$(find "$U/bin/psxr" "$U/lib" "$U/plugins" -type f \( -name '*.so*' -o -name psxr \) -print0 |
  LD_LIBRARY_PATH="$U/lib" xargs -0 ldd 2> /dev/null | awk '/not found/ {print $1}' | sort -u)
[ -z "$missing" ] || { echo "package-linux: libraries missing: $missing" >&2; exit 1; }
bash "$ROOT/scripts/release/check-files.sh" "$APP" "$OUT/$NAME.files.txt"

# The runtime in front of an AppImage is taken from linuxdeploy's own: pinned with it, nothing more to fetch.
OFFSET=$(env -u APPIMAGE_EXTRACT_AND_RUN "$DL/linuxdeploy-x86_64.AppImage" --appimage-offset)
head -c "$OFFSET" "$DL/linuxdeploy-x86_64.AppImage" > "$WORK/runtime"
(cd "$WORK" && ARCH=x86_64 LDAI_OUTPUT="$WORK/$NAME.AppImage" LDAI_RUNTIME_FILE="$WORK/runtime" LDAI_NO_APPSTREAM=1 \
  "$WORK/plugins/linuxdeploy-plugin-appimage" --appdir "$APP")
mv -f "$WORK/$NAME.AppImage" "$OUT/$NAME.AppImage"

mv "$U" "$WORK/$NAME"
install -m 755 "$ROOT/scripts/pcvr/psxr.sh" "$WORK/$NAME/psxr"
tar -C "$WORK" --owner=0 --group=0 --numeric-owner -czf "$OUT/$NAME.tar.gz" "$NAME"
for f in "$OUT/$NAME.AppImage" "$WORK/$NAME/psxr"; do # both start
  QT_QPA_PLATFORM=offscreen "$f" -version > "$WORK/version.txt" 2>&1 || true
  grep -qF "$VERSION" "$WORK/version.txt" || { echo "package-linux: $f doesn't start:" >&2; cat "$WORK/version.txt" >&2; exit 1; }
done
(cd "$OUT" && sha256sum "$NAME.AppImage" "$NAME.tar.gz" > SHA256SUMS-linux-x86_64.txt)
ls -l "$OUT"
