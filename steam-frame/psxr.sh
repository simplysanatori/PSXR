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
# only, DIRECT_DRAWING=0 below). Without a game: the VR menu's Games tab in the headset (Flat: pcsx2-qt's game list).
# First start (no ARMSX2/inis/PCSX2.ini yet): pcsx2-qt writes its default settings (-testconfig), without its setup
# wizard, which would wait in the window behind the headset's view. The PS1 and PS2 BIOS go in ARMSX2/bios.
# PSXR_HOME: the data folder (default ~/.local/share/PSXR). pcsx2-qt keeps everything in ARMSX2/ there
# (-datapath): bios/, inis/, memcards/, sstates/, system/ (the PS1 and PSP cores' resources; a PS1 BIOS works
# there too), saves/ (theirs, shaders/ for Custom Shader, lsfg/ for Frame Generation). This wrapper's log: logs/launch.log.
# Memory: pcsx2-qt runs in a user scope with a memory limit (PSXR_MEMORY_*, below); this wrapper waits for it and
# passes on its exit status.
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

# Direct drawing (src/vr/direct_drawing.h): the driver watches this file, and the emulator writes "sysmem" in it
# while a game runs that it helps (Dragon Quest VIII). Emptied here: the driver reads it when it starts too.
# DIRECT_DRAWING=0 in launch.conf leaves it to the driver; so does a TU_DEBUG or TU_DEBUG_FILE already set.
if [ "${DIRECT_DRAWING:-1}" = 0 ]; then
  echo "direct drawing: off (DIRECT_DRAWING=0)"
elif [ -n "${TU_DEBUG:-}${TU_DEBUG_FILE:-}" ]; then
  echo "direct drawing: TU_DEBUG or TU_DEBUG_FILE is set already, left alone"
elif : > "$DATA/driver-options"; then
  export TU_DEBUG_FILE=$DATA/driver-options
fi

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

# The Steam Frame controllers drawn in VR: the program makes its models from SteamVR's own the first time it
# draws them ($DATA/ARMSX2/frame-models).

ARGS=(-datapath "$DATA" -fullscreen)
[ "$BIGPICTURE" = 1 ] && ARGS+=(-bigpicture)
[ -n "$STATE" ] && ARGS+=(-statefile "$STATE")
ARGS+=("${EXTRA[@]}")
[ -n "$GAME" ] && ARGS+=(-- "$GAME")
# SteamOS keeps user processes on cores 0-4: all eight for the emulator's threads.
PIN=()
command -v taskset > /dev/null && PIN=(taskset -c 0-7)

# PSXR next-memory: Azahar VR's memguard (azaharframe.sh), with PSXR's names. The emulator runs in a
# user systemd scope with a memory limit, so one that runs away (a texture pack far too large) is
# killed by the kernel instead of pushing the whole headset into swap until it freezes and reboots
# (seen twice with Azahar, no OOM kill: the Frame's memory is shared with SteamVR, passthrough and the
# GPU). MemoryMax is the smaller of PSXR_MEMORY_MAX_PCT % of RAM (default 65, 30 to 90) and what is
# free now (MemAvailable) less PSXR_MEMORY_RESERVE_MB for SteamVR and the compositor (default 2048),
# but never under PSXR_MEMORY_FLOOR_MB (default 4096). MemoryHigh (reclaim and slow down first) is
# 1/12 under it, and at most PSXR_MEMORY_SWAP_MB of swap (default 2048). GPU memory counts too: msm's
# buffers are shmem, charged to the scope. systemd-run --scope executes the emulator itself: the same
# process, environment, folder and parent (this wrapper, which Steam's reaper tracks), only its cgroup
# changes. When systemd-run is missing or the user manager says no, the emulator runs as before.
# PSXR_MEMORY_SCOPE=0: no scope; PSXR_MEMORY_MAX_MB: this limit instead (no floor). The emulator reads
# the limit for its memory warnings (pcsx2-qt/PSXR/frame_memwarn.cpp) and its texture preload
# (src/vr/mods/preload_budget.h). When the kernel kills the emulator for memory, the scope's result
# says oom-kill; the file out-of-memory in the data folder then holds the limit. Tests:
# PSXR_MEMINFO reads another meminfo file, PSXR_SYSTEMD_RUN another systemd-run
# (steam-frame/test/launch-memory-test.sh).
SCOPE=()
SYSTEMD_RUN=${PSXR_SYSTEMD_RUN:-systemd-run}
MEMINFO=${PSXR_MEMINFO:-/proc/meminfo}
MEM_KB=$(awk '/^MemTotal:/ {print $2}' "$MEMINFO" 2> /dev/null)
AVAIL_KB=$(awk '/^MemAvailable:/ {print $2}' "$MEMINFO" 2> /dev/null)
num() { case "$1" in '' | *[!0-9]*) echo "$2" ;; *) echo "$1" ;; esac; }
PCT=$(num "${PSXR_MEMORY_MAX_PCT:-}" 65)
[ "$PCT" -lt 30 ] && PCT=30
[ "$PCT" -gt 90 ] && PCT=90
RESERVE_MB=$(num "${PSXR_MEMORY_RESERVE_MB:-}" 2048)
FLOOR_MB=$(num "${PSXR_MEMORY_FLOOR_MB:-}" 4096)
SWAP_MB=$(num "${PSXR_MEMORY_SWAP_MB:-}" 2048)
if [ "${PSXR_MEMORY_SCOPE:-1}" = 0 ]; then
  echo "memory: no scope (PSXR_MEMORY_SCOPE=0), no memory limit"
