# PhoneCam

**Turn your Android phone into a watermark-free, low-latency USB & Wi-Fi virtual webcam (`v4l2loopback`) for Linux — coexisting side-by-side with OBS Virtual Camera.**

Built with Android `Camera2` + a lightweight C `v4l2loopback` receiver (`ffmpeg` pipe), designed as a clean open-source alternative to DroidCam without watermarks or paywalls.

---

## Features

- **100% Watermark-Free:** Full-resolution camera feed with no overlays, logos, or time limits.
- **Side-by-Side with OBS Virtual Camera:** Creates and targets a dedicated `PhoneCam` `/dev/video*` loopback device (and persists `OBS Virtual Camera` + `PhoneCam` together in `/etc/modprobe.d/98-v4l2loopback.conf`), so OBS Studio can capture `PhoneCam` while simultaneously outputting to `OBS Virtual Camera`.
- **USB (ADB) & Wi-Fi Streaming:**
  - **USB:** Automatic `adb forward tcp:47470 tcp:47470` for low-latency streaming.
  - **Wi-Fi / Hotspot:** Connect directly via `phonecam <ip>:<port>` (e.g., `phonecam 192.0.0.2:47470`), or save a default fallback target in `~/.config/phonecam/target` and run via `systemd --user` (`phonecam.service`).
- **Full Multi-Sensor Hardware Support (`Camera2` + Physical Sensors):**
  - Exposes all physical rear lenses individually alongside logical `Back Auto` and `Front` (verified on Nothing Phone / `FroggerPro`: `Back Auto (5.6mm)`, `Back Ultra-Wide (1.6mm f/2.2)`, `Back Main (5.6mm f/1.9)`, `Back Telephoto (12.2mm f/2.9)`, and `Front (2.7mm f/2.2)`).
  - Supports **4K UHD (`3840×2160`)**, **Full Sensor 4:3 (`4096×3072` / `3280×2464`)**, **1080p Full HD (`1920×1080`)**, **720p**, plus **24 / 30 / 60 / 120 fps** (`CONSTRAINED_HIGH_SPEED_VIDEO` on supported main/telephoto sensors).
  - Hardware **H.264 High Profile** encoding (4–80 Mbps, BT.709 dataspace) with SPS/PPS caching and instant IDR sync on rotation/mirror changes, plus optional **MJPEG** mode.
  - Stock ISP tuning: **OIS + Morpho EIS Preview/Video Stabilization** (toggleable for zero-lookahead lowest latency), in-sensor zoom on physical streams, face-priority metering, tap-to-focus reticle, Torch, `EV` compensation & AE Lock, White Balance presets, Orientation lock, Mirror, and **Dim Screen** (`☾`).
- **Built-in Web Preview & Remote Control:** Open `http://<phone-ip>:47470/` (or `http://127.0.0.1:47470/` over ADB) in any browser to switch sensors, resolution, FPS, codec, and zoom.

---

## Requirements

- **Linux PC:** `gcc`, `make`, `ffmpeg`, `v4l2loopback` kernel module (`v4l2loopback-ctl`), and `adb` (Android `platform-tools`, for USB mode).
- **Phone:** Android 9.0+ (`minSdk 28`) with **USB Debugging** enabled for USB mode.

---

## Quick Setup

```bash
git clone https://github.com/Navaneeth-hacker/PhoneCam.git
cd PhoneCam
chmod +x setup.sh start.sh
./setup.sh                # or: ./setup.sh 192.0.0.2:47470
```

To auto-start on login and keep it running in the background:

```bash
systemctl --user enable --now phonecam.service
```

---

## Usage

**USB (ADB) or saved Wi-Fi target (`~/.config/phonecam/target`):**
```bash
phonecam
```

**Direct Wi-Fi / Hotspot link:**
```bash
phonecam 192.0.0.2:47470
# or:
phonecam --ip 192.0.0.2 --port 47470
```

**Custom Output Resolution / Device:**
```bash
phonecam --width 1920 --height 1080 --device /dev/video3
```

Then select **PhoneCam** as your camera in OBS Studio (Video Capture Device V4L2), Chrome, Discord, or Zoom.
