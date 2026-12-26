#!/bin/sh
# Hub BT Reconnect: fast reconnect tries for 30 seconds after activity start
# bt_reconnect.sh <target> [duration] [delay] [instance]: instance is the hub_btstack of the
# host's Bluetooth adapter (docs/API.md 6.10); left out or "default": the only one with one adapter
INSTANCE="$4"
case "$INSTANCE" in
  ""|default) SUFFIX=""; DATA_DIR="/data/harmony" ;;
  *[!a-z0-9]*) echo "bt_reconnect.sh: bad instance '$INSTANCE'" >&2; exit 2 ;;
  *) [ ${#INSTANCE} -le 8 ] || { echo "bt_reconnect.sh: bad instance '$INSTANCE'" >&2; exit 2; }
     SUFFIX="-$INSTANCE"; DATA_DIR="/data/harmony/bt/$INSTANCE" ;;
esac
PID_FILE="/tmp/hub_bt_reconnect$SUFFIX.pid"
LOG="/tmp/harmony-bt-reconnect.log"
STATUS_FILE="/tmp/bthid_status$SUFFIX"
CMD_FILE="/tmp/hub_btstack_cmd$SUFFIX"
# Default host (pinned by hub_btstack at the last pairing); config/devices.json "bdaddr" is the
# only device-to-host mapping
HOST_TARGET_FILE="$DATA_DIR/bthid_host_target"
DEVICES_FILE="/data/harmony/config/devices.json"

# Log rotation (tail not available on hub busybox)
if [ -f "$LOG" ] && [ "$(wc -l < "$LOG" 2>/dev/null || echo 0)" -gt 300 ]; then
    sed -e :a -e '$q;N;101,$D;ba' "$LOG" > "$LOG.tmp" 2>/dev/null && mv "$LOG.tmp" "$LOG"
fi

log() {
    echo "$(date '+%Y-%m-%d %H:%M:%S') $1" >> "$LOG"
}

# Single instance check: kill previous instance to restart retry window. The file is left
# behind when an instance is killed with -9 (its trap does not run), and pids are reused:
# kill only a process that still is a bt_reconnect.sh.
if [ -f "$PID_FILE" ]; then
    OLD_PID=$(cat "$PID_FILE" 2>/dev/null)
    if [ -n "$OLD_PID" ] && [ "$OLD_PID" != "$$" ] && grep -q 'bt_reconnect' "/proc/$OLD_PID/cmdline" 2>/dev/null; then
        kill -9 "$OLD_PID" 2>/dev/null
    fi
fi
echo $$ > "$PID_FILE"
trap 'rm -f "$PID_FILE"' EXIT INT TERM

TARGET="$1"
LIMIT="${2:-0}"   # seconds hub_btstack keeps trying; 0: no limit, watched here for 60 s
DURATION="$LIMIT"
[ "$DURATION" -gt 0 ] || DURATION=60
DELAY="${3:-0}"
if [ "$DELAY" -gt 0 ]; then
    log "BT reconnect: waiting ${DELAY}s before starting supervision"
    sleep "$DELAY"
fi
if [ "$DURATION" -lt 3 ]; then
    DURATION=3
fi
MAX_ATTEMPTS=$(( DURATION / 3 ))
if [ "$MAX_ATTEMPTS" -lt 1 ]; then
    MAX_ATTEMPTS=1
fi

if [ -z "$TARGET" ]; then
    if [ -f "$HOST_TARGET_FILE" ]; then
        TARGET=$(sed -n 's/.*bdaddr=//p' "$HOST_TARGET_FILE" 2>/dev/null | sed -e 's/[[:space:]]//g' | awk '{print; exit}')
    fi
    if [ -z "$TARGET" ] && [ -f "$HOST_TARGET_FILE" ]; then
        TARGET=$(awk 'match($0, /([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}/) {print substr($0, RSTART, RLENGTH); exit}' "$HOST_TARGET_FILE" 2>/dev/null)
    fi
    if [ -z "$TARGET" ] && [ -f "$DEVICES_FILE" ]; then
        TARGET=$(sed -n 's/.*"bdaddr"[[:space:]]*:[[:space:]]*"\([0-9A-Fa-f:]\{17\}\)".*/\1/p' "$DEVICES_FILE" 2>/dev/null | awk '{print; exit}')
    fi
fi

if [ -z "$TARGET" ]; then
    log "BT reconnect: no target Bluetooth MAC found"
    exit 0
fi

TARGET=$(echo "$TARGET" | tr '[:lower:]' '[:upper:]')

is_connected() {
    [ -f "$STATUS_FILE" ] || return 1
    grep -q '"state":"listening"' "$STATUS_FILE" 2>/dev/null || return 1
    if [ -n "$TARGET" ]; then
        grep -qi "\"target\":\"$TARGET\"" "$STATUS_FILE" 2>/dev/null || return 1
    fi
    return 0
}

if is_connected; then
    log "BT reconnect: $TARGET already connected"
    exit 0
fi

log "BT reconnect supervision started for $TARGET (window=${DURATION}s, attempts=$MAX_ATTEMPTS)"

# Trigger BTstack connection once
if pidof hub_btstack >/dev/null 2>&1; then
    # written whole, then renamed: hub_btstack polls this file and must never read it half written
    echo "connect_host $TARGET $LIMIT" > "$CMD_FILE.new.$$" && mv -f "$CMD_FILE.new.$$" "$CMD_FILE"
fi

ATTEMPT=1

while [ "$ATTEMPT" -le "$MAX_ATTEMPTS" ]; do
    sleep 3

    if is_connected; then
        log "BT reconnect: $TARGET connected successfully on attempt $ATTEMPT"
        exit 0
    fi

    ATTEMPT=$((ATTEMPT + 1))
done

log "BT reconnect: 90s timeout reached for $TARGET"
exit 1