elif ! command -v "$SYSTEMD_RUN" > /dev/null 2>&1; then
  echo "memory: $SYSTEMD_RUN not found, running without a memory limit"
elif [ -z "$MEM_KB" ]; then
  echo "memory: no MemTotal in /proc/meminfo, running without a memory limit"
else
  MAX_MB=$((MEM_KB * PCT / 100 / 1024))
  WHY="${PCT} % of $((MEM_KB / 1024)) MiB"
  if [ -n "$AVAIL_KB" ]; then
    FREE_MB=$((AVAIL_KB / 1024 - RESERVE_MB))
    if [ "$FREE_MB" -lt "$MAX_MB" ]; then
      MAX_MB=$FREE_MB
      WHY="$((AVAIL_KB / 1024)) MiB free less $RESERVE_MB MiB for SteamVR"
    fi
  fi
  if [ -n "$(num "${PSXR_MEMORY_MAX_MB:-}" "")" ]; then
    MAX_MB=$PSXR_MEMORY_MAX_MB
    WHY="PSXR_MEMORY_MAX_MB"
  elif [ "$MAX_MB" -lt "$FLOOR_MB" ]; then
    MAX_MB=$FLOOR_MB
    WHY="the floor; only $((${AVAIL_KB:-0} / 1024)) MiB free, memory is tight"
  fi
  HIGH_MB=$((MAX_MB - MAX_MB / 12))
  UNIT=psxr-$$
  # A trial scope first: systemd-run's own failure and the emulator's exit status look alike.
  if PROBE=$("$SYSTEMD_RUN" --user --scope --quiet --collect -p MemoryMax=256M true 2>&1); then
    # Not --collect: a scope the kernel killed for memory stays (failed) until its result is
    # read below. Ones a wrapper never got to read (it was killed too) are cleared here.
    systemctl --user reset-failed 'psxr-*.scope' > /dev/null 2>&1
    SCOPE=("$SYSTEMD_RUN" --user --scope --quiet --unit="$UNIT"
           --description="PSXR" -p MemoryHigh="${HIGH_MB}M" -p MemoryMax="${MAX_MB}M"
           -p MemorySwapMax="${SWAP_MB}M" --)
    echo "memory: scope $UNIT.scope, MemoryMax ${MAX_MB} MiB ($WHY), MemoryHigh ${HIGH_MB} MiB, swap ${SWAP_MB} MiB"
  else
    echo "memory: systemd-run --user failed ($(echo "$PROBE" | head -n 1)), running without a memory limit"
  fi
fi

echo "psxr.sh: armsx2-qt ${ARGS[*]}"
# Not exec: the wrapper stays to read the scope's result. A signal for the wrapper (Steam stopping
# the app) goes on to the emulator.
"${SCOPE[@]}" env LD_LIBRARY_PATH="$APP/lib" "${PIN[@]}" "$APP/bin/armsx2-qt" "${ARGS[@]}" &
PID=$!
trap 'kill -TERM "$PID" 2> /dev/null' TERM INT HUP
rc=0
while kill -0 "$PID" 2> /dev/null; do  # a signal interrupts wait before the emulator is gone
  wait "$PID"
  rc=$?
done
trap - TERM INT HUP
echo "exit status $rc"
# PSXR next-memory: why the scope ended (Azahar's memguard). oom-kill: the emulator ran into its
# memory limit; out-of-memory holds the limit, in MiB.
if [ ${#SCOPE[@]} -gt 0 ]; then
  RESULT=$(systemctl --user show -p Result --value "$UNIT.scope" 2> /dev/null)
  systemctl --user reset-failed "$UNIT.scope" > /dev/null 2>&1
  if [ "$RESULT" = oom-kill ]; then
    echo "the emulator ran out of memory: killed at its limit of ${MAX_MB} MiB (out-of-memory holds it)"
    echo "$MAX_MB" > "$DATA/out-of-memory"
  elif [ "$rc" = 137 ]; then
    echo "the emulator was killed (SIGKILL, scope result ${RESULT:-unknown})"
  fi
fi
exit $rc
