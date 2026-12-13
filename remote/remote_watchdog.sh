#!/bin/sh
# Harmony Remote Supervisor Watchdog
# Ensures remote_ui is kept running, turns off hardware LEDs on crash,
# and logs unexpected restarts.

LOG_FILE="/data/harmony_crash.log"
CRASH_WINDOW=60
MAX_CRASHES=5
CRASH_TIMESTAMPS=""

turn_off_lights() {
    echo 0 > /sys/class/backlight/ap3156_backlight/brightness 2>/dev/null || true
    echo 0 > /sys/class/leds/tps6507x:white/brightness 2>/dev/null || true
}

trap 'killall -9 remote_ui elite_ui 2>/dev/null; turn_off_lights; exit 0' INT TERM

# The program $1 is a shared-library build and this root file system has no loader for it (as
# init.sh lib_missing)
lib_missing() {
    [ -e /lib/ld-uClibc.so.0 ] && return 1
    dd if="$1" bs=1024 count=1 2>/dev/null | grep -q 'ld-uClibc'
}

COUNT=0
while true; do
    PROG=""
    # The previous version, kept by an update as /data/remote_ui.bak, is started when no binary
    # is there, it cannot start here (lib_missing) or after 3 crashes within CRASH_WINDOW; the last
    # static build, /data/remote_ui.static, when that one is missing or cannot start here either,
    # or after 4. A fallback runs through a link named remote_ui (killall and pidof find it under
    # that name). Once the crashes age out, /data/remote_ui is tried again.
    CAND=""
    LIM=3
    if [ -x /data/remote_ui ]; then
        CAND="/data/remote_ui"
    elif [ -x /data/elite_ui ]; then
        CAND="/data/elite_ui" # not migrated yet: the binary runs init.sh migrate itself
    fi
    if [ -x /data/remote_ui.bak ] && { [ -z "$CAND" ] || [ "$COUNT" -ge 3 ] || lib_missing "$CAND"; }; then
        CAND="/data/remote_ui.bak"
        LIM=4
    fi
    if [ -x /data/remote_ui.static ] && { [ -z "$CAND" ] || [ "$COUNT" -ge "$LIM" ] || lib_missing "$CAND"; }; then
        CAND="/data/remote_ui.static"
    fi
    case "$CAND" in
        "")
            sleep 5
            continue
            ;;
        /data/remote_ui.bak|/data/remote_ui.static)
            if mkdir -p /tmp/remote_ui_fallback && ln -sf "$CAND" /tmp/remote_ui_fallback/remote_ui; then
                PROG="/tmp/remote_ui_fallback/remote_ui"
                echo "$(date) [WATCHDOG] /data/remote_ui is missing, cannot start here or crashed $COUNT times in ${CRASH_WINDOW}s: starting $CAND" >> /tmp/remote_watchdog.log 2>/dev/null
            else
                PROG="$CAND"
            fi
            ;;
        *)
            PROG="$CAND"
            ;;
    esac

    # Launch binary in background and wait for it
    $PROG > /tmp/remote_ui.log 2>&1 &
    PID=$!

    wait $PID
    EXIT_CODE=$?

    # Immediately shut off backlight and button LEDs on crash/death
    turn_off_lights

    # If exit code was 0 (clean user shutdown/quit), exit watchdog loop
    if [ "$EXIT_CODE" -eq 0 ]; then
        echo "$(date) $PROG exited cleanly (code 0)" >> /tmp/remote_watchdog.log 2>/dev/null
        break
    fi

    # Exit code 137 (SIGKILL) or 143 (SIGTERM) is an intentional reload or operator kill;
    # log to RAM (/tmp) to avoid unnecessary flash wear and sync
    if [ "$EXIT_CODE" -eq 137 ] || [ "$EXIT_CODE" -eq 143 ]; then
        echo "$(date) [WATCHDOG] $PROG stopped via signal $EXIT_CODE (PID $PID). Restarting..." >> /tmp/remote_watchdog.log 2>/dev/null
        sleep 1
        continue
    fi

    NOW=$(date +%s 2>/dev/null || echo 0)
    if [ -f /data/debug_logging.conf ] || grep -q 'debug_logging=1' /data/remote_settings.conf 2>/dev/null; then
        echo "$(date) [WATCHDOG] $PROG died with exit code $EXIT_CODE (PID $PID). Restarting..." >> "$LOG_FILE" 2>/dev/null
        dmesg > /data/last_kmsg.log 2>/dev/null || true
        /data/remote_sync 2>/dev/null || /data/sync 2>/dev/null || sync 2>/dev/null || true
    else
        echo "$(date) [WATCHDOG] $PROG died with exit code $EXIT_CODE (PID $PID). Restarting..." >> /tmp/harmony_crash.log 2>/dev/null
        dmesg > /tmp/last_kmsg.log 2>/dev/null || true
    fi

    # Throttle rapid crash looping: count crashes in last 60 seconds
    NEW_TIMESTAMPS="$NOW"
    COUNT=1
    for TS in $CRASH_TIMESTAMPS; do
        DIFF=$(expr "$NOW" - "$TS" 2>/dev/null || echo 999)
        if [ "$DIFF" -lt "$CRASH_WINDOW" ]; then
            NEW_TIMESTAMPS="$NEW_TIMESTAMPS $TS"
            COUNT=$(expr "$COUNT" + 1 2>/dev/null || echo 1)
        fi
    done
    CRASH_TIMESTAMPS="$NEW_TIMESTAMPS"

    if [ "$COUNT" -ge "$MAX_CRASHES" ]; then
        if [ -f /data/debug_logging.conf ] || grep -q 'debug_logging=1' /data/remote_settings.conf 2>/dev/null; then
            echo "$(date) [WATCHDOG] Rapid crash detected ($COUNT crashes in ${CRASH_WINDOW}s). Pausing 30s before retry..." >> "$LOG_FILE" 2>/dev/null
        else
            echo "$(date) [WATCHDOG] Rapid crash detected ($COUNT crashes in ${CRASH_WINDOW}s). Pausing 30s before retry..." >> /tmp/harmony_crash.log 2>/dev/null
        fi
        turn_off_lights
        sleep 30
    else
        sleep 2
    fi
done
