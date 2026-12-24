#!/bin/bash
# PSXR next-memory: psxr.sh's memory scope (Azahar VR's memguard, its steam-frame/test/launch-mode-test.sh
# checks), with a stand-in for bin/armsx2-qt in a scratch folder: never the emulator, the real data folder or
# Steam. The machine's memory is faked (PSXR_MEMINFO) as 8, 12 and 16 GB with some of it free; the stand-in
# writes what it sees (its cgroup and that cgroup's limits, its folder, its environment, its parent) and exits 7.
# A stand-in that needs more than its limit runs only inside a scope with a 64 MiB limit and no swap; the cases
# where systemd-run is missing or says no run the harmless stand-in only (nothing limits them).
#   steam-frame/test/launch-memory-test.sh      PASS / FAIL lines; exit 1 on any FAIL. PSXR_TEST_KEEP=1 keeps it.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd)
T=$(mktemp -d "${TMPDIR:-/tmp}/psxr-memory-test.XXXXXX")
cleanup() { if [ -n "${PSXR_TEST_KEEP:-}" ]; then echo "kept $T"; else rm -rf "$T"; fi; }
trap cleanup EXIT
FAILS=0
check() { # WHAT WANT GOT
  if [ "$2" = "$3" ]; then echo "PASS $1"; else echo "FAIL $1: want '$2', got '$3'"; FAILS=$((FAILS + 1)); fi
}
mkdir -p "$T/app/bin" "$T/data/ARMSX2/inis"
cp "$HERE/psxr.sh" "$T/app/psxr.sh"
printf '[UI]\nSetupWizardIncomplete = false\n' > "$T/data/ARMSX2/inis/PCSX2.ini" # no first start
LOG=$T/data/logs/launch.log
O=$T/out
mkdir -p "$O"

# The stand-in: what it sees, then exit 7.
cat > "$T/app/bin/armsx2-qt" << SH
#!/bin/bash
cg=\$(sed -n 's/^0:://p' /proc/self/cgroup)
echo "\$cg" > "$O/cg"
for f in memory.max memory.high memory.swap.max; do
  cat "/sys/fs/cgroup\$cg/\$f" > "$O/\$f" 2> /dev/null || echo none > "$O/\$f"
done
pwd > "$O/cwd"
echo "\$PPID" > "$O/ppid"
echo "\${LD_LIBRARY_PATH:-unset}" > "$O/ldpath"
echo "\$*" > "$O/args"
env -u LD_LIBRARY_PATH -u _ | LC_ALL=C sort > "$O/env"
exit 7
SH
chmod +x "$T/app/bin/armsx2-qt"
STANDIN=$(cat "$T/app/bin/armsx2-qt")

