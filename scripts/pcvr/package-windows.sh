#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Packs a Windows x64 build (build.sh, in Git's bash after vcvars64) as psxr-VERSION-windows-x64.zip, with
# SHA256SUMS-windows-x64.txt and a list of its files:
#   scripts/pcvr/package-windows.sh BUILDDIR OUTDIR
# In the zip: psxr-VERSION-windows-x64/ with PSXR.exe, Qt and the other DLLs, resources/, translations/,
# shaders/, system/PPSSPP, lib/ (the PS1 and PSP cores), licences/.
# The environment as for package-linux.sh.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
BUILD=$(cd "${1:?usage: package-windows.sh BUILDDIR OUTDIR}" && pwd)
mkdir -p "${2:?usage: package-windows.sh BUILDDIR OUTDIR}"
OUT=$(cd "$2" && pwd)
DEPS=${PSXR_DEPS:?set PSXR_DEPS to the prefix with the libraries}
PS1_SRC=${PSXR_PS1_SRC:-$ROOT/cores/ps1}
PSP_SRC=${PSXR_PSP_SRC:-$ROOT/cores/psp}
VERSION=$(head -n 1 "$ROOT/psxr-version.txt")
NAME=psxr-$VERSION-windows-x64
WORK=$(mktemp -d "$BUILD/pack.XXXXXX")
trap 'rm -rf "${WORK:?}"' EXIT
S=$WORK/$NAME
mkdir -p "$S/lib" "$S/system"

# PCSX2's install step puts the program, its DLLs and Qt (windeployqt) in the tree's bin/.
cmake --install "$BUILD/app"
(cd "$ROOT/bin" && tar --exclude='*.pdb' --exclude='*.ilk' --exclude='*.lib' --exclude='*.exp' --exclude=./docs \
  --exclude=./utils --exclude=./resources-overlay --exclude=./resources/arcade --exclude=updater.exe -cf - .) | tar -C "$S" -xf -
[ -f "$S/PSXR.exe" ] || { echo "package-windows: no PSXR.exe in bin/" >&2; exit 1; }
for d in archive.dll libcurl.dll openxr_loader.dll; do
  cp "$DEPS/bin/$d" "$S/$d"
done
# PCSX2's game patches: the copy in the tree, as pcsx2_copy_runtime_resources takes it elsewhere.
cp "$ROOT/platforms/android/app/src/main/assets/resources/patches.zip" "$S/resources/patches.zip"
[ -d "$S/translations" ] || cp -r "$BUILD/app/bin/translations" "$S/translations"
cp -r "$BUILD/app/host/shaders" "$S/shaders"
core() { # NAME: wherever the generator put it
  local f
  f=$(find "$BUILD/ps1" "$BUILD/psp" -name "$1" -not -path '*/CMakeFiles/*' | head -n 1)
  [ -n "$f" ] || { echo "package-windows: no $1" >&2; exit 1; }
  cp "$f" "$S/lib/$1"
}
core psxr_ps1_libretro.dll
core ppsspp_libretro.dll
cp -r "$BUILD/ps1/bin/resources" "$S/lib/resources"
cp -r "$PSP_SRC/assets" "$S/system/PPSSPP"
bash "$ROOT/scripts/release/licences.sh" "$S/licences" "$PS1_SRC" "$PSP_SRC"

# The DLLs the program and the cores name are here, or Windows' own.
missing=0
while IFS= read -r f; do
  while IFS= read -r d; do
    l=$(printf '%s' "$d" | tr '[:upper:]' '[:lower:]')
    case "$l" in api-ms-win-* | ext-ms-*) continue ;; esac
    if ! find "$S" -maxdepth 1 -iname "$l" | grep -q . && [ ! -e "/c/Windows/System32/$l" ]; then
      echo "package-windows: $(basename "$f") needs $d" >&2
      missing=1
    fi
    # The runner has Visual C++'s runtime installed, a player's PC may not.
    case "$l" in msvcp140*.dll | vcruntime140*.dll | concrt140.dll)
      find "$S" -maxdepth 1 -iname "$l" | grep -q . || cp "/c/Windows/System32/$l" "$S/$l" ;;
    esac
  done < <(dumpbin -nologo -dependents "$(cygpath -w "$f")" | tr -d '\r' | sed -n 's/^    \([^ ]*\.[dD][lL][lL]\)$/\1/p')
done < <(find "$S" -name '*.dll' -o -name '*.exe')
[ "$missing" = 0 ] || exit 1
bash "$ROOT/scripts/release/check-files.sh" "$S" "$OUT/$NAME.files.txt"

(cd "$WORK" && 7z a -tzip -mx=9 "$(cygpath -w "$WORK/$NAME.zip")" "$NAME" > /dev/null)
mv -f "$WORK/$NAME.zip" "$OUT/$NAME.zip"
(cd "$OUT" && sha256sum "$NAME.zip" | sed 's/ \*/  /' > SHA256SUMS-windows-x64.txt)
ls -l "$OUT"
