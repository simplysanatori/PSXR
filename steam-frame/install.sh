#!/bin/bash
# Installs PSXR on the Steam Frame from the unpacked tarball this script is in (the tarball carries it at its
# top level, which is how Frametanium runs it): the program (pcsx2-qt with the VR host, the PS1 and PSP cores)
# to ~/Games/PSXR/app, the data folder at ~/.local/share/PSXR, and a "PSXR" entry in the Steam library that
# runs psxr.sh, with the art, the dock icon and SteamVR's per-app settings (120 Hz, 2160 resolution, no
# throttling, no motion smoothing). Safe to run again: it updates the same entry and leaves settings, BIOS
# files, saves, states and launch.conf alone. It never starts a game and never asks a question. When Steam
# cannot be reached it installs the files, says that the Steam entry was skipped and exits 0; run it again with
# Steam up. tools/ holds psxr-vrhost, a test tool with no entry.
#   ./install.sh [--dry-run] [--skip-steam]
#     --dry-run     prints what it would copy and every Steam / SteamVR call, changes nothing
#     --skip-steam  only the files (Steam and SteamVR left alone)
# The first run moves an older ~/.local/share/PSXR-Dev to ~/.local/share/PSXR when PSXR does not exist yet
# (BIOS, saves, states and settings come with it; PSXR-Dev in launch.conf and the ini files becomes PSXR).
# Before the first game: put your PS2 BIOS in ~/.local/share/PSXR/ARMSX2/bios and the PS1 BIOS in
# ARMSX2/system/. The game list's folders: Settings > Game List, or GAMES_DIR= in launch.conf before the first
# start (psxr.sh has the rest).
#
# For a trial install these environment variables redirect it:
#   PSXR_APP=DIR                where the program goes (default ~/Games/PSXR/app)
#   PSXR_HOME=DIR               the data folder (default ~/.local/share/PSXR)
#   PSXR_STEAM_DIR=DIR          Steam's folder, for the art files (default ~/.local/share/Steam)
#   PSXR_SKIP_STEAM=1           leave Steam's library and SteamVR's settings alone
#   PSXR_DRY_RUN=1              the same as --dry-run
#   AF_CEF_PORT=N               Steam's debugging port (default 8080), for a stand-in Steam
#   PSXR_VRCMD=FILE             SteamVR's vrcmd (default /opt/steamvr/bin/linuxarm64/vrcmd), for a stand-in
#   PSXR_VRSERVER_RUNNING=0|1   say whether SteamVR is running instead of looking for vrserver
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
DEST=${PSXR_APP:-$HOME/Games/PSXR/app}
DATA=${PSXR_HOME:-$HOME/.local/share/PSXR}
OLD_DATA=$HOME/.local/share/PSXR-Dev
STEAM=${PSXR_STEAM_DIR:-$HOME/.local/share/Steam}
export AF_CEF_PORT=${AF_CEF_PORT:-8080}
VRCMD=${PSXR_VRCMD:-/opt/steamvr/bin/linuxarm64/vrcmd}
NAME="PSXR"
DRY=${PSXR_DRY_RUN:-}
SKIP_STEAM=${PSXR_SKIP_STEAM:-}
while [ $# -gt 0 ]; do
  case "$1" in
    --dry-run) DRY=1; shift ;;
    --skip-steam) SKIP_STEAM=1; shift ;;
    -h | --help) sed -n '2,/^set -e/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 0 ;;
    *) echo "usage: $0 [--dry-run] [--skip-steam]" >&2; exit 2 ;;
  esac
done
[ "$DRY" != 0 ] || DRY=
[ "$SKIP_STEAM" != 0 ] || SKIP_STEAM=
act() { if [ -n "$DRY" ]; then echo "[dry run] would run: $*"; else "$@"; fi; }
put() { if [ -n "$DRY" ]; then echo "[dry run] would copy $1 -> $2"; else cp "$1" "$2.new" && mv "$2.new" "$2"; fi; }
# write_text DST: the text on stdin goes to DST in one step, untouched when it is the same already.
write_text() {
  local tmp
  tmp=$(mktemp)
  cat > "$tmp"
  if [ -f "$1" ] && cmp -s "$tmp" "$1"; then rm -f "$tmp"; return 0; fi
  if [ -n "$DRY" ]; then
    echo "[dry run] would write $1"
  else
    mkdir -p "$(dirname "$1")" && cp "$tmp" "$1.new" && mv "$1.new" "$1"
  fi
  rm -f "$tmp"
}
vrserver_running() {
  if [ -n "${PSXR_VRSERVER_RUNNING:-}" ]; then [ "$PSXR_VRSERVER_RUNNING" = 1 ]; else pgrep -x vrserver > /dev/null 2>&1; fi
}

