#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Collects the licences of everything a PC package has in it:
#   scripts/release/licences.sh OUTDIR PS1_SOURCE PSP_SOURCE
# The program's (GPLv3) and the cores' own at the top; each library's under program/, ps1-core/, psp-core/ (built
# in) and libraries/ (scripts/pcvr/build-extra-deps.sh, from $PSXR_DEPS). ThirdPartyLicenses.html is PCSX2's.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${1:?usage: licences.sh OUTDIR PS1_SOURCE PSP_SOURCE}
PS1=${2:?}
PSP=${3:?}
mkdir -p "$OUT/program" "$OUT/ps1-core" "$OUT/psp-core"
cp "$ROOT/COPYING.GPLv3" "$OUT/COPYING"
cp "$ROOT/bin/docs/ThirdPartyLicenses.html" "$OUT/"
cp "$ROOT"/src/vr/menu/licenses/* "$OUT/"
cp "$ROOT/src/vr/post/slang/LICENSES.txt" "$OUT/Shaders-LICENSES.txt"
cp "$PS1/LICENSE" "$OUT/DuckStation-LICENSE.txt"
cp "$PSP/LICENSE.TXT" "$OUT/PPSSPP-LICENSE.txt"

each() { # FOLDER_OF_LIBRARIES OUT
  local f lib
  while IFS= read -r f; do
    lib=${f%%/*}
    cp "$1/$f" "$2/$lib-$(basename "${f%.*}").txt"
  done < <(cd "$1" && find . -mindepth 2 -maxdepth 2 -type f \( -iname 'licen[cs]e*' -o -iname 'copying*' \) -printf '%P\n' |
    grep -viE '\.(cpp|h|py|cmake|cfg)$' | sort)
}
each "$ROOT/3rdparty" "$OUT/program"
each "$PS1/dep" "$OUT/ps1-core"
each "$PSP/ext" "$OUT/psp-core"
mkdir -p "$OUT/libraries"
cp "$ROOT"/scripts/release/licences/* "$OUT/libraries/" # Qt and SDL
if [ -d "${PSXR_DEPS:-/nonexistent}/share/psxr-licences" ]; then
  cp "$PSXR_DEPS"/share/psxr-licences/* "$OUT/libraries/"
fi
for f in COPYING DuckStation-LICENSE.txt PPSSPP-LICENSE.txt Shaders-LICENSES.txt GoogleSansFlex-OFL.txt ps1-core/astcenc-LICENSE.txt; do
  [ -s "$OUT/$f" ] || { echo "licences: no $f" >&2; exit 1; }
done
