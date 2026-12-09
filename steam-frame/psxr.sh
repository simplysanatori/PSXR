#!/bin/bash
# PSXR (Dev) launch wrapper on the Steam Frame: runs one game in the headset with psxr-vrhost --xr.
#   psxr.sh [CONSOLE GAME [RUN ARGS...]]
#     CONSOLE  ps2, ps1 or psp (picks the core in lib/)
#     GAME     the disc image
#     RUN ARGS more psxr-vrhost run arguments (load_state=FILE, opt=KEY=VALUE, ...)
# Without arguments it reads $PSXR_HOME/launch.conf (the Steam entry's launch: shell lines CONSOLE=, GAME=, and
# optionally STATE=, UPSCALE= (1x-4x, default 2x), GEOMETRY_3D=1 (Geometry 3D on as the game starts), VR_SET=
# (more --vr-set KEY=VALUE, space separated)). Quitting in the headset ends the run.
# PSXR_HOME: the data folder (default ~/.local/share/PSXR-Dev): system/ (BIOS files, the cores' resources), saves/,
# logs/run-<time>.log.
set -u
APP=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)
DATA=${PSXR_HOME:-$HOME/.local/share/PSXR-Dev}
mkdir -p "$DATA/logs" "$DATA/saves" "$DATA/system"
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
elif [ -f "$DATA/launch.conf" ]; then
  # shellcheck disable=SC1091
  . "$DATA/launch.conf"
else
  echo "psxr.sh: no game (psxr.sh CONSOLE GAME, or $DATA/launch.conf with CONSOLE= and GAME=)" >&2
  exit 2
fi
case "$CONSOLE" in
  ps2) CORE=$APP/lib/armsx2_libretro.so ;;
  ps1) CORE=$APP/lib/psxr_ps1_libretro.so ;;
  psp) CORE=$APP/lib/ppsspp_libretro.so ;;
  *) echo "psxr.sh: CONSOLE is ps2, ps1 or psp, not '$CONSOLE'" >&2; exit 2 ;;
esac
[ -f "$GAME" ] || { echo "psxr.sh: no such game: $GAME" >&2; exit 2; }
ARGS=(--xr --sys "$DATA/system" --save "$DATA/saves")
[ -n "$GEOMETRY_3D" ] && ARGS+=(--vr-set "VR/geometry_3d=true")
for kv in $VR_SET; do ARGS+=(--vr-set "$kv"); done
RUN=(--run "core=$CORE" "game=$GAME" seconds=86400 pace=1 idle_us=500 "png=$DATA/logs/last.png")
[ "$CONSOLE" = ps2 ] && RUN+=("opt=armsx2_upscale=$UPSCALE")
[ -n "$STATE" ] && RUN+=("load_state=$STATE")
LOG=$DATA/logs/run-$(date +%Y%m%d-%H%M%S).log
# SteamOS keeps user processes on cores 0-4: all eight for the emulator's threads.
PIN=()
command -v taskset > /dev/null && PIN=(taskset -c 0-7)
echo "psxr.sh: $CONSOLE $GAME -> $LOG"
exec env LD_LIBRARY_PATH="$APP/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" "${PIN[@]}" \
  "$APP/bin/psxr-vrhost" "${ARGS[@]}" "${RUN[@]}" "${EXTRA[@]}" > "$LOG" 2>&1
