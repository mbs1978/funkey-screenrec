#!/bin/sh

DIR="$(cd "$(dirname "$0")" && pwd)"
OUT_DIR="/mnt/FunKey/recordings"
CONF_FILE="$OUT_DIR/screenrec.conf"
BIN="/tmp/fbrec"
LAST_FILE="/tmp/fbrec.last"
FPS=20

if [ -f "$CONF_FILE" ]; then
    # Allow optional FPS=15 or OUT_DIR=... in screenrec.conf
    . "$CONF_FILE"
fi

if [ ! -x "$BIN" ] || [ "$DIR/fbrec" -nt "$BIN" ]; then
    cp -f "$DIR/fbrec" "$BIN"
    chmod +x "$BIN"
fi

if "$BIN" status >/dev/null 2>&1; then
    "$BIN" stop >/dev/null 2>&1
    FNAME="Saved"
    STATS=""
    if [ -f "$LAST_FILE" ]; then
        REC_PATH=$(grep '^path=' "$LAST_FILE" | cut -d= -f2-)
        FRAMES=$(grep '^frames=' "$LAST_FILE" | cut -d= -f2-)
        DUR_MS=$(grep '^duration_ms=' "$LAST_FILE" | cut -d= -f2-)
        BYTES=$(grep '^bytes=' "$LAST_FILE" | cut -d= -f2-)
        if [ -n "$REC_PATH" ]; then
            FNAME=$(basename "$REC_PATH")
        fi
        STATS=$(awk -v f="${FRAMES:-0}" -v d="${DUR_MS:-0}" -v b="${BYTES:-0}" 'BEGIN {
            sec = d / 1000.0;
            if (b >= 1048576) {
                printf "%.1fs  %df  %.1fMB", sec, f, b / 1048576.0;
            } else {
                printf "%.1fs  %df  %.0fKB", sec, f, b / 1024.0;
            }
        }')
    fi
    "$DIR/ui_toast" "REC SAVED" "$FNAME" "$STATS" "FunKey/recordings" "green" 1800 >/dev/null 2>&1 || true
    exit 0
fi

mkdir -p "$OUT_DIR" 2>/dev/null || true

"$DIR/ui_toast" "REC STARTED" "${FPS} FPS -> SD Card" "Re-open app to stop" "FunKey/recordings" "red" 1200 >/dev/null 2>&1 || true

if ! "$BIN" start --fps "$FPS" --out "$OUT_DIR" 2>/tmp/fbrec.log; then
    "$DIR/ui_toast" "REC ERROR" "Failed to start" "Check /tmp/fbrec.log" "" "amber" 2000 >/dev/null 2>&1 || true
    exit 1
fi

exit 0
