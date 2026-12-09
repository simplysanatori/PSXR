#!/bin/bash
# Installs a PSXR Dev build on the Steam Frame from the unpacked tarball this script is in: the program
# (pcsx2-qt with the VR host, the PS1 and PSP cores) to ~/Games/PSXR-Dev/app, its data folder at
# ~/.local/share/PSXR-Dev, and a "PSXR (Dev)" entry in the Steam library that runs psxr.sh, with the Dev art
# (yellow DEV banner). Safe to run again: it updates the same entry and leaves settings, BIOS files, saves,
# states and launch.conf alone. It never starts a game. tools/ holds psxr-vrhost, a test tool with no entry.
#   ./install.sh [--dry-run] [--skip-steam]
#     --dry-run     prints what it would copy and every Steam call, changes nothing
#     --skip-steam  only the files (Steam need not be running)
# Before the first game: put your PS2 BIOS in ~/.local/share/PSXR-Dev/ARMSX2/bios and the PS1 BIOS in
# ARMSX2/system/. The game list's folders: Settings > Game List, or GAMES_DIR= in launch.conf before the first
# start (psxr.sh has the rest).
#
# For a trial install these environment variables redirect it:
#   PSXR_APP=DIR        where the program goes (default ~/Games/PSXR-Dev/app)
#   PSXR_HOME=DIR       the data folder (default ~/.local/share/PSXR-Dev)
#   AF_CEF_PORT=N       Steam's debugging port (default 8080)
#   PSXR_STEAM_DIR=DIR  Steam's folder, for the art files (default ~/.local/share/Steam)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
DEST=${PSXR_APP:-$HOME/Games/PSXR-Dev/app}
DATA=${PSXR_HOME:-$HOME/.local/share/PSXR-Dev}
STEAM=${PSXR_STEAM_DIR:-$HOME/.local/share/Steam}
CEFPORT=${AF_CEF_PORT:-8080}
NAME="PSXR (Dev)"
DRY=
SKIP_STEAM=
while [ $# -gt 0 ]; do
  case "$1" in
    --dry-run) DRY=1; shift ;;
    --skip-steam) SKIP_STEAM=1; shift ;;
    -h | --help) sed -n '2,/^set -e/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 0 ;;
    *) echo "usage: $0 [--dry-run] [--skip-steam]" >&2; exit 2 ;;
  esac
done
act() { if [ -n "$DRY" ]; then echo "[dry run] would run: $*"; else "$@"; fi; }

[ -x "$HERE/bin/armsx2-qt" ] && [ -f "$HERE/psxr.sh" ] || { echo "$HERE is not an unpacked PSXR tarball" >&2; exit 1; }
VERSION=$(head -n 1 "$HERE/VERSION" 2> /dev/null || echo dev)
if pgrep -f "AppId=" > /dev/null 2>&1; then
  echo "A game is running from Steam. Quit it and run install.sh again." >&2
  exit 1
fi
if pgrep -f "^$DEST/(bin/armsx2-qt|tools/psxr-vrhost)" > /dev/null 2>&1; then
  echo "PSXR is running. Quit it and run install.sh again." >&2
  exit 1
fi
if [ -z "$SKIP_STEAM" ] && [ -z "$DRY" ]; then
  curl -s --max-time 3 "127.0.0.1:$CEFPORT/json" > /dev/null || {
    echo "Steam's debugging port is not reachable. Make sure Steam is running, or use --skip-steam." >&2
    exit 1
  }
fi
[ -z "$DRY" ] || echo "[dry run] nothing below is done; DEST=$DEST DATA=$DATA"

# ---- the program: each folder swapped whole, each file put in place in one step
act mkdir -p "$DEST"
if [ "$(readlink -f "$HERE")" != "$(readlink -f "$DEST")" ]; then
  for d in bin lib tools ppsspp-assets art licenses; do
    [ -d "$HERE/$d" ] || continue
    if [ -n "$DRY" ]; then
      echo "[dry run] would copy $HERE/$d -> $DEST/$d"
    else
      rm -rf "$DEST/.$d.new" && cp -a "$HERE/$d" "$DEST/.$d.new" && rm -rf "$DEST/$d" && mv "$DEST/.$d.new" "$DEST/$d"
    fi
  done
  for f in psxr.sh install.sh steam-cef.py set-art.py VERSION COPYING; do
    [ -f "$HERE/$f" ] || continue
    if [ -n "$DRY" ]; then echo "[dry run] would copy $HERE/$f -> $DEST/$f"; else cp "$HERE/$f" "$DEST/$f.new" && mv "$DEST/$f.new" "$DEST/$f"; fi
  done
