#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Looks through a package's folder before it is packed, on every platform:
#   scripts/release/check-files.sh FOLDER [LISTFILE]
# Fails on what a release must not have: a BIOS, a game, a state or memory card, Lossless.dll, a launch.conf,
# logs, keys, test programs, debug files, links that leave the folder; and, inside the files, a build machine's
# home folder, a private key, a Dev copy's name or ARMSX2's update server in use. LISTFILE gets every file with
# its size.
set -euo pipefail
DIR=$(cd "${1:?usage: check-files.sh FOLDER [LISTFILE]}" && pwd)
LIST=${2:-}
bad=0
no() { echo "check-files: $*" >&2; bad=1; }

while IFS= read -r f; do
  n=$(printf '%s' "${f##*/}" | tr '[:upper:]' '[:lower:]')
  case "$n" in
    *.iso | *.cso | *.chd | *.cue | *.gdi | *.mdf | *.nrg | *.pbp | *.ecm | *.m3u | *.elf | *.erom | *.nvm | *.mec) no "a game or BIOS file: $f" ;;
    scph*.bin | ps-*.bin | ps1_rom.bin | ps2-*.bin | rom[0-9].bin | gba_bios* | openbios*) no "a BIOS: $f" ;;
    *.p2s | *.sav | *.state | *.ppst | *.ps2 | *.mcd | *.mcr | *.conquestcard* | *.gs | *.gs.xz | *.gs.zst) no "a state, card or dump: $f" ;;
    lossless*.dll) no "Lossless Scaling's DLL: $f" ;;
    launch.conf | *.log | *.pem | *.key | *.jks | *.keystore | *.p12 | .env | *dsn* | pcsx2.ini | ppsspp.ini | settings.ini) no "a config, log or key: $f" ;;
    *_test | *_test.exe | *-test.exe | *-tests.exe | *.pdb | *.lib | *.exp | *.ilk | *.a | *.la | *.debug | updater.exe | *.orig | *.rej)
      no "a test program or build file: $f" ;;
  esac
done < <(cd "$DIR" && find . \( -type f -o -type l \) | sort)

while IFS= read -r l; do
  t=$(readlink -f "$l" || true)
  case "$t" in "$DIR"/*) [ -e "$t" ] || no "a broken link: $l" ;; *) no "a link that leaves the package: $l" ;; esac
done < <(find "$DIR" -type l)

# Inside the files: any /home/NAME/ or C:\Users\NAME\. /home/user and the like are upstream's own examples, and
# /home/nand is in a web address in one of ReShade's shaders. runner and runneradmin are GitHub's machines.
homes=$(cd "$DIR" && LC_ALL=C grep -raoE '/home/[A-Za-z0-9._-]+/|/Users/[A-Za-z0-9._-]+/|[A-Za-z]:\\Users\\[A-Za-z0-9._ -]+\\' . 2> /dev/null |
  grep -vE ':(/home/(user|username|web_user|deck|nand|runner)/|/Users/runner/|[A-Za-z]:\\Users\\(user|username|runneradmin)\\)$' | sort | uniq -c | sort -rn | head -20 || true)
[ -z "$homes" ] || no "a home folder in these files (count file:path):
$homes"
# GnuTLS has the keys of its self tests in it, the same in every copy.
keys=$(cd "$DIR" && LC_ALL=C grep -rlaE --exclude='libgnutls.so*' -- '-----BEGIN ([A-Z]+ )?PRIVATE KEY-----.{0,3}[A-Za-z0-9+/]{20}' . 2> /dev/null || true)
[ -z "$keys" ] || no "a private key in: $keys"
# (the Frame's install.sh names the old Dev data folder: it moves the saves out of it)
dev=$(cd "$DIR" && LC_ALL=C grep -rlaE 'PSXR[ _-]Dev([^a-z]|$)' . 2> /dev/null | grep -vxF './install.sh' || true)
[ -z "$dev" ] || no "a Dev copy's name in: $dev"
upd=$(cd "$DIR" && LC_ALL=C grep -rlaP 'a\x00?p\x00?i\x00?\.\x00?(a\x00?r\x00?m\x00?s\x00?x|p\x00?c\x00?s\x00?x)\x00?2\x00?\.\x00?n\x00?e\x00?t' . 2> /dev/null || true)
[ -z "$upd" ] || no "ARMSX2's or PCSX2's update server in: $upd"

if [ -n "$LIST" ]; then (cd "$DIR" && find . \( -type f -o -type l \) -printf '%10s  %P %l\n' | sort -k2) > "$LIST"; fi
[ "$bad" = 0 ] || exit 1
echo "check-files: $(find "$DIR" -type f | wc -l) files, nothing that must not ship"
