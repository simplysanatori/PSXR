#!/bin/bash
# Checks the PSXR tarball's install and uninstall the way Frametanium uses them, in a scratch home folder: a
# stand-in for Steam's debugging port (test/mock-steam-cef.py), a stand-in vrcmd, no real Steam library, SteamVR,
# program or data folder touched. It never starts the emulator.
#   steam-frame/test-release.sh ARCHIVE.tar.gz   test a tarball made by make-tarball.sh
#   steam-frame/test-release.sh --dummy          first stage a dummy package (a copy of a system program as
#                                                bin/armsx2-qt, this tree's scripts, the official art), then test that
# Prints PASS / FAIL lines; exit 1 on any FAIL. PSXR_TEST_KEEP=1 keeps the scratch folder.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
case "${1:-}" in
    "" | -h | --help) sed -n '2,/^set -u/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 2 ;;
esac
REAL=$HOME
REAL_STAT=$(stat -c %Y "$REAL/Games/PSXR" "$REAL/Games/PSXR-Roms" "$REAL/.local/share/PSXR" "$REAL/.local/share/PSXR-Dev" "$REAL/.config/openvr" "$REAL/.local/share/applications/psxr.desktop" 2> /dev/null)
T=$(mktemp -d "${TMPDIR:-/tmp}/psxr-release-test.XXXXXX")
MOCK_PID=
cleanup() { [ -n "$MOCK_PID" ] && kill "$MOCK_PID" 2> /dev/null; if [ -n "${PSXR_TEST_KEEP:-}" ]; then echo "kept $T"; else rm -rf "$T"; fi; }
trap cleanup EXIT
fails=0
ok() { echo "PASS $1"; }
bad() { echo "FAIL $1"; fails=$((fails + 1)); }
check() { local what=$1; shift; if "$@"; then ok "$what"; else bad "$what"; fi; }
jq() { python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); print(eval(sys.argv[2]))' "$@"; }

if [ "$1" = --dummy ]; then
    S=$T/dummy
    mkdir -p "$S/bin/resources" "$S/lib" "$S/tools" "$S/art" "$S/ppsspp-assets" "$S/licenses" "$T/out"
    cp "$(type -P true || echo /bin/true)" "$S/bin/armsx2-qt"
    cp "$S/bin/armsx2-qt" "$S/tools/psxr-vrhost"
    for f in psxr.sh install.sh uninstall.sh steam-cef.py set-art.py; do cp "$HERE/$f" "$S/$f"; done
    cp "$HERE/psxr-vrhost.sh" "$S/tools/psxr-vrhost.sh"
    chmod +x "$S/psxr.sh" "$S/install.sh" "$S/uninstall.sh" "$S/tools/psxr-vrhost.sh"
    for f in portrait wide hero logo icon icon-64 icon-128 icon-256; do cp "$HERE/../../assets/art/final/$f.png" "$S/art/$f.png" 2> /dev/null ||
        cp "${PSXR_ART:-$HOME/Documents/Projects/PSXR/assets/art/final}/$f.png" "$S/art/$f.png"; done
    echo test > "$S/COPYING"
    echo 0.0.0-test > "$S/VERSION"
    ARCHIVE=$T/out/psxr-0.0.0-test-linux-arm64.tar.gz
    tar -C "$S" -czf "$ARCHIVE" .
else
    ARCHIVE=$(readlink -f "$1")
fi
[ -f "$ARCHIVE" ] || { echo "no such file: $ARCHIVE" >&2; exit 2; }

H=$T/home
mkdir -p "$H/.local/share/Steam/userdata/1234/config/grid"
printf '#!/bin/bash\necho "$@" >> "%s/vrcmd.log"\n' "$T" > "$T/vrcmd"; chmod +x "$T/vrcmd"
python3 -I "$HERE/test/mock-steam-cef.py" 0 "$T/state.json" "$T/mock.log" &
MOCK_PID=$!
for _ in $(seq 50); do [ -s "$T/state.json.port" ] && break; sleep 0.1; done
PORT=$(cat "$T/state.json.port" 2> /dev/null)
[ -n "$PORT" ] || { echo "the Steam stand-in did not start" >&2; exit 2; }
# Only the scratch home: no PSXR_APP / PSXR_HOME, so the defaults under HOME are what is tested.
export HOME=$H AF_CEF_PORT=$PORT PSXR_VRCMD=$T/vrcmd PSXR_VRSERVER_RUNNING=1
unset PSXR_APP PSXR_HOME PSXR_SKIP_STEAM PSXR_DRY_RUN PSXR_STEAM_DIR SteamAppId XDG_CONFIG_HOME XDG_DATA_HOME XDG_CACHE_HOME XDG_STATE_HOME
APP=$H/Games/PSXR/app
DATA=$H/.local/share/PSXR
OLD=$H/.local/share/PSXR-Dev
nshort() { jq "$T/state.json" 'len(d["shortcuts"])' 2> /dev/null || echo 0; }
sc() { jq "$T/state.json" "list(d['shortcuts'].values())[0]$1"; }

