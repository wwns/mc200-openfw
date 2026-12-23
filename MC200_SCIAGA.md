# Ściąga techniczna: Mercusys MC200 (EU V1) — Sprzęt, Flash, GPL SDK i Otwarte Firmware

> Dokument opracowany na podstawie statycznej analizy pełnego zrzutu `MC200_orig.bin` (`8 388 608 B`, `1.0.2 Build 250418 Rel.37970n`) oraz drzewa GPL `CAMERA_NVMP/`.

---

## 1. Sprzęt (Twoja kamera `1.0.2` vs profil `ALL` w paczce GPL)

| Element | Rzeczywisty sprzęt (`MC200_orig.bin` / Twoja kamera) | Profil `ALL` w `CAMERA_NVMP/` (nowsza rewizja) | Uwagi praktyczne |
|---|---|---|---|
| **SoC** | **Ingenic T23N** (`MIPS32_R1`/`r2` Little Endian, 1200 MHz `APLL_1200M`) | Ingenic T23N (`isvp_t23n_sfcnor`) | Identyczny SoC i U-Boot (`Pike`) |
| **RAM** | **64 MB DDR2 SIP** (`M14D5121632A` @ 588 MHz) | 64 MB DDR2 @ 588 MHz | Podział: `mem=41M@0x0` (Linux) + `rmem=23M@0x2900000` (ISP/VPU) + `16 MiB zram0` |
| **Flash** | **8 MB SPI NOR** (`0x800000`, `jz-sfc`) | SPI NOR (`CONFIG_MTD_JZ_SFC_NOR=y`) | 46 obsługiwanych kości (W25Q64, GD25Q64C, XM25QH64, MX25L64 itd.) |
| **Sensor** | **SmartSens SC2331** (`sensor_sc2331_t23.ko`, I2C `0x30`, `sc2331-t23.bin`) | SmartSens SC3332P (`SENSOR=sc3332p`) | Przy budowie OpenFW **musimy użyć `sc2331`**! |
| **Wi-Fi** | **Espressif ESP32 (SDIO)** (`esp32.ko`, `sdio:c*v6666d3333*` / `2222`) | Wuqi WQ9001 USB (`hawk_usb.ko`) | `esp32.ko` tworzy interfejs `esp0` (Ethernet-over-SDIO, **nie** `nl80211`) |
| **PTZ + IR-Cut** | **TMI8150B po SPI0** (`spi_tmi8150b_ir_cut.ko` + `spi_tmi8150b_motor.ko`) | Wyłączone (`# CONFIG_SPI is not set`, `# CONFIG_X_MOTOR`) | Własne jądro **musi mieć włączone `CONFIG_SPI` + `jz_spi` + `tmi8150b`**! |
| **Audio** | Wbudowany kodek T23 (`audio.ko`), głośnik `PB(31)` | Wbudowany kodek T23 | `AudioSources=1`, `AudioOutputs=1`, próbkowanie 8 kHz |

### Pinout GPIO i magistrale płyty `Pike` (`sdk/soc/T23/linux-3.10.14/.../isvp/Pike/board.h`)
* **UART1 (konsola):** `PB23` / `PB24` (`console=ttyS1,115200n8`)
* **I2C0 (sensor):** `PA12` (SDA), `PA13` (SCL) @ 100 kHz; reset sensora `PA18`, pwdn `PA19`
* **SPI0 (TMI8150B PTZ/IR-Cut):** `PB15..18` / `PB27..30` (`tmi8150b` CS0 @ 4 MHz)
* **MMC0 (karta microSD `/dev/mmcblk0`):** `PB0..5` (`MSC0_D0..D3/CLK/CMD`), detekcja `PB27` (active low), zasilanie `PB28` / `GPIO 60`
* **MMC1 (SDIO Wi-Fi ESP32):** `PC2..7` (`MSC1`), `WL_WAKE_HOST=PC8`, `WL_REG_EN=PC9`
* **Diody / oświetlenie / audio:** Zielona LED `GPIO 42`, Czerwona LED `GPIO 43`, IR LED `GPIO 49`, Biała LED `GPIO 50` (active low), IR-CUT `GPIO 57`, Wzmacniacz głośnika `PB31` (`GPIO 63`), Reset Wi-Fi `GPIO 62`

---

## 2. Mapa partycji 8 MB SPI NOR (`MC200_orig.bin`)

Tablica `tp_header` (`0x070000`, magic `0x55AA9DD1`, model `"MC200 1.0"`):