[ -x "$HERE/bin/armsx2-qt" ] && [ -f "$HERE/psxr.sh" ] || { echo "$HERE is not an unpacked PSXR tarball" >&2; exit 1; }
VERSION=$(head -n 1 "$HERE/VERSION" 2> /dev/null || echo unknown)
if pgrep -f "AppId=" > /dev/null 2>&1; then
  echo "A game is running from Steam. Quit it and run install.sh again." >&2
  exit 1
fi
if pgrep -f "^$DEST/(bin/armsx2-qt|tools/psxr-vrhost)" > /dev/null 2>&1; then
  echo "PSXR is running. Quit it and run install.sh again." >&2
  exit 1
fi
[ -z "$DRY" ] || echo "[dry run] nothing below is done; HOME=$HOME DEST=$DEST DATA=$DATA"

# ---- the data folder of the Dev builds: moved whole to PSXR the first time (never copied), when PSXR is not there.
# Same file system only, so the move is a rename and cannot stop half way.
MIGRATE_NOTE=
if [ -d "$OLD_DATA" ] && [ ! -L "$OLD_DATA" ] && [ "$OLD_DATA" != "$DATA" ]; then
  if [ -e "$DATA" ]; then
    MIGRATE_NOTE="Both $OLD_DATA and $DATA exist. I left both alone; move what you want from the old one yourself."
  elif [ -n "$DRY" ]; then
    echo "[dry run] would move $OLD_DATA -> $DATA, then change PSXR-Dev to PSXR in launch.conf and ARMSX2/inis/*.ini"
  else
    mkdir -p "$(dirname "$DATA")"
    if [ "$(stat -c %d "$OLD_DATA")" != "$(stat -c %d "$(dirname "$DATA")")" ]; then
      MIGRATE_NOTE="$OLD_DATA is on another file system than $DATA, so I did not move it. Move it to $DATA yourself and run install.sh again."
    else
      mv -T "$OLD_DATA" "$DATA"
      echo "moved $OLD_DATA to $DATA (BIOS, saves, states and settings are in it)"
      for f in "$DATA/launch.conf" "$DATA"/ARMSX2/inis/*.ini; do
        [ -f "$f" ] || continue
        if grep -q 'PSXR-Dev' "$f"; then
          sed -i 's#PSXR-Dev\([/"'"'"'[:space:]]\|$\)#PSXR\1#g' "$f"
          echo "changed PSXR-Dev to PSXR in $f"
        fi
      done
    fi
  fi
fi

# ---- the program: each folder swapped whole, each file put in place in one step
ARTFILES="portrait.png wide.png hero.png logo.png icon.png icon-64.png icon-128.png icon-256.png"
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
  for f in psxr.sh install.sh uninstall.sh steam-cef.py set-art.py VERSION COPYING; do
    [ -f "$HERE/$f" ] || continue
    put "$HERE/$f" "$DEST/$f"
  done
fi
for f in $ARTFILES; do
  [ -f "$HERE/art/$f" ] || echo "warning: art/$f is not in the release"
done
act chmod +x "$DEST/psxr.sh" "$DEST/install.sh" "$DEST/uninstall.sh" "$DEST/bin/armsx2-qt" "$DEST/tools/psxr-vrhost" "$DEST/tools/psxr-vrhost.sh"
# An older build's folders that this one no longer has (the PS2 core's resources are bin/resources now).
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

# ---- the Steam Frame controllers drawn in VR: converted from SteamVR's own models on this Frame (Valve's, so
# never shipped) into $DATA/ARMSX2/frame-models. Without SteamVR psxr.sh tries again in the background later.
MODELS=$DATA/ARMSX2/frame-models
if [ -f "$MODELS/frame_controller_left.model" ] && [ -f "$MODELS/frame_controller_right.model" ]; then
  echo "controller models: already in $MODELS"
elif [ -d /opt/steamvr/drivers/frame_controller/resources/rendermodels ]; then
  act env LD_LIBRARY_PATH="$DEST/lib" timeout 300 "$DEST/bin/armsx2-qt" --frame-controller-models "$MODELS" ||
    echo "warning: the controller models could not be made (the beams still show)"
else
  echo "note: SteamVR's Frame controller models are not here; the controllers are not drawn in VR"
fi

# ---- the Steam library entry, its art, the dock icon and SteamVR's per-app settings
APPID=none
STEAM_NOTE=
# Where the art is read from: the installed copy (a dry run has not made it yet: the release's).
ART_SRC=$DEST/art
[ -z "$DRY" ] || ART_SRC=$HERE/art

dock_install() { # APPID: the icon theme PNGs, the desktop file, SteamVR's app manifest
  local id=$1 s name n gameid
  gameid=$(printf '%u' $(((id << 32) | 0x02000000)))
  for s in 64 128 256 512; do
    n=icon-$s.png
    [ "$s" = 512 ] && n=icon.png
    [ -f "$ART_SRC/$n" ] || { echo "dock icon: art/$n is missing, skipped"; continue; }
    # psxr, and the names the window may carry: the program's and pcsx2-qt's
    for name in psxr armsx2-qt pcsx2-qt; do
      write_text "${XDG_DATA_HOME:-$HOME/.local/share}/icons/hicolor/${s}x${s}/apps/$name.png" < "$ART_SRC/$n"
    done
  done
  write_text "${XDG_DATA_HOME:-$HOME/.local/share}/applications/psxr.desktop" << DESKTOP
[Desktop Entry]
Name=$NAME
Comment=PlayStation emulator in VR, native on the Steam Frame, through its Steam entry
Exec=steam steam://rungameid/$gameid
Icon=psxr
StartupWMClass=pcsx2-qt
Terminal=false
Type=Application
Categories=Game;Emulator;
NoDisplay=true
DESKTOP
  python3 -I - "$DEST" "$id" "$NAME" "$ART_SRC" << 'PY' | write_text "$DEST/psxr.vrmanifest"
import json, os, sys
dest, appid, name, art_src = sys.argv[1:5]
app = {"app_key": "steam.app." + appid, "launch_type": "binary",
       "binary_path_linux": dest + "/psxr.sh", "binary_path_linux_arm": dest + "/psxr.sh",
       "working_directory": dest, "image_path": dest + "/art/icon.png", "is_internal": True,
       "strings": {"en_us": {"name": name}}}
if os.path.exists(art_src + "/portrait.png"):
    app["image_path_capsule"] = dest + "/art/portrait.png"
print(json.dumps({"source": "builtin", "applications": [app]}, indent=2))
PY
  local man=$DEST/psxr.vrmanifest
  if [ -x "$VRCMD" ] && vrserver_running; then
    if [ -n "$DRY" ]; then
      echo "[dry run] would run: $VRCMD --appmanifest $man"
    elif env -u LD_LIBRARY_PATH timeout 20 "$VRCMD" --appmanifest "$man" > /dev/null 2>&1; then
      echo "SteamVR app manifest registered with the running SteamVR"
    else
      echo "SteamVR app manifest written; vrcmd could not register it, so it loads at the next SteamVR start"
      appconfig_edit "$man" ""
    fi
  else
    appconfig_edit "$man" ""
    echo "SteamVR app manifest written; SteamVR is not running, so it reads it at the next start"
  fi
}
# appconfig_edit ADD DROP: manifest_paths in SteamVR's appconfig.json (used when SteamVR is not running).
appconfig_edit() {
  python3 -I - "$HOME/.config/openvr/config/appconfig.json" "$1" "$2" "$DRY" << 'PY'
import json, os, sys
p, add, drop, dry = sys.argv[1:5]
try:
    d = json.load(open(p, encoding="utf-8"))
    if not isinstance(d, dict): d = {}
except (OSError, ValueError):
    d = {}
before = [x for x in d.get("manifest_paths", []) if isinstance(x, str)]
paths = [x for x in before if not drop or x != drop]
if add and add not in paths: paths.append(add)
if paths == before: sys.exit(0)
if dry:
    print("[dry run] would set manifest_paths in " + p); sys.exit(0)
d["manifest_paths"] = paths
os.makedirs(os.path.dirname(p), exist_ok=True)
json.dump(d, open(p + ".new", "w", encoding="utf-8"), indent=3)
os.replace(p + ".new", p)
PY
}

# SteamVR's per-app values for the entry, set by this installer only (psxr.sh does not touch them).
VR_KEYS="preferredRefreshRate=120 resolutionOverride=2160 framesToThrottle=0 additionalFramesToPredict=0 motionSmoothingOverride=2"
manual_vrsettings() { # APPID
  echo "  Set them by hand in SteamVR Settings > Video > per-application (PSXR): 120 Hz, resolution 2160;"
  echo "  or, with SteamVR closed, add to ~/.config/openvr/config/steamvr.vrsettings:"
  echo "    \"steam.app.$1\" : { \"preferredRefreshRate\" : 120, \"resolutionOverride\" : 2160, \"framesToThrottle\" : 0, \"additionalFramesToPredict\" : 0, \"motionSmoothingOverride\" : 2 }"
  echo "  or, with SteamVR running:"
  for kv in $VR_KEYS; do echo "    $VRCMD --set-settings-int steam.app.$1.${kv%=*} ${kv#*=}"; done
}
steamvr_app_settings() { # APPID
  local id=$1 kv ok=1
  if [ -n "$DRY" ]; then
    for kv in $VR_KEYS; do echo "[dry run] would run: $VRCMD --set-settings-int steam.app.$id.${kv%=*} ${kv#*=}"; done
    return 0
  fi
  if [ -x "$VRCMD" ] && vrserver_running; then
    for kv in $VR_KEYS; do
      env -u LD_LIBRARY_PATH timeout 20 "$VRCMD" --set-settings-int "steam.app.$id.${kv%=*}" "${kv#*=}" > /dev/null 2>&1 || ok=0
    done
    if [ "$ok" = 1 ]; then
      echo "SteamVR per-app settings: 120 Hz, resolution 2160, no throttling, motion smoothing off"
    else
      echo "warning: vrcmd could not set all of SteamVR's per-app settings for PSXR."
      manual_vrsettings "$id"
    fi
  elif ! vrserver_running; then
    # SteamVR is closed: its settings file can be edited (it rewrites the file itself while it runs).
    python3 -I - "$HOME/.config/openvr/config/steamvr.vrsettings" "steam.app.$id" $VR_KEYS << 'PY' || { echo "SteamVR per-app settings: not set (SteamVR is not running and has no settings file yet)."; manual_vrsettings "$id"; }
import json, os, shutil, sys
p, sec = sys.argv[1], sys.argv[2]
want = dict((kv.split("=")[0], int(kv.split("=")[1])) for kv in sys.argv[3:])
if not os.path.isfile(p):
    sys.exit(1)
d = json.load(open(p, encoding="utf-8"))
s = d.get(sec) if isinstance(d.get(sec), dict) else {}
change = {k: v for k, v in want.items() if s.get(k) != v}
if not change:
    print("SteamVR per-app settings: already 120 Hz, resolution 2160, no throttling, motion smoothing off")
    sys.exit(0)
shutil.copy2(p, p + ".psxr-bak")
s.update(change); d[sec] = s
json.dump(d, open(p + ".new", "w", encoding="utf-8"), indent=3)
os.replace(p + ".new", p)
print("SteamVR per-app settings written to steamvr.vrsettings: 120 Hz, resolution 2160, no throttling, motion smoothing off")
PY
  else
    echo "SteamVR per-app settings: vrcmd is not there ($VRCMD)."
    manual_vrsettings "$id"
  fi
}

if [ -n "$SKIP_STEAM" ]; then
  STEAM_NOTE="PSXR_SKIP_STEAM is set: Steam and SteamVR were left alone."
elif [ -z "$DRY" ] && ! curl -s --max-time 3 "127.0.0.1:$AF_CEF_PORT/json" > /dev/null 2>&1; then
  echo "note: Steam's debugging port is not reachable, so the Steam entry was skipped; run install.sh again with Steam up"
  STEAM_NOTE="Steam was not reachable, so the library entry, its art, the dock icon and SteamVR's settings were skipped. Run install.sh again with Steam up."
else
  CEF="python3 -I $DEST/steam-cef.py"
  [ -z "$DRY" ] || CEF="python3 -I $HERE/steam-cef.py"
  FIND="(() => { for (const a of (appStore.allApps || [])) { if (a.display_name === '$NAME' && a.app_type === 1073741824) return a.appid; } return 0; })()"
  if [ -n "$DRY" ]; then
    echo "[dry run] Steam is not contacted; its debugging port (127.0.0.1:$AF_CEF_PORT) is assumed reachable"
    echo "[dry run] would look for a '$NAME' shortcut: $FIND"
    echo "[dry run] would add or update it to run $DEST/psxr.sh in $DEST, and set the art from $DEST/art"
    APPID=2147483648
    echo "[dry run] the entry's appid is whatever Steam assigns when it adds it (the placeholder $APPID below)"
  else
    EXISTING=$($CEF "$FIND" 2> /dev/null || echo 0)
    if [ -n "$EXISTING" ] && [ "$EXISTING" != "0" ]; then
      APPID=$EXISTING
      echo "Steam already has a '$NAME' entry (appid $APPID), updating it"
      $CEF "(() => { SteamClient.Apps.SetShortcutExe($APPID, '\"$DEST/psxr.sh\"'); SteamClient.Apps.SetShortcutStartDir($APPID, '\"$DEST\"'); return 1; })()" > /dev/null
    else
      APPID=$($CEF "(async () => { const id = await SteamClient.Apps.AddShortcut('$NAME', '$DEST/psxr.sh', '$DEST', ''); SteamClient.Apps.SetShortcutName(id, '$NAME'); return id; })()" 2> /dev/null || echo 0)
      echo "added the '$NAME' entry (appid $APPID)"
    fi
    case "$APPID" in '' | 0 | *[!0-9]*)
      echo "note: Steam did not return an appid for the entry, so its art, the dock icon and SteamVR's settings were skipped; run install.sh again with Steam up"
      APPID=none
      STEAM_NOTE="Steam did not return an appid for the entry, so the art, the dock icon and SteamVR's settings were skipped. Run install.sh again with Steam up."
      ;;
    esac
  fi
  if [ "$APPID" != none ]; then
    if [ -n "$DRY" ]; then
      echo "[dry run] would set the art from $DEST/art and the icon $DEST/art/icon.png (set-art.py)"
    elif [ -f "$DEST/art/portrait.png" ]; then
      GRID=
      for cfg in "$STEAM"/userdata/*/config; do
        [ -d "$cfg" ] || continue
        case "$cfg" in */userdata/0/config) continue ;; esac
        GRID=$cfg/grid
        [ -f "$cfg/shortcuts.vdf" ] && break
      done
      # set-art.py reads the portrait as p.png
      ARTTMP=$(mktemp -d)
      cp "$DEST"/art/*.png "$ARTTMP/" && cp "$DEST/art/portrait.png" "$ARTTMP/p.png"
      ARGS=(--appid "$APPID" --art "$ARTTMP" --live --icon-dest "$DEST/art/icon.png")
      [ -n "$GRID" ] && ARGS+=(--grid "$GRID")
      python3 -I "$DEST/set-art.py" "${ARGS[@]}" || echo "note: could not set the library art; run install.sh again with Steam up"
      rm -rf "$ARTTMP"
    else
      echo "warning: no art in the release ($DEST/art/portrait.png), the library entry has no artwork"
    fi
    dock_install "$APPID"
    steamvr_app_settings "$APPID"
    STEAM_NOTE="Steam library entry \"$NAME\" (appid $APPID) runs $DEST/psxr.sh.
Its artwork and icon are set. SteamVR's dock reads the icon when Steam starts: if it still shows
a question mark, restart Steam once."
  fi
fi

if [ -n "$DRY" ]; then
  echo
  echo "[dry run] done: nothing was changed."
  exit 0
fi
echo
[ -z "$MIGRATE_NOTE" ] || echo "$MIGRATE_NOTE"
# An older build's data (psxr-vrhost's system/ and saves/ at the top): left where it is, said once.
for old in system saves; do
  [ -d "$DATA/$old" ] && echo "Older data in $DATA/$old: pcsx2-qt reads $DATA/ARMSX2/$old now (PS2 BIOS: $DATA/ARMSX2/bios). Move what you want to keep."
done
[ -n "$(ls -A "$DATA/ARMSX2/bios" 2> /dev/null)" ] || echo "Next: put the PS2 BIOS in $DATA/ARMSX2/bios and the PS1 BIOS in $DATA/ARMSX2/system."
cat << MSG
PSXR $VERSION is installed in $DEST.
BIOS files, saves, states and settings are in $DATA.
$STEAM_NOTE
MSG