# ---- 0. the archive, unpacked as Frametanium does
U=$H/.local/share/frametanium/apps/psxr
mkdir -p "$U" && tar -xzf "$ARCHIVE" -C "$U"
VER=$(head -n 1 "$U/VERSION" 2> /dev/null)
check "archive: install.sh, uninstall.sh and VERSION at the top" test -x "$U/install.sh" -a -x "$U/uninstall.sh" -a -n "$VER"
check "archive: name carries the VERSION, no dev in either" sh -c "test '$(basename "$ARCHIVE")' = 'psxr-$VER-linux-arm64.tar.gz' && ! echo '$VER' | grep -qi dev"
for f in bin/armsx2-qt psxr.sh steam-cef.py set-art.py COPYING art/portrait.png art/wide.png art/hero.png art/logo.png art/icon.png art/icon-64.png art/icon-128.png art/icon-256.png; do
    check "archive has $f" test -e "$U/$f"
done
check "archive: no BIOS, saves, settings, game files or Lossless.dll" test -z "$(cd "$U" && find . \( -iname '*.iso' -o -iname '*.chd' -o -iname '*.bin' -a -path '*bios*' -o -iname '*.p2s' -o -iname 'PCSX2.ini' -o -iname 'launch.conf' -o -iname '*.log' -o -iname 'lossless*.dll' \) | head -1)"
check "archive: art is the official art, no banner (same bytes as assets/art/final)" sh -c "
    for f in portrait wide hero logo icon icon-64 icon-128 icon-256; do cmp -s '$U/art/'\$f.png '$HERE/../../assets/art/final/'\$f.png || cmp -s '$U/art/'\$f.png \"\${PSXR_ART:-$REAL/Documents/Projects/PSXR/assets/art/final}/\$f.png\" || exit 1; done"
check "archive: no Dev name in the scripts" sh -c "! grep -l 'PSXR-Dev\|PSXR (Dev)' '$U/psxr.sh' '$U/uninstall.sh' | grep -q ."

# ---- 1. a fresh install from the unpacked folder: no terminal, no questions
(cd "$U" && bash ./install.sh < /dev/null > "$T/i1.log" 2>&1); rc=$?
check "fresh install: exit 0" test $rc -eq 0
for f in bin/armsx2-qt psxr.sh install.sh uninstall.sh steam-cef.py set-art.py VERSION COPYING psxr.vrmanifest art/portrait.png art/wide.png art/hero.png art/logo.png art/icon.png art/icon-64.png art/icon-128.png art/icon-256.png; do
    check "installed $f" test -e "$APP/$f"
done
check "installed programs are executable" test -x "$APP/bin/armsx2-qt" -a -x "$APP/psxr.sh" -a -x "$APP/uninstall.sh" -a -x "$APP/install.sh"
check "installed VERSION matches" test "$(head -n 1 "$APP/VERSION")" = "$VER"
check "data folder made, with the links" test -d "$DATA/ARMSX2/bios" -a -L "$DATA/ARMSX2/system/PPSSPP"
check "no PSXR-Dev folder made" test ! -e "$OLD" -a ! -e "$H/Games/PSXR-Dev"
check "one shortcut" test "$(nshort)" = 1
APPID=$(jq "$T/state.json" 'list(d["shortcuts"])[0]')
check "shortcut is PSXR" test "$(sc '["name"]')" = "PSXR"
check "shortcut runs psxr.sh" test "$(sc '["exe"]')" = "\"$APP/psxr.sh\""
check "shortcut starts in the program folder" test "$(sc '["start"]')" = "\"$APP\""
check "library art set (portrait, hero, logo, wide)" test "$(sc '["art"]' | grep -o "'[0-3]': [1-9]" | cut -c2 | sort | tr -d '\n')" = 0123
check "icon set from the installed art" test "$(sc '["icon"]')" = "$APP/art/icon.png"
check "grid art files for the appid" test -f "$H/.local/share/Steam/userdata/1234/config/grid/${APPID}p.png" -a -f "$H/.local/share/Steam/userdata/1234/config/grid/${APPID}_hero.png"
for kv in preferredRefreshRate:120 resolutionOverride:2160 framesToThrottle:0 additionalFramesToPredict:0 motionSmoothingOverride:2; do
    check "SteamVR ${kv%:*} set to ${kv#*:} for the entry" grep -q -- "--set-settings-int steam.app.$APPID.${kv%:*} ${kv#*:}\$" "$T/vrcmd.log"
