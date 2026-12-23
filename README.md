# Mercusys MC200 (EU V1) — OpenFW & Local PC Configurator

Custom lightweight **OpenFW** tools (`openfw/`) and Windows 11 local configuration app (`mc200_pc_app/`) for the **Mercusys MC200 (EU/1.0)** IP camera (Ingenic `T23` + `SC2331` + `TMI8150B` PTZ/IR-Cut + `WQ9001` Wi-Fi).

## Structure
- `openfw/src/` — C/C++ daemons and utilities cross-compiled for `T23` uClibc:
  - `openfw_rtsp.cpp` — RTSP H.264 stream (`live555` + `libimp.so`), JPEG snapshot (`SIGUSR1`), live config reload (`SIGUSR2`), SD segment recording
  - `openfw_web.c` — Lightweight embedded HTTP UI (`:80`) for live preview, PTZ, IR-Cut, camera ISP settings, and SD/R2 config
  - `openfw_ptz.c` — `/dev/tmi8150b` PTZ controller (`init`, `center`, `step`, `cont`, `rel`, `status`)
  - `openfw_ircut.c` — `/dev/tmi8150b_ir_cut` Day/Night filter switcher
- `openfw/auto_boot_openfw.ps1` — Serial U-Boot helper to boot OpenFW from microSD without modifying flash
- `mc200_pc_app/` — PySide6 desktop configurator for Windows 11
- `MC200_SCIAGA.md`, `MC200_ZWERYFIKOWANE_FUNKCJE.md` — Hardware and API analysis notes
