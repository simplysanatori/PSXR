#!/bin/bash
# Removes PSXR's Steam library entry and its art, the program folder and the dock icon files. The data folder
# (~/.local/share/PSXR: BIOS files, saves, states, settings, logs) stays unless --purge. Your games, wherever
# they are (~/Games/PSXR-Roms too), are never touched.
#   ./uninstall.sh [--purge]
# Run it from the unpacked tarball (how Frametanium removes it) or from the installed copy. It never asks a
# question, and a second run is harmless.
# Environment: PSXR_APP, PSXR_HOME, PSXR_STEAM_DIR, PSXR_SKIP_STEAM, AF_CEF_PORT, PSXR_VRSERVER_RUNNING as in
# install.sh.
# If Steam is not running the entry stays; run this again with Steam up, or remove it in Steam.
# SteamVR's per-app settings for the entry are left alone. The dock icon files go too:
# ~/.local/share/applications/psxr.desktop, the psxr, armsx2-qt and pcsx2-qt PNGs in
# ~/.local/share/icons/hicolor, and the SteamVR app manifest.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
DEST=${PSXR_APP:-$HOME/Games/PSXR/app}
DATA=${PSXR_HOME:-$HOME/.local/share/PSXR}
STEAM=${PSXR_STEAM_DIR:-$HOME/.local/share/Steam}
export AF_CEF_PORT=${AF_CEF_PORT:-8080}
SKIP_STEAM=${PSXR_SKIP_STEAM:-}
[ "$SKIP_STEAM" != 0 ] || SKIP_STEAM=
NAME="PSXR"
PURGE=0
case "${1:-}" in
  --purge) PURGE=1 ;;
  "") ;;
  -h | --help) sed -n '2,/^set -e/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 0 ;;
  *) echo "usage: $0 [--purge]" >&2; exit 2 ;;
esac
if pgrep -f "^$DEST/(bin/armsx2-qt|tools/psxr-vrhost)" > /dev/null 2>&1; then
  echo "PSXR is running; quit it first" >&2
  exit 1
fi

# Never remove anything from a folder that is not plainly this program's: an empty or system path (a mistyped
# PSXR_APP or PSXR_HOME) stops here before anything is touched.
safe_dir() {
  case "$1" in
    "" | / | /home | /usr | /etc | /var | /opt | "$HOME" | "$HOME/" | "$HOME/.local" | "$HOME/.local/share" | "$HOME/Games") return 1 ;;
  esac
  case "$1" in /*) return 0 ;; *) return 1 ;; esac
}
safe_dir "$DEST" || { echo "refusing to remove '$DEST': set PSXR_APP to the program folder" >&2; exit 1; }
safe_dir "$DATA" || { echo "refusing to remove '$DATA': set PSXR_HOME to the data folder" >&2; exit 1; }

vrserver_running() {
  if [ -n "${PSXR_VRSERVER_RUNNING:-}" ]; then [ "$PSXR_VRSERVER_RUNNING" = 1 ]; else pgrep -x vrserver > /dev/null 2>&1; fi
}
CEFPY=$HERE/steam-cef.py
[ -f "$CEFPY" ] || CEFPY=$DEST/steam-cef.py
cef() { python3 -I "$CEFPY" "$@"; }

# The entry's appid: from Steam, else from the SteamVR manifest the installer wrote (for the art files).
MANIFEST=$DEST/psxr.vrmanifest
ID=
if [ -f "$MANIFEST" ]; then
  ID=$(sed -n 's/.*"app_key": "steam\.app\.\([0-9]*\)".*/\1/p' "$MANIFEST" | head -n 1)
fi
ENTRY_GONE=
if [ -n "$SKIP_STEAM" ]; then
  echo "PSXR_SKIP_STEAM is set: Steam left alone"
elif [ ! -f "$CEFPY" ]; then
  echo "steam-cef.py is not here, so the '$NAME' entry stays; remove it in Steam."
elif curl -s --max-time 3 "127.0.0.1:$AF_CEF_PORT/json" > /dev/null 2>&1; then
  FIND="(() => { for (const a of (appStore.allApps || [])) { if (a.display_name === '$NAME' && a.app_type === 1073741824) return a.appid; } return 0; })()"
  FOUND=$(cef "$FIND" 2> /dev/null || echo 0)
  if [ -n "$FOUND" ] && [ "$FOUND" != 0 ]; then
    cef "(() => { SteamClient.Apps.RemoveShortcut($FOUND); return 1; })()" > /dev/null
    echo "removed the '$NAME' entry (appid $FOUND)"
    ID=$FOUND
  else
    echo "Steam has no '$NAME' entry"
  fi
  ENTRY_GONE=1
else
  echo "Steam is not reachable, so the '$NAME' entry stays. Remove it in Steam, or run this again with Steam up."
fi

# The entry's art files in Steam's grid folder (the entry's own appid only).
case "$ID" in
  '' | *[!0-9]*) ;;
  *) if [ -n "$ENTRY_GONE" ]; then
       for cfg in "$STEAM"/userdata/*/config; do
         for suf in p "" _hero _logo _icon; do
           [ -f "$cfg/grid/$ID$suf.png" ] && rm -f "$cfg/grid/$ID$suf.png" && echo "removed $cfg/grid/$ID$suf.png"
         done
       done
     fi ;;
esac

# The dock icon files: icon theme PNGs, psxr.desktop, SteamVR's app manifest.
if [ -n "$SKIP_STEAM" ]; then
  echo "PSXR_SKIP_STEAM is set: the dock icon files and SteamVR's manifest left alone"
else
  DS=${XDG_DATA_HOME:-$HOME/.local/share}
  for s in 64 128 256 512; do
    for name in psxr armsx2-qt pcsx2-qt; do rm -f "$DS/icons/hicolor/${s}x${s}/apps/$name.png"; done
  done
  rm -f "$DS/applications/psxr.desktop"
  if ! vrserver_running && [ -f "$MANIFEST" ]; then
    python3 -I - "$HOME/.config/openvr/config/appconfig.json" "$MANIFEST" << 'PY' || true
import json, os, sys
p, drop = sys.argv[1:3]
try:
    d = json.load(open(p, encoding="utf-8"))
except (OSError, ValueError):
    sys.exit(0)
before = [x for x in d.get("manifest_paths", []) if isinstance(x, str)] if isinstance(d, dict) else []
paths = [x for x in before if x != drop]
if paths != before:
    d["manifest_paths"] = paths
    json.dump(d, open(p + ".new", "w", encoding="utf-8"), indent=3)
    os.replace(p + ".new", p)
PY
  fi
  echo "removed the dock icon files (SteamVR forgets the manifest at its next start)"
fi

# Remove the program folder last: this script may be running from it.
if [ -d "$DEST" ]; then rm -rf "$DEST"; echo "removed $DEST"; fi
case "$(basename "$(dirname "$DEST")")" in PSXR) rmdir "$(dirname "$DEST")" 2> /dev/null || true ;; esac
if [ "$PURGE" = 1 ]; then
  echo "--purge: removing $DATA (BIOS files, saves, states, settings, logs)"
  rm -rf "$DATA"
else
  echo "kept the data in $DATA; --purge removes it"
fi
