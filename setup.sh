#!/usr/bin/env bash
# One-command Linux setup for PhoneCam (watermark-free USB/Wi-Fi virtual webcam, side-by-side with OBS).
set -euo pipefail

DIR="$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")" && pwd)"
APK="$DIR/android/app/build/outputs/apk/release/app-release.apk"
BIN_DIR="$HOME/.local/bin"
CONF_DIR="$HOME/.config/phonecam"
UNIT_DIR="$HOME/.config/systemd/user"
export PATH="$HOME/Android/Sdk/platform-tools:$PATH"

TARGET_ARG="${1:-}"

echo "=== 1/5 Building PhoneCam v4l2loopback receiver ==="
command -v gcc >/dev/null || { echo "Error: gcc is required." >&2; exit 1; }
command -v ffmpeg >/dev/null || { echo "Error: ffmpeg is required." >&2; exit 1; }
make -C "$DIR/receiver"

echo "=== 2/5 Configuring v4l2loopback (OBS Virtual Camera + PhoneCam side-by-side) ==="
if ! ls /sys/devices/virtual/video4linux/video* >/dev/null 2>&1; then
    echo "Loading v4l2loopback kernel module (requires sudo)..."
    sudo modprobe v4l2loopback devices=2 exclusive_caps=1,1 card_label="OBS Virtual Camera,PhoneCam"
elif ! grep -q "PhoneCam" /sys/devices/virtual/video4linux/video*/name 2>/dev/null; then
    if command -v v4l2loopback-ctl >/dev/null && [[ -e /dev/v4l2loopback ]]; then
        echo "Adding dedicated 'PhoneCam' v4l2loopback device alongside OBS (requires sudo)..."
        sudo v4l2loopback-ctl add -n "PhoneCam" -x 1
    fi
fi

if [[ ! -f /etc/modprobe.d/98-v4l2loopback.conf ]] || ! grep -q "PhoneCam" /etc/modprobe.d/98-v4l2loopback.conf 2>/dev/null; then
    echo "Writing persistent /etc/modprobe.d/98-v4l2loopback.conf (requires sudo)..."
    echo 'options v4l2loopback devices=2 exclusive_caps=1,1 card_label="OBS Virtual Camera,PhoneCam"' | sudo tee /etc/modprobe.d/98-v4l2loopback.conf >/dev/null
fi
if [[ ! -f /usr/lib/modules-load.d/v4l2loopback.conf && ! -f /etc/modules-load.d/v4l2loopback.conf ]]; then
    echo "v4l2loopback" | sudo tee /etc/modules-load.d/v4l2loopback.conf >/dev/null
fi

echo "=== 3/5 Installing 'phonecam' CLI command ==="
mkdir -p "$BIN_DIR"
ln -sf "$DIR/start.sh" "$BIN_DIR/phonecam"
chmod +x "$DIR/start.sh"

echo "=== 4/5 Installing systemd user service ==="
mkdir -p "$CONF_DIR" "$UNIT_DIR"
if [[ -n "$TARGET_ARG" ]]; then
    printf '%s\n' "$TARGET_ARG" > "$CONF_DIR/target"
fi
cat > "$UNIT_DIR/phonecam.service" <<EOF
[Unit]
Description=PhoneCam virtual webcam receiver
After=network-online.target

[Service]
Type=simple
ExecStart=$BIN_DIR/phonecam
Restart=on-failure
RestartSec=3

[Install]
WantedBy=default.target
EOF
systemctl --user daemon-reload >/dev/null 2>&1 || true

echo "=== 5/5 Checking Android app (if phone connected via ADB) ==="
if command -v adb >/dev/null && adb get-state >/dev/null 2>&1; then
    if [[ ! -f "$APK" ]]; then
        (cd "$DIR/android" && ./gradlew assembleRelease)
    fi
    adb install -r "$APK" || { adb uninstall dev.phonecam || true; adb install "$APK"; }
    adb shell am start -n dev.phonecam/dev.phonecam.MainActivity
else
    echo "No ADB device connected (Wi-Fi mode works directly)."
fi

echo "Done! Virtual cameras:"
grep -H '' /sys/devices/virtual/video4linux/video*/name 2>/dev/null || true
echo "Run 'phonecam' or 'systemctl --user enable --now phonecam.service'."