done
check "SteamVR told about the app manifest" grep -q -- "--appmanifest $APP/psxr.vrmanifest" "$T/vrcmd.log"
check "manifest names the entry's app key and the launcher" sh -c "grep -q 'steam.app.$APPID' '$APP/psxr.vrmanifest' && grep -q '$APP/psxr.sh' '$APP/psxr.vrmanifest'"
check "icon theme PNG and desktop file made" test -f "$H/.local/share/icons/hicolor/256x256/apps/psxr.png" -a -f "$H/.local/share/applications/psxr.desktop"
check "desktop file starts the entry" grep -q "^Exec=steam steam://rungameid/$(printf %u $(( (APPID << 32) | 0x02000000 )))\$" "$H/.local/share/applications/psxr.desktop"
check "psxr.sh does not set SteamVR values at launch" sh -c "! grep -q 'set-settings-int\|vrcmd' '$APP/psxr.sh'"
check "the real program folder, data folders and SteamVR config were not touched" test "$(stat -c %Y "$REAL/Games/PSXR" "$REAL/Games/PSXR-Roms" "$REAL/.local/share/PSXR" "$REAL/.local/share/PSXR-Dev" "$REAL/.config/openvr" "$REAL/.local/share/applications/psxr.desktop" 2> /dev/null)" = "$REAL_STAT"

# ---- 2. again: the same entry and appid, nothing duplicated, data kept
echo "keep = 1" > "$DATA/launch.conf"; mkdir -p "$DATA/ARMSX2/inis"; echo "keep = 1" > "$DATA/ARMSX2/inis/PCSX2.ini"; echo save > "$DATA/marker"
SUM1=$(cd "$APP" && find . -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum)
(cd "$U" && bash ./install.sh < /dev/null > "$T/i2.log" 2>&1); rc=$?
check "second install: exit 0" test $rc -eq 0
check "second install: still one shortcut, same appid" test "$(nshort)" = 1 -a "$(jq "$T/state.json" 'list(d["shortcuts"])[0]')" = "$APPID"
check "second install: said it was updating the entry" grep -q "updating it" "$T/i2.log"
check "second install: installed files unchanged" test "$(cd "$APP" && find . -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum)" = "$SUM1"
check "second install: settings and saves kept" test "$(cat "$DATA/launch.conf")" = "keep = 1" -a "$(cat "$DATA/ARMSX2/inis/PCSX2.ini")" = "keep = 1" -a -f "$DATA/marker"
(cd "$APP" && bash ./install.sh < /dev/null > "$T/i2b.log" 2>&1); rc=$?
check "install.sh run from the program folder: exit 0, one shortcut" test $rc -eq 0 -a "$(nshort)" = 1

# ---- 3. no Steam, no questions; the files only; dry run
(cd "$U" && PSXR_APP=$T/app-nosteam AF_CEF_PORT=1 bash ./install.sh < /dev/null > "$T/i3.log" 2>&1); rc=$?
check "Steam down: exit 0, program installed, entry skipped, says so" sh -c "test $rc -eq 0 && test -x '$T/app-nosteam/bin/armsx2-qt' && grep -q 'Steam was not reachable' '$T/i3.log' && test '$(nshort)' = 1"
(cd "$U" && PSXR_APP=$T/app-skip PSXR_SKIP_STEAM=1 bash ./install.sh < /dev/null > "$T/i4.log" 2>&1); rc=$?
check "PSXR_SKIP_STEAM: exit 0, files only, still one shortcut" test $rc -eq 0 -a -x "$T/app-skip/psxr.sh" -a "$(nshort)" = 1
(cd "$U" && PSXR_APP=$T/app-dry PSXR_SKIP_STEAM= bash ./install.sh --dry-run < /dev/null > "$T/idry.log" 2>&1); rc=$?
check "dry run: exit 0, nothing made, SteamVR calls listed" sh -c "test $rc -eq 0 && test ! -e '$T/app-dry' && grep -q 'set-settings-int steam.app.2147483648.resolutionOverride 2160' '$T/idry.log'"
rm -rf "$T/app-nosteam" "$T/app-skip"

