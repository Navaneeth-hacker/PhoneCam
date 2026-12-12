#!/usr/bin/env bash
set -euo pipefail
export PATH="$HOME/Android/Sdk/platform-tools:$PATH"
DIR="$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")" && pwd)"
RECEIVER="$DIR/receiver/phonecam-receiver"
PORT="${PHONECAM_PORT:-47470}"

if [[ ! -x "$RECEIVER" ]]; then
    make -s -C "$DIR/receiver"
fi

USE_USB=1
for arg in "$@"; do
    if [[ "$arg" == "--ip" ]]; then
        USE_USB=0
    fi
done

cleanup() {
    if [[ "$USE_USB" -eq 1 ]] && command -v adb >/dev/null && adb get-state >/dev/null 2>&1; then
        adb forward --remove "tcp:$PORT" >/dev/null 2>&1 || true
    fi
}
trap cleanup EXIT

if [[ "$USE_USB" -eq 1 ]] && command -v adb >/dev/null && adb get-state >/dev/null 2>&1; then
    echo "Phone connected over USB: $(adb shell getprop ro.product.model | tr -d '\r')"
    adb forward "tcp:$PORT" "tcp:$PORT"
    adb shell am start -n dev.phonecam/dev.phonecam.MainActivity >/dev/null 2>&1 || true
fi

exec "$RECEIVER" "$@"