| Offset | Rozmiar | Partycja | Zawartość i uwagi |
|---|---|---|---|
| `0x000000`–`0x02D800` | `182 KiB` | `mtd0` `factory_boot` | **SPL** (`0x00000`–`0x06800`) + **U-Boot 1. fazy** (`0x06800`, load `0x80100000`) |
| `0x02D800`–`0x030000` | `10 KiB` | `mtd1` `factory_info` | **UNIKALNE DANE EGZEMPLARZA** (`M1CT` + JSON: `mac`, `hwId`, `oemId`, `devId`, `region`) — **NIE NADPISYWAĆ!** |
| `0x030000`–`0x040000` | `64 KiB` | `mtd2` `art` | `0x030100` tar.gz: `isp.config`, `oem.config`, `encrypt_key`, `sc2331-t23.bin`, kalibracja radio |
| `0x040000`–`0x050000` | `64 KiB` | `mtd3` `config` | `NVMP-CONFIG` (2 kopie po 32 KiB — ustawienia aplikacji TP-Link/Mercusys) |
| `0x050000`–`0x070000` | `128 KiB` | `mtd4` `normal_boot` | **U-Boot 2. fazy** (`0x050000`, load `0x820A0000`, weryfikacja podpisu `VF:`) |
| `0x070000`–`0x070200` | `512 B` | `tp_header` | Nagłówek tablicy partycji i rozmiarów |
| `0x070200`–`0x1C0000` | `1343.5 KiB` | `mtd5` `kernel` | uImage LZMA (`mips Ingenic Linux-3.10.14`, Load `0x80010000`, Entry `0x803314F0`, rozmiar `1 310 831 B`) |
| `0x1C0000`–`0x3D0000` | `2112 KiB` | `mtd6` `rootfs` | SquashFS v4 XZ (64K); w oryginale pierwsze 512 B zaszyfrowane AES-CFB1 (`ENCRYPT_ROOTFS_HEADER`) |
| `0x3D0000`–`0x770000` | `3712 KiB` | `mtd7` `rootfs_data` (`sp_rom`) | SquashFS v4 XZ (niezaszyfrowany, `3 329 272 B`, 93 inody) + backup tar.gz pod `0x6FD1F8` |
| `0x770000`–`0x7F0000` | `512 KiB` | `mtd8` `user_record` | JFFS2 (w oryginale montowany pod `/tmp/usr_def_audio`; w OpenFW idealny na trwały `/overlay`!) |
| `0x7F0000`–`0x800000` | `64 KiB` | `mtd9` `verify` | Kopia `0x070000`–`0x080000` |

> **Ważne dla OpenFW:** W oryginalnym `/etc/preinit` nakładka `/overlay` jest montowana jako **RAM `tmpfs`** (nietrwała po restarcie). W otwartym firmware możemy zamontować `mtd8` (`0x770000`, 512 KiB JFFS2) jako trwały `/overlay`.

---

## 3. Toolchain i kompilacja własnych programów (np. Cloudflare R2 w C)

* **Ścieżka kompilatora:**
  `CAMERA_NVMP/sdk/soc/T23/toolchain/mips-gcc540-glibc222-64bit-r3.3.0.smaller/bin/mips-linux-uclibc-gnu-gcc`
* **Wersja:** `GCC 5.4.0` (`Ingenic r3.3.0-gcc540`)
* **ABI docelowe (ZWERYFIKOWANE na `/bin/main`):**
  * `ELF 32-bit LSB executable, MIPS, MIPS32 rel2, interpreter /lib/ld-uClibc.so.0` (**Little Endian + uClibc `0.9.33.2`**!)
  * **Uwaga:** używaj **`mips-linux-uclibc-gnu-gcc`** (wrapper z `-muclibc`), a **nie** `mips-linux-gnu-gcc` (ten celuje w `glibc 2.22` i nie uruchomi się na kamerze).
  * **C++:** rootfs ma `libstdc++.so.6.0.17`, a toolchain `6.0.21` — przy C++ używaj `-static-libstdc++` lub `-static`.
  * **TLS/HTTPS (Cloudflare R2):** w C najlepiej linkować statycznie z `mbedTLS` (lub dynamicznie z `libmbedtls.so.12` / `libmbedcrypto.so.3` obecnymi w systemie) i wysyłać segmenty MP4 bezpośrednio z karty microSD (`/dev/mmcblk0p1`).

---

## 4. Bloby z `MC200_orig.bin`, które zachowujemy dla OpenFW

