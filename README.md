# PhoneCam

**Turn your Android phone into a watermark-free, low-latency USB & Wi-Fi virtual webcam (`v4l2loopback`) for Linux.**

Built with Android `Camera2` + a lightweight C `v4l2loopback` receiver (`ffmpeg` pipe), designed as a clean open-source alternative to DroidCam without watermarks or paywalls.

---

## Features

- **100% Watermark-Free:** Full-resolution camera feed with no overlays, logos, or time limits.
- **USB (ADB) & Wi-Fi Streaming:**
  - **USB:** Automatic `adb forward tcp:47470 tcp:47470` for low-latency, zero-Wi-Fi streaming.
  - **Wi-Fi:** Stream over local network using the IP shown on the phone screen (`--ip <phone-ip>`).
- **Virtual Webcam (`v4l2loopback`):** Works in OBS Studio, Zoom, Discord, Google Meet, Chrome, and Firefox as a standard `/dev/video*` webcam.
- **Full Stock Hardware Capability (`Camera2 LEVEL_3` + Hardware `MediaCodec` H.264):**
  - Supports up to **4K UHD (`3840×2160`)**, **Full Sensor 4:3 (`4096×3072` / `3280×2464`)**, **1080p Full HD (`1920×1080`)**, **720p**, and **60 fps** high-speed capture where supported by the phone's sensor.
  - Hardware **H.264 High Profile** encoding (up to **50 Mbps**) with instant keyframe sync, plus optional **MJPEG** mode for direct browser preview.
  - Full stock ISP tuning: **Preview/Video Stabilization (OIS + EIS)**, `HIGH_QUALITY` edge/noise-reduction/tonemap/aberration/hot-pixel/shading, face-priority metering, and dynamic low-light AE FPS.
  - **Multi-Lens Zoom (`0.6x` – `10x`):** Quick lens pills (`0.6x` Ultra-Wide, `1x` Main, `2x`, `3x` Telephoto, `5x`) plus smooth pinch-to-zoom and Back/Front camera switching without dropping `/dev/video*`.
  - Tap-to-focus reticle, Torch/Flash toggle, Exposure compensation (`EV`) & AE Lock, White Balance presets, Orientation lock (`Auto`/`Landscape`/`Portrait`), Mirror, and battery-saving **Dim Screen** mode (`☾`).
- **Built-in Web Preview & Remote Control:** Open `http://<phone-ip>:47470/` (or `http://127.0.0.1:47470/` over ADB) in any browser.

---

## Requirements

- **Linux PC:** `gcc`, `make`, `ffmpeg`, `v4l2loopback` kernel module, and `adb` (Android `platform-tools`).
- **Phone:** Android 9.0+ (`minSdk 28`) with **USB Debugging** enabled for USB mode.

---

## Quick Setup

```bash
git clone https://github.com/Navaneeth-hacker/PhoneCam.git
cd PhoneCam
chmod +x setup.sh start.sh
./setup.sh
```

---

## Usage

**USB (ADB):**
```bash
./start.sh
# or after setup.sh:
phonecam
```

**Wi-Fi:**
```bash
phonecam --ip 192.168.1.42
```

**Custom Output Resolution / Device:**
```bash
phonecam --width 1920 --height 1080 --device /dev/video0
```

Then select **PhoneCam** (or the `v4l2loopback` device) as your camera in OBS Studio, Chrome, Discord, or Zoom.
