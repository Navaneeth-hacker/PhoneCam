#!/usr/bin/env bash
# One-command Linux setup for PhoneCam (watermark-free USB/Wi-Fi virtual webcam).
set -euo pipefail

DIR="$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")" && pwd)"
APK="$DIR/android/app/build/outputs/apk/release/app-release.apk"
BIN_DIR="$HOME/.local/bin"
export PATH="$HOME/Android/Sdk/platform-tools:$PATH"

echo "=== 1/4 Building PhoneCam v4l2loopback receiver ==="
command -v gcc >/dev/null || { echo "Error: gcc is required." >&2; exit 1; }
command -v ffmpeg >/dev/null || { echo "Error: ffmpeg is required." >&2; exit 1; }
make -C "$DIR/receiver"

echo "=== 2/4 Checking v4l2loopback virtual webcam device ==="
if ! ls /sys/devices/virtual/video4linux/video* >/dev/null 2>&1; then
    echo "Loading v4l2loopback kernel module (requires sudo)..."
    sudo modprobe v4l2loopback exclusive_caps=1 card_label="PhoneCam"
elif ! grep -q "PhoneCam" /sys/devices/virtual/video4linux/video*/name 2>/dev/null; then
    if command -v v4l2loopback-ctl >/dev/null && [[ -e /dev/v4l2loopback ]]; then
        echo "Adding dedicated 'PhoneCam' v4l2loopback device (requires sudo)..."
        sudo v4l2loopback-ctl add -n "PhoneCam" -x 1 || true
    fi
fi

echo "=== 3/4 Installing 'phonecam' CLI command ==="
mkdir -p "$BIN_DIR"
ln -sf "$DIR/start.sh" "$BIN_DIR/phonecam"
chmod +x "$DIR/start.sh"

echo "=== 4/4 Building & installing Android app (if phone connected via ADB) ==="
if command -v adb >/dev/null && adb get-state >/dev/null 2>&1; then
    if [[ ! -f "$APK" ]]; then
        (cd "$DIR/android" && ./gradlew assembleRelease)
    fi
    adb install -r "$APK" || { adb uninstall dev.phonecam || true; adb install "$APK"; }
    adb shell am start -n dev.phonecam/dev.phonecam.MainActivity
else
    echo "No ADB device connected. Run: adb install -r $APK"
fi

echo "Done! Run 'phonecam' (USB) or 'phonecam --ip <phone-ip>' (Wi-Fi)."