Wszystkie `.ko` mają `vermagic: 3.10.14 preempt mod_unload MIPS32_R1 32BIT`:
1. **Video/ISP:** `tx-isp-t23.ko` (`isp_clk=200000000 isp_clka=600000000 direct_mode=1 ivdc_mem_line=972 isp_memopt=1` + `echo 50 972 > /proc/jz/helix/param`), `sinfo.ko`, `sensor_sc2331_t23.ko`, `sc2331-t23.bin`, oraz biblioteki userspace `libimp.so`, `libsysutils.so`, `libalog.so`.
2. **Wi-Fi:** `esp32.ko` (wymaga `mmc_core.ko` + `jzmmc_v12.ko` oraz `esp0`).
3. **PTZ / IR-Cut:** `spi_tmi8150b_ir_cut.ko` + `spi_tmi8150b_motor.ko` (parametry `CONFIG_X_MOTOR_*` / `CONFIG_Y_MOTOR_*`).
4. **Audio:** `audio.ko` (`spk_gpio=-1`).

### Budżet pamięci dla OpenFW (`7.0 MiB` OS Flash / `41 MiB` Linux RAM)
* Wyrzucenie własnościowego `/bin/main` (`3.51 MB`), `libstdc++` (`960 KB`), `libaudioProcess.so` (`765 KB`), `libudt.so`, `etc/OSD/*` i plików `.g711` zwalnia **~2,5–3,5 MiB skompresowanego miejsca** w Flashu!
* To z ogromnym zapasem wystarcza na lekki serwer RTSP (np. `prudynt-t`), detekcję ruchu `IMP_IVS_Move`, zapis na microSD, SSH (`dropbear`), panel WWW oraz nasz lekki klient **Cloudflare R2 (S3)** w C.

---

## 5. Ściąga API kamery `1.0.2` (HTTPS `443`, RTSP `554`, ONVIF `2020`)

* **Transport `443/TCP`:** `encrypt_type: ["3"]` (RSA-512 + AES), sesja `POST /stok=<TOKEN>/ds`, wzór `device_confirm`:
  `SHA256(cnonce + SHA256(password).upper() + nonce).upper() + nonce + cnonce`
* **Limit prób:** `max_time: 10` — zawsze utrzymywać jedną sesję `stok` i przerywać po pierwszym błędzie hasła.
* **Format w `python-kasa`:** `SmartProtocol.query()` przyjmuje `{nazwa_metody: parametry}` (np. `{"getAppComponentList": {}}` lub `{"multipleRequest": {"requests": [...]}}`).
* **Konto RTSP/ONVIF (`third_account`):** odczyt `getThirdAccount`, zapis **`changeThirdAccount`** (`user_management.change_third_account`: `username`, `passwd` = MD5 uppercase, `ciphertext` = Base64(RSA-1024 PKCS1v15)). **Uwaga praktyczna (potwierdzona na żywo):** hasło RTSP bez znaków specjalnych (np. `$`), a po pierwszym ustawieniu konta warto zrestartować kamerę (`reboot`), żeby serwer RTSP na pewno przeładował poświadczenia.
* **Strumienie i porty:**
  * `rtsp://<user>:<pass>@<IP>:554/stream1` (1080p) oraz `/stream2` (substream)
  * ONVIF: `http://<IP>:2020/onvif/service` (Media, PTZ, Events, Imaging, Analytics)
* **Wybrane potwierdzone nazwy metod z `dsd_convert.json` (łącznie 453 metody):**
  * **OSD / Obraz / Dzień-Noc:** `getOsd` / `setOsd`, `getRotationStatus` / `setRotationStatus`, `getDayNightModeConfig` / `setDayNightModeConfig`, `getNightVisionModeConfig` / `setNightVisionModeConfig`, `getLensMaskConfig` / `setLensMaskConfig`
  * **Karta SD / Nagrywanie:** `getSdCardStatus`, `formatSdCard`, `getRecordPlan` / `setRecordPlan`, `getCircularRecordingConfig` / `setCircularRecordingConfig`
  * **PTZ:** `motorMove`, `relativeMove`, `absoluteMove`, `stopMove`, `manualCalibrate`, `getPtzStatus`, `getPresetConfig`, `addMotorPostion`, `motorMoveToPreset`
  * **LED / Alarm:** `getLedStatus` / `setLedStatus`, `doManualAlarm`, `getAlertConfig` / `setAlertConfig`
