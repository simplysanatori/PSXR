#!/bin/bash
# PSXR on the Steam Frame, the Steam entry's program: pcsx2-qt (bin/armsx2-qt) full screen, in VR. With no
# OpenXR runtime or headset it says so and stays Flat for that run (its window on the headset's screen).
#   psxr.sh [GAME [ARMSX2 ARGS...]]
#     GAME         a game to start straight away: PS2 boots PCSX2's VM, PS1 (.cue .m3u .chd ...) and PSP (.iso .cso
#                  .chd ...) go to their cores, the console told as the Games tab tells it
#     ARMSX2 ARGS  more of pcsx2-qt's own arguments, before the game (-statefile FILE: a PCSX2 .p2s for PS2, the
#                  core's own state for PS1/PSP; -bigpicture, ...)
# Without arguments it reads $PSXR_HOME/launch.conf if there is one (shell lines: GAME=, STATE= a state for it as
# above, CONSOLE=ps1/ps2/psp (optional; with ps2 a STATE that is not a .p2s is left out), BIGPICTURE=1 for
# pcsx2-qt's controller UI instead of its window, GAMES_DIR= a folder for the game list, read on the first start
# only). Without a game: the VR menu's Games tab in the headset (Flat: pcsx2-qt's game list).
# First start (no ARMSX2/inis/PCSX2.ini yet): pcsx2-qt writes its default settings (-testconfig), without its setup
# wizard, which would wait in the window behind the headset's view. The PS2 BIOS goes in ARMSX2/bios.
# PSXR_HOME: the data folder (default ~/.local/share/PSXR). pcsx2-qt keeps everything in ARMSX2/ there
# (-datapath): bios/, inis/, memcards/, sstates/, system/ (the PS1 and PSP cores' BIOS and resources), saves/
# (theirs, shaders/ for Custom Shader, lsfg/ for Frame Generation). This wrapper's log: logs/launch.log.
set -u
APP=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)
DATA=${PSXR_HOME:-$HOME/.local/share/PSXR}
mkdir -p "$DATA/logs" "$DATA/ARMSX2" || exit 1
GAME=
STATE=
BIGPICTURE=
GAMES_DIR=
CONSOLE=
EXTRA=()
if [ $# -ge 1 ]; then
  GAME=$1
  shift
  EXTRA=("$@")
elif [ -f "$DATA/launch.conf" ]; then
  # shellcheck disable=SC1091
  . "$DATA/launch.conf"
fi
[ -f "$DATA/logs/launch.log" ] && mv -f "$DATA/logs/launch.log" "$DATA/logs/launch.log.prev"
exec > "$DATA/logs/launch.log" 2>&1
echo "== $(date -Is) PSXR $(head -n 1 "$APP/VERSION" 2> /dev/null) (SteamAppId=${SteamAppId:-none})"
if [ "$CONSOLE" = ps2 ]; then
  case "$STATE" in
    "" | *.p2s) ;;
    *) echo "psxr.sh: STATE is not a PCSX2 state (.p2s), left out: $STATE"; STATE= ;;
  esac
fi
[ -z "$GAME" ] || [ -f "$GAME" ] || { echo "psxr.sh: no such game: $GAME"; exit 2; }

# Steam's environment for games, not for a native app: its runtime's libraries, Qt paths and Mesa overrides.
unset LD_LIBRARY_PATH QT_PLUGIN_PATH QML_IMPORT_PATH QML2_IMPORT_PATH QT_QPA_PLATFORMTHEME
unset MESA_GL_VERSION_OVERRIDE MESA_GLSL_VERSION_OVERRIDE
# The OpenXR runtime: SteamVR's, when the default lookup would find none.
if [ -z "${XR_RUNTIME_JSON:-}" ] && [ ! -e "$HOME/.config/openxr/1/active_runtime.json" ] &&
   [ -e /opt/steamvr/steamxr_linuxarm64.json ]; then
  export XR_RUNTIME_JSON=/opt/steamvr/steamxr_linuxarm64.json
fi
echo "XR_RUNTIME_JSON=${XR_RUNTIME_JSON:-default lookup}"

INI=$DATA/ARMSX2/inis/PCSX2.ini
if [ ! -f "$INI" ]; then
  echo "first start: default settings"
  timeout 120 env LD_LIBRARY_PATH="$APP/lib" QT_QPA_PLATFORM=offscreen "$APP/bin/armsx2-qt" -datapath "$DATA" -testconfig
  sed -i 's/^SetupWizardIncomplete = true$/SetupWizardIncomplete = false/' "$INI"
  if [ -n "$GAMES_DIR" ] && [ -d "$GAMES_DIR" ]; then
    printf '\n[GameList]\nRecursivePaths = %s\n' "$GAMES_DIR" >> "$INI"
  fi
  grep -q '^SetupWizardIncomplete = false$' "$INI" || echo "first start: the settings were not written"
fi

# The Steam Frame controllers drawn in VR: made from SteamVR's own models once (install.sh does it too), in the
# background so this start does not wait; the next start draws them. 5 minutes at most.
MODELS=$DATA/ARMSX2/frame-models
if [ ! -f "$MODELS/frame_controller_right.model" ] && [ -x "$APP/bin/armsx2-qt" ] &&
   [ -d /opt/steamvr/drivers/frame_controller/resources/rendermodels ]; then
  echo "controller models: making them in the background"
  LD_LIBRARY_PATH="$APP/lib" timeout 300 nice -n 19 "$APP/bin/armsx2-qt" --frame-controller-models "$MODELS" \
    > "$DATA/logs/frame-models.log" 2>&1 &
fi

ARGS=(-datapath "$DATA" -fullscreen)
[ "$BIGPICTURE" = 1 ] && ARGS+=(-bigpicture)
[ -n "$STATE" ] && ARGS+=(-statefile "$STATE")
ARGS+=("${EXTRA[@]}")
[ -n "$GAME" ] && ARGS+=(-- "$GAME")
# SteamOS keeps user processes on cores 0-4: all eight for the emulator's threads.
PIN=()
command -v taskset > /dev/null && PIN=(taskset -c 0-7)
echo "psxr.sh: armsx2-qt ${ARGS[*]}"
exec env LD_LIBRARY_PATH="$APP/lib" "${PIN[@]}" "$APP/bin/armsx2-qt" "${ARGS[@]}"
