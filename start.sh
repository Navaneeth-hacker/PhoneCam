#!/usr/bin/env bash
set -euo pipefail
export PATH="$HOME/Android/Sdk/platform-tools:$PATH"
DIR="$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")" && pwd)"
RECEIVER="$DIR/receiver/phonecam-receiver"
PORT="${PHONECAM_PORT:-47470}"
CONF_TARGET="$HOME/.config/phonecam/target"

if [[ ! -x "$RECEIVER" || "$DIR/receiver/phonecam-receiver.c" -nt "$RECEIVER" ]]; then
    make -s -C "$DIR/receiver"
fi

USE_USB=1
HAS_DEVICE_ARG=0
SHOW_HELP=0
expect_val=0
for arg in "$@"; do
    if [[ "$expect_val" -eq 1 ]]; then
        expect_val=0
        continue
    fi
    case "$arg" in
        --ip)
            USE_USB=0
            expect_val=1
            ;;
        --device)
            HAS_DEVICE_ARG=1
            expect_val=1
            ;;
        --port|--width|--height)
            expect_val=1
            ;;
        --help|-h)
            SHOW_HELP=1
            ;;
        -*)
            ;;
        *)
            USE_USB=0
            ;;
    esac
done

if [[ "$SHOW_HELP" -eq 0 && "$HAS_DEVICE_ARG" -eq 0 ]]; then
    if ! grep -q "PhoneCam" /sys/devices/virtual/video4linux/video*/name 2>/dev/null; then
        if [[ -e /dev/v4l2loopback ]] && command -v v4l2loopback-ctl >/dev/null; then
            echo "Adding dedicated 'PhoneCam' virtual camera alongside OBS..."
            if sudo -n v4l2loopback-ctl add -n "PhoneCam" -x 1 2>/dev/null; then
                true
            elif [[ -t 0 ]]; then
                sudo v4l2loopback-ctl add -n "PhoneCam" -x 1 || true
            fi
        elif ! ls /sys/devices/virtual/video4linux/video* >/dev/null 2>&1; then
            echo "Loading v4l2loopback with OBS Virtual Camera + PhoneCam..."
            if sudo -n modprobe v4l2loopback devices=2 exclusive_caps=1,1 card_label="OBS Virtual Camera,PhoneCam" 2>/dev/null; then
                true
            elif [[ -t 0 ]]; then
                sudo modprobe v4l2loopback devices=2 exclusive_caps=1,1 card_label="OBS Virtual Camera,PhoneCam" || true
            fi
        fi
    fi
fi

EXTRA_ARGS=()
if [[ "$USE_USB" -eq 1 && "$SHOW_HELP" -eq 0 ]]; then
    if command -v adb >/dev/null && adb get-state >/dev/null 2>&1; then
        echo "Phone connected over USB: $(adb shell getprop ro.product.model | tr -d '\r')"
        adb forward "tcp:$PORT" "tcp:$PORT"
        adb shell am start -n dev.phonecam/dev.phonecam.MainActivity >/dev/null 2>&1 || true
    elif [[ -s "$CONF_TARGET" ]]; then
        SAVED_TARGET="$(tr -d '[:space:]' < "$CONF_TARGET")"
        if [[ -n "$SAVED_TARGET" ]]; then
            USE_USB=0
            EXTRA_ARGS+=("$SAVED_TARGET")
        fi
    fi
fi

cleanup() {
    if [[ "$USE_USB" -eq 1 ]] && command -v adb >/dev/null && adb get-state >/dev/null 2>&1; then
        adb forward --remove "tcp:$PORT" >/dev/null 2>&1 || true
    fi
}
trap cleanup EXIT

exec "$RECEIVER" "$@" ${EXTRA_ARGS[@]+"${EXTRA_ARGS[@]}"}
