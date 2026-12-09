#!/usr/bin/env bash
# PSXR on Quest and the XR Elite over adb: Azahar VR's android/quest-adb.sh with the headset
# safety gate built in.
#
#   quest-adb.sh wifi [ip] | status | gate | install APK | run [probe] | stop | log | mem | push-rom FILE | shell ...
#
# The gate (quest-xre): before install, run and stop, one adb shell command reads both the app's
# pidof and `dumpsys vrpowermanager`. The headset must not be worn (a State line that says
# unmounted; no such line counts as worn), and for install and run the app must not be running.
# Anything else stops the script. stop only needs the headset off (stopping a running app is its
# job). No loops: one command, one check.
#
# Env: ANDROID_SERIAL picks the device (else wireless, then USB, then the cached IP);
# PSXR_ANDROID_PKG (default io.github.simplysanatori.psxr).
set -euo pipefail

PKG="${PSXR_ANDROID_PKG:-io.github.simplysanatori.psxr}"
ACT="${PKG}/.PsxrActivity"
IP_CACHE="${XDG_CACHE_HOME:-$HOME/.cache}/psxr-quest-adb-ip"
PORT="${QUEST_ADB_PORT:-5555}"
DATA=/sdcard/PSXR

pick_serial() {
    if [[ -n "${ANDROID_SERIAL:-}" ]]; then
        echo "$ANDROID_SERIAL"
        return 0
    fi
    local wifi usb
    wifi="$(adb devices | awk 'NR>1 && $2=="device" && $1 ~ /:[0-9]+$/ {print $1; exit}')"
    if [[ -n "$wifi" ]]; then
        echo "$wifi"
        return 0
    fi
    usb="$(adb devices | awk 'NR>1 && $2=="device" && $1 !~ /:[0-9]+$/ && $1 !~ /^emulator-/ {print $1; exit}')"
    if [[ -n "$usb" ]]; then
        echo "$usb"
        return 0
    fi
    if [[ -f "$IP_CACHE" ]]; then
        local ip
        ip="$(cat "$IP_CACHE")"
        if [[ -n "$ip" ]]; then
            adb connect "${ip}:${PORT}" > /dev/null 2>&1 || true
            wifi="$(adb devices | awk 'NR>1 && $2=="device" && $1 ~ /:[0-9]+$/ {print $1; exit}')"
            if [[ -n "$wifi" ]]; then
                echo "$wifi"
                return 0
            fi
        fi
    fi
    echo "error: no headset over Wi-Fi or USB (plug in USB and run '$0 wifi')" >&2
    return 1
}

# gate SERIAL MODE: MODE "idle" (install, run: not worn and not running) or "off" (stop: not worn).
gate() {
    local serial="$1" mode="$2" out pid state
    out="$(adb -s "$serial" shell "echo PID=\$(pidof $PKG); dumpsys vrpowermanager 2>/dev/null | grep -i 'state'" | tr -d '\r' || true)"
    pid="$(sed -n 's/^PID=//p' <<< "$out" || true)"
    state="$(grep -iv '^PID=' <<< "$out" | head -5 || true)"
    if ! grep -qi 'unmounted' <<< "$state"; then
        echo "gate: STOP. The headset may be worn (vrpowermanager: ${state:-no State line})." >&2
        return 1
    fi
    if [[ "$mode" == idle && -n "$pid" ]]; then
        echo "gate: STOP. $PKG is running (pid $pid)." >&2
        return 1
    fi
    echo "gate: ok (not worn${pid:+, pid $pid})"
}

cmd="${1:-status}"
shift || true

case "$cmd" in
    wifi)
        usb="$(adb devices | awk 'NR>1 && $2=="device" && $1 !~ /:[0-9]+$/ && $1 !~ /^emulator-/ {print $1; exit}')"
        ip="${1:-}"
        if [[ -n "$usb" ]]; then
            echo "TCP/IP adb on port ${PORT} through USB ($usb)"
            adb -s "$usb" tcpip "$PORT"
            sleep 2
            if [[ -z "$ip" ]]; then
                ip="$(adb -s "$usb" shell "ip -4 addr show wlan0" | awk '/inet / {sub(/\/.*/, "", $2); print $2; exit}')"
            fi
        elif [[ -z "$ip" && -f "$IP_CACHE" ]]; then
            ip="$(cat "$IP_CACHE")"
        fi
        if [[ -z "$ip" ]]; then
            echo "error: no Wi-Fi address found; give it: $0 wifi <ip>" >&2
            exit 1
        fi
        mkdir -p "$(dirname "$IP_CACHE")"
        echo "$ip" > "$IP_CACHE"
        adb connect "${ip}:${PORT}"
        adb devices -l
        ;;
    status)
        adb devices -l
        if serial="$(pick_serial 2> /dev/null)"; then
            echo "--- $serial ---"
            adb -s "$serial" shell "echo Model: \$(getprop ro.product.model) Android \$(getprop ro.build.version.release) API \$(getprop ro.build.version.sdk); dumpsys battery | grep -E 'level|powered'"
        fi
        ;;
    gate)
        serial="$(pick_serial)"
        gate "$serial" idle
        ;;
    install)
        apk="${1:?usage: $0 install <apk>}"
        serial="$(pick_serial)"
        gate "$serial" idle
        # Never uninstall first (pm uninstall -k leaves nothing if the install then fails).
        adb -s "$serial" install -r -g "$apk"
        # /sdcard/PSXR without the All Files Access page.
        adb -s "$serial" shell appops set "$PKG" MANAGE_EXTERNAL_STORAGE allow || true
        adb -s "$serial" shell mkdir -p "$DATA/roms" "$DATA/bios" "$DATA/saves" "$DATA/config"
        ;;
    run)
        serial="$(pick_serial)"
        gate "$serial" idle
        if [[ "${1:-}" == probe ]]; then
            adb -s "$serial" shell am start -n "$ACT" --ez probe true
        else
            adb -s "$serial" shell am start -n "$ACT"
        fi
        ;;
    stop)
        serial="$(pick_serial)"
        gate "$serial" off
        adb -s "$serial" shell am force-stop "$PKG"
        ;;
    log)
        serial="$(pick_serial)"
        adb -s "$serial" logcat -v time -s PSXR:V OpenXR:V OpenXR-Loader:V AndroidRuntime:E DEBUG:F libc:F
        ;;
    mem)
        serial="$(pick_serial)"
        adb -s "$serial" shell dumpsys meminfo "$PKG" | head -40
        ;;
    push-rom)
        rom="${1:?usage: $0 push-rom <file>}"
        serial="$(pick_serial)"
        adb -s "$serial" shell mkdir -p "$DATA/roms"
        adb -s "$serial" push "$rom" "$DATA/roms/"
        ;;
    shell)
        serial="$(pick_serial)"
        adb -s "$serial" shell "$@"
        ;;
    *)
        echo "usage: $0 {wifi [ip]|status|gate|install <apk>|run [probe]|stop|log|mem|push-rom <file>|shell ...}" >&2
        exit 1
        ;;
esac