fi
act chmod +x "$DEST/psxr.sh" "$DEST/install.sh" "$DEST/bin/armsx2-qt" "$DEST/tools/psxr-vrhost" "$DEST/tools/psxr-vrhost.sh"
# An older Dev build's folders that this one no longer has (the PS2 core's resources are bin/resources now).
for old in pcsx2-resources; do
  [ -e "$DEST/$old" ] && act rm -rf "$DEST/${old:?}"
done

# ---- the data folder: pcsx2-qt's ARMSX2/ (-datapath); the PS1 and PSP cores find their resources under
# ARMSX2/system/, and psxr-vrhost's PS2 core its BIOS and resources under system/pcsx2/ (links)
act mkdir -p "$DATA/ARMSX2/bios" "$DATA/ARMSX2/system/pcsx2" "$DATA/ARMSX2/saves" "$DATA/logs"
act ln -sfn "$DEST/ppsspp-assets" "$DATA/ARMSX2/system/PPSSPP"
act ln -sfn ../../bios "$DATA/ARMSX2/system/pcsx2/bios"
act ln -sfn "$DEST/bin/resources" "$DATA/ARMSX2/system/pcsx2/resources"
echo "installed PSXR $VERSION in $DEST (data: $DATA)"

# ---- the Steam library entry and its Dev art
APPID=none
if [ -z "$SKIP_STEAM" ]; then
  CEF="python3 -I $DEST/steam-cef.py"
  [ -z "$DRY" ] || CEF="python3 -I $HERE/steam-cef.py"
  FIND="(() => { for (const a of (appStore.allApps || [])) { if (a.display_name === '$NAME' && a.app_type === 1073741824) return a.appid; } return 0; })()"
  if [ -n "$DRY" ]; then
    echo "[dry run] would look for a '$NAME' shortcut: $FIND"
    echo "[dry run] would add or update it to run $DEST/psxr.sh in $DEST, and set the art from $DEST/art"
  else
    EXISTING=$($CEF "$FIND" 2> /dev/null || echo 0)
    if [ -n "$EXISTING" ] && [ "$EXISTING" != "0" ]; then
      APPID=$EXISTING
      echo "Steam already has a '$NAME' shortcut (appid $APPID), updating it"
      $CEF "(() => { SteamClient.Apps.SetShortcutExe($APPID, '\"$DEST/psxr.sh\"'); SteamClient.Apps.SetShortcutStartDir($APPID, '\"$DEST\"'); return 1; })()" > /dev/null
    else
      APPID=$($CEF "(async () => { const id = await SteamClient.Apps.AddShortcut('$NAME', '$DEST/psxr.sh', '$DEST', ''); SteamClient.Apps.SetShortcutName(id, '$NAME'); return id; })()")
      echo "added the '$NAME' shortcut (appid $APPID)"
    fi
    GRID=
    for cfg in "$STEAM"/userdata/*/config; do
      [ -d "$cfg" ] || continue
      case "$cfg" in */userdata/0/config) continue ;; esac
      GRID=$cfg/grid
      [ -f "$cfg/shortcuts.vdf" ] && break
    done
    ARGS=(--appid "$APPID" --art "$DEST/art" --live --icon-dest "$DEST/art/icon.png")
    [ -n "$GRID" ] && ARGS+=(--grid "$GRID")
    python3 -I "$DEST/set-art.py" "${ARGS[@]}" || echo "warning: could not set the library art"
  fi
fi

echo
# An older Dev build's data (psxr-vrhost's system/ and saves/ at the top): left where it is, said once.
for old in system saves; do
  [ -d "$DATA/$old" ] && echo "Older Dev data in $DATA/$old: pcsx2-qt reads $DATA/ARMSX2/$old now (PS2 BIOS: $DATA/ARMSX2/bios). Move what you want to keep."
done
[ -n "$(ls -A "$DATA/ARMSX2/bios" 2> /dev/null)" ] || echo "Next: put the PS2 BIOS in $DATA/ARMSX2/bios and the PS1 BIOS in $DATA/ARMSX2/system."
[ -z "$SKIP_STEAM" ] && echo "Steam library entry \"$NAME\" (appid $APPID) runs $DEST/psxr.sh."
echo "PSXR $VERSION (Dev) is installed."