# One launch with the stand-in, in the background so the wrapper's PID is known (env execs it): [VAR=value...]
launch() {
  rm -f "$O"/*
  env -C "$T" -u PSXR_MEMORY_SCOPE -u PSXR_MEMORY_MAX_PCT -u PSXR_MEMORY_RESERVE_MB -u PSXR_MEMORY_FLOOR_MB \
    -u PSXR_MEMORY_MAX_MB -u PSXR_MEMORY_SWAP_MB -u PSXR_SYSTEMD_RUN -u SteamAppId \
    PSXR_HOME="$T/data" PSXR_MEMINFO="$T/meminfo" XR_RUNTIME_JSON=/dev/null PSXR_TEST_MARK=kept "$@" \
    bash "$T/app/psxr.sh" > /dev/null 2>&1 &
  WRAPPER=$!
  wait "$WRAPPER"
  RC=$?
}
meminfo() { printf 'MemTotal: %s kB\nMemFree: 1000 kB\nMemAvailable: %s kB\n' "$1" "$2" > "$T/meminfo"; }
MiB=1048576
GiB_KB=1048576
limits() { echo "$(cat "$O/memory.max") $(cat "$O/memory.high") $(cat "$O/memory.swap.max")"; }
want() { echo "$(($1 * MiB)) $(($2 * MiB)) $((2048 * MiB))"; } # MemoryMax, MemoryHigh (MiB); swap 2048

if command -v systemd-run > /dev/null && systemd-run --user --scope --quiet --collect true 2> /dev/null; then
  # 16 GB, the Frame's size: 65 % of it when most is free; with SteamVR's share gone, what's free less 2048
  meminfo $((16 * GiB_KB)) $((15 * GiB_KB))
  launch
  check "16 GB, 15 free: the emulator runs in a psxr scope" yes \
    "$(grep -q '/psxr-[0-9]*\.scope$' "$O/cg" && echo yes || echo "no ($(cat "$O/cg"))")"
  check "  MemoryMax 65 % of 16384 MiB, MemoryHigh 1/12 under, 2048 MiB of swap" "$(want 10649 9762)" "$(limits)"
  check "  launch.log says so" 1 "$(grep -c '^memory: scope psxr-[0-9]*\.scope, MemoryMax 10649 MiB (65 % of 16384 MiB), MemoryHigh 9762 MiB, swap 2048 MiB$' "$LOG")"
  check "  the exit status comes through (7)" "7 1" "$RC $(grep -c '^exit status 7$' "$LOG")"
  check "  the folder is the wrapper's" "$T" "$(cat "$O/cwd")"
  check "  the emulator's parent is the wrapper (Steam's reaper keeps it)" "$WRAPPER" "$(cat "$O/ppid")"
  check "  the app's libraries, as before" "$T/app/lib" "$(cat "$O/ldpath")"
  check "  the arguments, as before" "-datapath $T/data -fullscreen" "$(cat "$O/args")"
  check "  an exported variable comes through" 1 "$(grep -c '^PSXR_TEST_MARK=kept$' "$O/env")"
  cp "$O/env" "$T/env-scope"
  check "  no failed scope is left" 0 "$(systemctl --user list-units --all --no-legend 'psxr-*.scope' 2> /dev/null | grep -c failed)"
  launch PSXR_MEMORY_SCOPE=0
  # systemd-run sets INVOCATION_ID to the scope's own id (systemd's, nothing in PSXR or Steam reads it)
  check "  the same environment as without a scope, but systemd's INVOCATION_ID" "" \
    "$(diff "$T/env-scope" "$O/env" | grep '^[<>]' | grep -v -E '^[<>] (PSXR_MEMORY_SCOPE|INVOCATION_ID)=' | head -3)"
  meminfo $((16 * GiB_KB)) $((10 * GiB_KB))
  launch
  check "16 GB, 10 free: 10240 less 2048" "$(want 8192 7510)" "$(limits)"
  check "  logged" 1 "$(grep -c '(10240 MiB free less 2048 MiB for SteamVR)' "$LOG")"
  # 12 GB
  meminfo $((12 * GiB_KB)) $((11 * GiB_KB))
  launch
  check "12 GB, 11 free: 65 % of 12288 MiB" "$(want 7987 7322)" "$(limits)"
  meminfo $((12 * GiB_KB)) $((8 * GiB_KB))
  launch
  check "12 GB, 8 free: 8192 less 2048" "$(want 6144 5632)" "$(limits)"
  # 8 GB
  meminfo $((8 * GiB_KB)) $((7 * GiB_KB))
  launch
  check "8 GB, 7 free: 7168 less 2048 (under 65 %, 5324)" "$(want 5120 4694)" "$(limits)"
  meminfo $((8 * GiB_KB)) $((5 * GiB_KB))
  launch
  check "8 GB, 5 free: the floor, 4096 MiB" "$(want 4096 3755)" "$(limits)"
  check "  logged as tight" 1 "$(grep -c 'the floor; only 5120 MiB free, memory is tight' "$LOG")"
  # The switches
  meminfo $((16 * GiB_KB)) $((15 * GiB_KB))
  launch PSXR_MEMORY_MAX_PCT=50
  check "PSXR_MEMORY_MAX_PCT=50" "$((8192 * MiB))" "$(cat "$O/memory.max")"
  launch PSXR_MEMORY_MAX_PCT=99 PSXR_MEMORY_RESERVE_MB=0
  check "  99 is held to 90" "$((14745 * MiB))" "$(cat "$O/memory.max")"
  launch PSXR_MEMORY_MAX_PCT=abc
  check "  not a number: 65" "$((10649 * MiB))" "$(cat "$O/memory.max")"
  meminfo $((16 * GiB_KB)) $((12 * GiB_KB))
  launch PSXR_MEMORY_RESERVE_MB=4096
  check "PSXR_MEMORY_RESERVE_MB=4096" "$((8192 * MiB))" "$(cat "$O/memory.max")"
  meminfo $((8 * GiB_KB)) $((5 * GiB_KB))
  launch PSXR_MEMORY_FLOOR_MB=2048
  check "PSXR_MEMORY_FLOOR_MB=2048" "$((3072 * MiB))" "$(cat "$O/memory.max")"
  launch PSXR_MEMORY_MAX_MB=1500 PSXR_MEMORY_SWAP_MB=0
  check "PSXR_MEMORY_MAX_MB=1500, no floor; PSXR_MEMORY_SWAP_MB=0" "$((1500 * MiB)) $(((1500 - 125) * MiB)) 0" "$(limits)"
  meminfo $((16 * GiB_KB)) $((15 * GiB_KB))
  check "a clean run leaves no out-of-memory file" no "$([ -e "$T/data/out-of-memory" ] && echo yes || echo no)"

  # Out of memory: a stand-in that needs 300 MiB in a 64 MiB scope with no swap. It checks first that it is in
  # such a scope and does nothing otherwise.
  cat > "$T/app/bin/armsx2-qt" << 'SH'
#!/bin/bash
cg=$(sed -n 's/^0:://p' /proc/self/cgroup)
case "$cg" in */psxr-*.scope) ;; *) exit 99 ;; esac
[ "$(cat "/sys/fs/cgroup$cg/memory.max")" -le $((64 * 1048576)) ] || exit 98
[ "$(cat "/sys/fs/cgroup$cg/memory.swap.max")" = 0 ] || exit 97
exec python3 -I -c "b = bytearray(300 * 1024 * 1024); b[::4096] = bytes(len(b[::4096]) * [1])"
SH
  launch PSXR_MEMORY_MAX_MB=64 PSXR_MEMORY_SWAP_MB=0
  check "out of memory at a 64 MiB limit: the exit status is 137" "137 1" "$RC $(grep -c '^exit status 137$' "$LOG")"
  check "  logged" 1 "$(grep -c 'ran out of memory: killed at its limit of 64 MiB' "$LOG")"
  check "  out-of-memory holds the limit" 64 "$(cat "$T/data/out-of-memory" 2> /dev/null)"
  check "  no failed scope is left" 0 "$(systemctl --user list-units --all --no-legend 'psxr-*.scope' 2> /dev/null | grep -c failed)"
  rm -f "$T/data/out-of-memory"

  # TERM to the wrapper (Steam's Stop) reaches the emulator inside its scope.
  printf '#!/bin/bash\ntrap "echo term > %s/term; exit 0" TERM\nsed -n "s/^0:://p" /proc/self/cgroup > %s/cg\nwhile :; do sleep 0.1; done\n' \
    "$O" "$O" > "$T/app/bin/armsx2-qt"
  rm -f "$O"/*
  env -C "$T" -u PSXR_MEMORY_SCOPE PSXR_HOME="$T/data" PSXR_MEMINFO="$T/meminfo" XR_RUNTIME_JSON=/dev/null \
    bash "$T/app/psxr.sh" > /dev/null 2>&1 &
  W=$!
  for _ in $(seq 50); do [ -s "$O/cg" ] && break; sleep 0.1; done
  sleep 0.3
  kill -TERM "$W"
  wait "$W"
  check "TERM to the wrapper reaches the emulator in its scope" "term yes" \
    "$(cat "$O/term" 2> /dev/null) $(grep -q '/psxr-[0-9]*\.scope$' "$O/cg" && echo yes || echo no)"
  check "  exit status 0 passed on" 1 "$(grep -c '^exit status 0$' "$LOG")"
else
  echo "skip the scope checks: systemd-run --user does not work here"
fi

# Without a scope: the harmless stand-in only.
printf '%s\n' "$STANDIN" > "$T/app/bin/armsx2-qt"
meminfo $((16 * GiB_KB)) $((15 * GiB_KB))
launch PSXR_MEMORY_SCOPE=0
check "PSXR_MEMORY_SCOPE=0: no scope, the emulator ran" "no 7" "$(grep -q 'psxr-' "$O/cg" && echo yes || echo no) $RC"
check "  logged" 1 "$(grep -c '^memory: no scope (PSXR_MEMORY_SCOPE=0), no memory limit$' "$LOG")"
check "  the parent is still the wrapper" "$WRAPPER" "$(cat "$O/ppid")"
launch PSXR_SYSTEMD_RUN=/nonexistent/systemd-run
check "no systemd-run: runs directly, exit status 7" "no 7" "$(grep -q 'psxr-' "$O/cg" && echo yes || echo no) $RC"
check "  logged" 1 "$(grep -c '^memory: /nonexistent/systemd-run not found, running without a memory limit$' "$LOG")"
printf '#!/bin/bash\necho "Failed to connect to bus: No medium found" >&2\nexit 1\n' > "$T/fake-systemd-run"
chmod +x "$T/fake-systemd-run"
launch PSXR_SYSTEMD_RUN="$T/fake-systemd-run"
check "systemd-run says no: runs directly, exit status 7" "no 7" "$(grep -q 'psxr-' "$O/cg" && echo yes || echo no) $RC"
check "  logged with its reason" 1 "$(grep -c 'systemd-run --user failed (Failed to connect to bus: No medium found), running without a memory limit' "$LOG")"
printf 'nothing here\n' > "$T/meminfo"
launch
check "no MemTotal: runs directly, exit status 7" "no 7" "$(grep -q 'psxr-' "$O/cg" && echo yes || echo no) $RC"
check "  logged" 1 "$(grep -c '^memory: no MemTotal in /proc/meminfo, running without a memory limit$' "$LOG")"
# Direct drawing's file for the driver (src/vr/direct_drawing.h).
tu() { sed -n "s|^TU_DEBUG_FILE=||p" "$O/env"; }
echo sysmem > "$T/data/driver-options"
launch PSXR_MEMORY_SCOPE=0
check "direct drawing: the driver's file named, one a crash left emptied" "$T/data/driver-options 0" "$(tu) $(stat -c %s "$T/data/driver-options")"
launch PSXR_MEMORY_SCOPE=0 TU_DEBUG=nolrz
check "  a TU_DEBUG of my own: no file" "" "$(tu)"
echo DIRECT_DRAWING=0 > "$T/data/launch.conf"
launch PSXR_MEMORY_SCOPE=0
check "  DIRECT_DRAWING=0 in launch.conf: no file" "" "$(tu)"
rm -f "$T/data/launch.conf"
[ "$FAILS" = 0 ] && echo "all passed" || { echo "$FAILS failed"; exit 1; }
