# Mercusys MC200 (EU V1) — OpenFW & Local PC Configurator

> Independent, cloud-free **OpenFW** firmware tools (`openfw/`) and Windows 11 local configurator (`mc200_pc_app/`) for the **Mercusys MC200 (EU/1.0)** IP camera (Ingenic `T23` + `SC2331` + `TMI8150B` PTZ/IR-Cut + `WQ9001` Wi-Fi).

- **Project Page:** https://wwns.github.io/mc200-openfw/
- **Releases:** https://github.com/wwns/mc200-openfw/releases

---

## Key Features

### 1. OpenFW (SD-Booted, Non-Destructive — Zero Flash Writes)
- **Live RTSP H.264 Stream (`openfw_rtsp`)** — `1080p @ 25 fps` (`live555` + `libimp.so`), JPEG snapshot on `SIGUSR1`, live ISP reload on `SIGUSR2`, and optional microSD segmented recording.
- **Embedded Web Control Panel (`openfw_web`, port `:80`)** — lightweight multi-threaded HTTP UI with live snapshot preview, PTZ controls + **Center**, IR-Cut Day/Night switch, ISP sliders (brightness, contrast, saturation, sharpness, flip/mirror), and SD/R2 config.
- **Silent High-Speed PTZ (`openfw_ptz`)** — `/dev/tmi8150b` driver integration tuned to `oem.config` (`24BYJ28_64`, `max_speed=440`, `ACC_AND_DEC_DISABLE=1`), quick homing (`init`), and exact factory centering (`center`).
- **LED Status Feedback (`boot_openfw.sh`)** — Red/Green GPIO (`43`/`42`) blink test during boot & PTZ calibration, switching to solid Green when ready.
- **Dropbear SSH (`:22`)** — full root shell over Wi-Fi (`WQ9001` `hawk_usb.ko`).

### 2. Windows 11 Local Configurator (`mc200_pc_app/`)
- **PySide6 + FastAPI** local desktop tool for configuring stock `MC200` cameras without the mobile app or vendor cloud.
- Offline SoftAP handshake verification (`device_confirm`) to avoid `max_time=10` lockout, Wi-Fi provisioning, RTSP/ONVIF `third_account` setup, PTZ, and masked JSONL diagnostics.

---

## Repository Structure

```text
├── openfw/
│   ├── src/
│   │   ├── openfw_rtsp.cpp    # RTSP H.264 server + snapshot + SD recording
│   │   ├── openfw_web.c       # Embedded HTTP UI & REST API (:80)
│   │   ├── openfw_ptz.c       # TMI8150B PTZ CLI (init/center/step/cont/rel/status)
│   │   └── openfw_ircut.c     # TMI8150B IR-Cut Day/Night CLI
│   ├── sd_stage/
│   │   ├── boot_openfw.sh     # SD boot script (Wi-Fi, SSH, ISP, RTSP, Web, PTZ, LEDs)
│   │   └── openfw.conf        # Default ISP/SD/R2 runtime config
│   └── auto_boot_openfw.ps1   # Serial U-Boot helper to boot from microSD
├── mc200_pc_app/              # Windows 11 PySide6 configurator + unit tests
├── docs/                      # GitHub Pages site
├── MC200_SCIAGA.md            # Hardware, flash layout & GPL SDK notes
└── MC200_ZWERYFIKOWANE_FUNKCJE.md  # Verified stock API & protocol matrix
```

---

## Quick Start (OpenFW from microSD)

1. Download `openfw-mc200-sd-v0.1.0.tar.gz` from [Releases](https://github.com/wwns/mc200-openfw/releases) and extract it to a FAT32 microSD card.
2. Create `wpa.conf` on the microSD card with your Wi-Fi credentials:
   ```text
   ctrl_interface=/var/run/wpa_supplicant
   network={
       ssid="YOUR_WIFI_SSID"
       psk="YOUR_WIFI_PASSWORD"
   }
   ```
3. Set your static IP/gateway in `boot_openfw.sh` (`CAM_IP`, `GW_IP`).
4. Boot via U-Boot / `auto_boot_openfw.ps1` (no flash partitions are modified).
5. Open `http://<CAM_IP>/` in a browser or `rtsp://<CAM_IP>/ch0` in VLC/ffplay.

---

## Safety Notes
- **No flash writes:** OpenFW runs purely from microSD + RAM (`/tmp/sd/`).
- **No private data:** All personal Wi-Fi configs, passwords, R2 keys, and flash dumps are excluded via `.gitignore`.