# ---- 4. uninstall from the unpacked folder (Frametanium's removal): entry, program, art and dock icon go, data stays
(cd "$U" && bash ./uninstall.sh < /dev/null > "$T/u1.log" 2>&1); rc=$?
check "uninstall: exit 0" test $rc -eq 0
check "uninstall: shortcut removed" test "$(nshort)" = 0
check "uninstall: program folder removed" test ! -e "$APP" -a ! -e "$H/Games/PSXR"
check "uninstall: grid art removed" test -z "$(ls "$H/.local/share/Steam/userdata/1234/config/grid/" | grep "^$APPID" | head -1)"
check "uninstall: dock icon files removed" test ! -e "$H/.local/share/icons/hicolor/256x256/apps/psxr.png" -a ! -e "$H/.local/share/applications/psxr.desktop"
check "uninstall: data kept" test -f "$DATA/marker" -a -f "$DATA/launch.conf"
(cd "$U" && bash ./uninstall.sh < /dev/null > "$T/u2.log" 2>&1); rc=$?
check "uninstall again: exit 0" test $rc -eq 0
(cd "$U" && bash ./install.sh < /dev/null > /dev/null 2>&1)
(cd "$APP" && bash ./uninstall.sh < /dev/null > "$T/u2b.log" 2>&1); rc=$?
check "uninstall from the installed copy: exit 0, entry and folder gone" test $rc -eq 0 -a "$(nshort)" = 0 -a ! -e "$APP"
(cd "$U" && bash ./install.sh < /dev/null > /dev/null 2>&1)
(cd "$U" && bash ./uninstall.sh --purge < /dev/null > "$T/u3.log" 2>&1); rc=$?
check "uninstall --purge: exit 0, data folder gone" test $rc -eq 0 -a ! -e "$DATA" -a ! -e "$APP" -a "$(nshort)" = 0

# ---- 5. the data folder of the Dev builds: moved to PSXR, paths rewritten, the roms folder left alone
mkdir -p "$OLD/ARMSX2/inis" "$OLD/ARMSX2/bios" "$H/Games/PSXR-Roms"
echo "bios" > "$OLD/ARMSX2/bios/scph.bin"; echo save > "$OLD/marker"; echo rom > "$H/Games/PSXR-Roms/game.chd"
printf 'GAME=%s/Games/PSXR-Roms/game.chd\nSTATE=%s/.local/share/PSXR-Dev/ARMSX2/sstates/a.p2s\n' "$H" "$H" > "$OLD/launch.conf"
printf '[Folders]\nBios = %s/.local/share/PSXR-Dev/ARMSX2/bios\n[GameList]\nRecursivePaths = %s/Games/PSXR-Roms\n' "$H" "$H" > "$OLD/ARMSX2/inis/PCSX2.ini"
(cd "$U" && PSXR_SKIP_STEAM=1 bash ./install.sh < /dev/null > "$T/m1.log" 2>&1); rc=$?
check "migration: exit 0, PSXR-Dev gone, PSXR has its files" test $rc -eq 0 -a ! -e "$OLD" -a -f "$DATA/marker" -a -f "$DATA/ARMSX2/bios/scph.bin"
check "migration: launch.conf and the ini point at PSXR" sh -c "grep -q 'STATE=$H/.local/share/PSXR/ARMSX2' '$DATA/launch.conf' && grep -q 'Bios = $H/.local/share/PSXR/ARMSX2/bios' '$DATA/ARMSX2/inis/PCSX2.ini' && ! grep -rq 'PSXR-Dev' '$DATA/launch.conf' '$DATA/ARMSX2/inis'"
check "migration: PSXR-Roms untouched, in the files too" sh -c "grep -q '$H/Games/PSXR-Roms/game.chd' '$DATA/launch.conf' && grep -q 'RecursivePaths = $H/Games/PSXR-Roms' '$DATA/ARMSX2/inis/PCSX2.ini' && test -f '$H/Games/PSXR-Roms/game.chd'"
check "migration: said it moved" grep -q "^moved .*PSXR-Dev to " "$T/m1.log"
mkdir -p "$OLD"; echo old > "$OLD/marker"
(cd "$U" && PSXR_SKIP_STEAM=1 bash ./install.sh < /dev/null > "$T/m2.log" 2>&1); rc=$?
check "both folders: left both alone and said so" sh -c "test $rc -eq 0 && test \"\$(cat '$OLD/marker')\" = old && test \"\$(cat '$DATA/marker')\" = save && grep -q 'Both .* exist' '$T/m2.log'"
rm -rf "$OLD"
(cd "$U" && PSXR_SKIP_STEAM=1 bash ./uninstall.sh --purge < /dev/null > /dev/null 2>&1)
check "uninstall --purge never touches PSXR-Roms" test -f "$H/Games/PSXR-Roms/game.chd"

echo
if [ "$fails" = 0 ]; then echo "all checks passed"; else echo "$fails check(s) failed"; exit 1; fi
