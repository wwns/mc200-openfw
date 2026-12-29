# Mercusys MC200 (EU V1) — OpenFW & Local PC Configurator

> Independent, cloud-free **OpenFW** firmware tools (`openfw/`) and Windows 11 local configurator (`mc200_pc_app/`) for the **Mercusys MC200 (EU/1.0)** IP camera (Ingenic `T23` + `SC2331` + `TMI8150B` PTZ/IR-Cut + `WQ9001` Wi-Fi).

- **Project Page:** https://wwns.github.io/mc200-openfw/
- **Releases:** https://github.com/wwns/mc200-openfw/releases

---

## Key Features

### 1. OpenFW (microSD Boot or Autonomous SPI `mtd7` Runtime)
- **Live RTSP H.264 + PCMA Audio (`openfw_rtsp`)** — `1080p @ 15/25/30 fps` + `8 kHz` PCMA audio (`/ch0`), `15 fps` RAM MJPEG (`/stream.mjpg`), JPEG snapshot on `SIGUSR1`, live ISP reload on `SIGUSR2`, and scheduled/motion-triggered microSD recording (`REC_*` / `MOT_*`).
- **Stitch Pro Web UI (`openfw_web`, port `:80`)** — dark NVR console with `1x–9x` digital zoom, Day/Night + independent IR LED (`GPIO 49`), continuous Siren (`GPIO 63`), Mic/Speaker volume, world-anchored `tan(θ)` IVS motion zones (1–3 zones), proportional PTZ tracking, zone Patrol, Privacy blackout + 360° scan, and SD/R2 schedule controls.
- **Cloudflare R2 Uploader (`openfw_r2`)** — SigV4 HTTPS uploads with `r2_prefix`, All vs Motion-only mode, schedule window, built-in SNTP clock sync, and retry backoff.
- **Safe SPI OTA (`openfw_flash`)** — update `mtd7` (`rootfs_data`) over Wi-Fi (`POST /api/flash_mtd7`) from the Windows 11 PC app or automatically from microSD (`openfw_mtd7.squashfs`), while keeping `mtd0` (`factory_boot`) untouched for UART recovery.
- **Rescue SoftAP Fallback (`softap_watchdog.sh` + `openfw_dhcpd`)** — if `wlan0` cannot connect within ~35s (e.g. after moving to a new location), the camera starts **`MC200-OpenFW`** (WPA2: **`openfw1234`**) at **`http://192.168.4.1`** so you can scan and switch to a new 2.4 GHz network. See [WIFI_SOFTAP_GUIDE.md](WIFI_SOFTAP_GUIDE.md).
- **Dropbear SSH (`:22`)** — full root shell over Wi-Fi.

### 2. Windows 11 PC App (`mc200_pc_app/`)
- **PySide6** desktop app (`MercusysMC200.exe` / `MercusysMC200_Setup.exe`) with an **`OpenFW :80` / `Stock :443` mode switcher**.
- Parallel `/24` **LAN scanner**, live MJPEG preview with `1x–9x` zoom, mouse-drawn world-anchored zones (`tan(θ)`), **live RTSP PCMA audio** (`winmm.dll`), PNG snapshots, motion beep alerts, SD/R2 scheduling, and one-click Wi-Fi `mtd7` SPI flashing.

---

## Repository Structure

```text
├── openfw/
│   ├── src/
│   │   ├── openfw_rtsp.cpp    # RTSP H.264 + PCMA, MJPEG, IVS/Patrol, SD rec
│   │   ├── openfw_web.c       # Embedded HTTP UI, REST API (:80) & Wi-Fi OTA
│   │   ├── openfw_r2.c        # Cloudflare R2 SigV4 uploader + SNTP
│   │   ├── openfw_flash.c     # Safe MTD erase/write/verify flasher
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

## Persistent SSH Password & SPI OTA Updates

### Changing the SSH `root` password persistently
Because `/etc` is bind-mounted in RAM (`/tmp/etc`), running `passwd` alone only changes the password until reboot. To persist a new SSH password across reboots:
```sh
passwd
grep "^root:" /etc/passwd > /tmp/usr_def_audio/root_passwd.line
[ -f /tmp/sd/root_passwd.line ] && grep "^root:" /etc/passwd > /tmp/sd/root_passwd.line
sync
```

### Updating `mtd7` (`rootfs_data`) without UART
- **Via Wi-Fi (PC App or `curl`):** Use **Wgraj OpenFW (mtd7) do SPI przez Wi-Fi** in `MercusysMC200.exe` (or `POST /api/flash_mtd7` with raw SquashFS binary).
- **Via microSD:** Copy the SquashFS image to `/tmp/sd/openfw_mtd7.squashfs` and reboot — it flashes, verifies byte-by-byte, renames to `.done`, and reboots automatically.

---

## Safety Notes
- **UART recovery preserved:** `mtd0` (`factory_boot`, `slp` → `isvp_t23#`) is never modified by `openfw_flash`, keeping UART recovery intact.
- **No private data:** All personal Wi-Fi configs, passwords, R2 keys, and flash dumps are excluded via `.gitignore`.
