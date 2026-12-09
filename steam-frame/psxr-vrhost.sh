#!/bin/bash
# PSXR test tool on the Steam Frame (no Steam entry runs it): one game in the headset with psxr-vrhost --xr,
# the libretro host the cores are tested with. The app is psxr.sh (pcsx2-qt).
#   tools/psxr-vrhost.sh [CONSOLE GAME [RUN ARGS...]]
#     CONSOLE  ps2, ps1 or psp (picks the core in lib/)
#     GAME     the disc image
#     RUN ARGS more psxr-vrhost run arguments (load_state=FILE, opt=KEY=VALUE, ...)
# Without arguments it reads $PSXR_HOME/vrhost.conf (shell lines CONSOLE=, GAME=, and
# optionally STATE=, UPSCALE= (1x-4x, default 2x), GEOMETRY_3D=1 (Geometry 3D on as the game starts), VR_SET=
# (more --vr-set KEY=VALUE, space separated)). Quitting in the headset ends the run.
# PSXR_HOME: the data folder (default ~/.local/share/PSXR-Dev). It shares the app's ARMSX2/system/ (BIOS files,
# the cores' resources; install.sh links system/pcsx2/bios to the app's BIOS folder) and ARMSX2/saves/; its logs
# go to logs/vrhost-<time>.log.
set -u
APP=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)
DATA=${PSXR_HOME:-$HOME/.local/share/PSXR-Dev}
SYS=$DATA/ARMSX2/system
SAVES=$DATA/ARMSX2/saves
mkdir -p "$DATA/logs" "$SAVES" "$SYS"
CONSOLE=
GAME=
STATE=
UPSCALE=2x
GEOMETRY_3D=
VR_SET=
EXTRA=()
if [ $# -ge 2 ]; then
  CONSOLE=$1 GAME=$2
  shift 2
  EXTRA=("$@")
elif [ -f "$DATA/vrhost.conf" ]; then
  # shellcheck disable=SC1091
  . "$DATA/vrhost.conf"
else
  echo "psxr-vrhost.sh: no game (psxr-vrhost.sh CONSOLE GAME, or $DATA/vrhost.conf with CONSOLE= and GAME=)" >&2
  exit 2
fi
case "$CONSOLE" in
  ps2) CORE=$APP/lib/armsx2_libretro.so ;;
  ps1) CORE=$APP/lib/psxr_ps1_libretro.so ;;
  psp) CORE=$APP/lib/ppsspp_libretro.so ;;
  *) echo "psxr-vrhost.sh: CONSOLE is ps2, ps1 or psp, not '$CONSOLE'" >&2; exit 2 ;;
esac
[ -f "$GAME" ] || { echo "psxr-vrhost.sh: no such game: $GAME" >&2; exit 2; }
ARGS=(--xr --sys "$SYS" --save "$SAVES")
[ -n "$GEOMETRY_3D" ] && ARGS+=(--vr-set "VR/geometry_3d=true")
for kv in $VR_SET; do ARGS+=(--vr-set "$kv"); done
RUN=(--run "core=$CORE" "game=$GAME" seconds=86400 pace=1 idle_us=500 "png=$DATA/logs/last.png")
[ "$CONSOLE" = ps2 ] && RUN+=("opt=armsx2_upscale=$UPSCALE")
[ -n "$STATE" ] && RUN+=("load_state=$STATE")
LOG=$DATA/logs/vrhost-$(date +%Y%m%d-%H%M%S).log
# SteamOS keeps user processes on cores 0-4: all eight for the emulator's threads.
PIN=()
command -v taskset > /dev/null && PIN=(taskset -c 0-7)
echo "psxr-vrhost.sh: $CONSOLE $GAME -> $LOG"
exec env LD_LIBRARY_PATH="$APP/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" "${PIN[@]}" \
  "$APP/tools/psxr-vrhost" "${ARGS[@]}" "${RUN[@]}" "${EXTRA[@]}" > "$LOG" 2>&1
