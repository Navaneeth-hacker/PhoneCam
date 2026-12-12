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
- **Seamless Camera Controls:**
  - Switch between Back, Front, and multi-lens cameras (`⇄` flip, long-press for lens picker) without dropping the `/dev/video*` device
  - Resolution & FPS picker (`640×480`, `1280×720`, `1920×1080`; `24`/`30`/`60` fps; JPEG quality `40–98%`)
  - Pinch-to-zoom & tap-to-focus reticle
  - Torch / Flash toggle (`⚡`)
  - Exposure compensation (`EV`) & AE Lock
  - Orientation lock (`Auto` / `Landscape` / `Portrait`) & horizontal mirror
  - Battery-saving **Dim Screen** mode (`☾`) with foreground camera service (`StreamService`)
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
