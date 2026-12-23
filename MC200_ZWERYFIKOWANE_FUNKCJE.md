# Mercusys MC200 (EU V1, `1.0.2 Build 250418`) — Rejestr Zweryfikowanych Funkcji

> Zasada: Do aplikacji PC i OpenFW trafiają **wyłącznie** funkcje z sekcji **1 (Potwierdzone na żywej kamerze)**. Każdy nowy wpis trafia tu dopiero po teście na urządzeniu lub twardej weryfikacji w `bin/main`.

---

## 1. DZIAŁA (potwierdzone na żywej kamerze `192.168.77.21`)

| Obszar | Metoda / Protokół | Potwierdzony wynik | Uwagi |
|---|---|---|---|
| **Auth HTTPS (`443/TCP`)** | `python-kasa` (`SmartCamDevice`, `encrypt_type: ["3"]`) | `connect_success` (`error_code: 0`) | Sesja `stok`, limit `max_time: 10`, wzór `device_confirm` zweryfikowany |
| **Informacje urządzenia** | `getDeviceInfo` (`device_info: ["basic_info", "info"]`) | `error_code: 0` | Model `MC200`, `1.0.2 Build 250418 Rel.37970n`, `hw_version: 1.0` |
| **Sieć / Wi-Fi** | `getConnectionType`, `wifi scan` | `error_code: 0` | Zwraca SSID, `rssiValue`, listę sieci 2.4 GHz (`auth=4, encryption=3`) |
| **Lista komponentów** | `getAppComponentList` (`app_component: "app_component_list"`) | `error_code: 0` | Zwraca 41 modułów |
| **Konto RTSP/ONVIF** | `getThirdAccount`, `changeThirdAccount` | `error_code: 0` | Wymaga `passwd` (MD5 upper) + `ciphertext` (RSA-1024); hasło bez `$`; po pierwszym zapisie wymagany restart kamery |
| **RTSP (`554/TCP`)** | `rtsp://<user>:<pass>@<IP>:554/stream1` i `/stream2` | Działa z `ffmpeg` (`H264`) | Tylko **`H264`** (`stream1` = 1080p, `stream2` = 720p) |
| **ONVIF (`2020/TCP`)** | `GetSystemDateAndTime`, `GetCapabilities` | `200 OK` | Obsługa Media (`RTP_RTSP_TCP`), PTZ, Events, Imaging, Analytics, Audio |
| **Wideo (odczyt)** | `getVideoConf`, `getVideoCapability` | `error_code: 0` | `H264`, bitrate `256..2048` kbps, FPS: `15` (`65551`), `20` (`65556`), `25` (`65561`) |
| **Harmonogram nagrywania (odczyt i zapis)** | `getRecordPlan`, `setRecordPlan` (`record_plan: ["chn1_channel"]`) | `error_code: 0` | `enabled` (`on`/`off`), dni tygodnia (`["0000-2400:2"]` = po zdarzeniu; `1` = ciągłe) |
| **Reguły alertów (odczyt i zapis)** | `getAlertConfig`/`setAlertConfig`, `getAlertPlan`/`setAlertPlan` | `error_code: 0` | `chn1_msg_alarm_info` (`enabled`, `sound_alarm_enabled`, `light_alarm_enabled`, `alarm_volume`), `chn1_msg_alarm_plan` (`enabled`, `alarm_plan_1: "0000-2359,127"`) |
| **Konfiguracja detekcji (odczyt i zapis)** | `getDetectionConfig`/`setDetectionConfig`, `getPersonDetectionConfig`, `getTamperDetectionConfig` | `error_code: 0` | `motion_det`: `enabled`, `people_enabled`, `sensitivity`, `digital_sensitivity` |
| **Przełączniki `python-kasa`** | `led`, `motion_detection`, `person_detection`, `baby_cry_detection`, `tamper_detection`, `state` | `set_feature_success` | Uwaga: samo `tamper_detection=true` nie zapisuje alertu w `getLastAlarmInfo` bez chmury/reguł `alert` |
| **Pan / Tilt (`python-kasa`)** | `pan_left`, `pan_right`, `tilt_up`, `tilt_down` | Działa na kamerze | Moduł `PanTilt` (`TMI8150B` SPI) |
| **Ostatni alarm (odczyt)** | `getLastAlarmInfo` (`system: ["last_alarm_info"]`) | `error_code: 0` | Zwraca `last_alarm_type`, `last_alarm_time` |
| **OSD (odczyt i zapis)** | `getOsd`, `setOsd` (`OSD: ["date", "week", "label_info_1"]`) | `error_code: 0` | Zwraca i ustawia `enabled`, `text` (`label_info_1`) |
| **Obrót / przełącznik obrazu** | `getRotationStatus` (`image: ["switch"]`) | `error_code: 0` | Zwraca `flip_type`, `rotate_type`, `ldc`, `night_vision_mode`, `image_scene_mode` |
| **Tryb Dzień/Noc (odczyt i zapis)** | `getDayNightModeConfig`, `setDayNightModeConfig` (`image.common`) | `error_code: 0` | `inf_type` (`auto`/`on`/`off`), `light_freq_mode` (`50`) — do zmiany jasności/kontrastu/nasycenia/ostrości **używać `setImageCommonConfig`** |
| **Obraz ISP (jasność, kontrast, nasycenie, ostrość)** | `getImageConfig` + `setImageCommonConfig` (`image.common`) | `error_code: 0`, **działa na żywo** | Potwierdzone na żywej kamerze (`luma: "20"`, `saturation: "10"` — natychmiast zmienia obraz; `setDayNightModeConfig` tylko zapisywało wartość bez odświeżenia ISP) |
| **Tryb Prywatny (odczyt i zapis)** | `getLensMaskConfig`, `setLensMaskConfig` (`lens_mask: ["lens_mask_info"]`) | `error_code: 0` / działa | Zwraca i ustawia `enabled` (`on`/`off`) |
| **Syrena / Alarm ręczny** | `doManualAlarm` | Działa na kamerze | Odtwarza alarm w pętli (chwilowe przerwy/wznowienia między cyklami dźwięku) |
| **Obrót 180° (zapis)** | `setRotationStatus` | Działa na kamerze | Steruje `flip_type` (`off` / `center`) |
| **Audio (odczyt i zapis)** | `getAudioConfig`, `setMicrophoneVolume`, `setSpeakerVolume` | `error_code: 0` | `G711alaw` 8 kHz, `volume` `0..100`, `mute`, `noise_cancelling` |
| **Śledzenie ruchu (odczyt i zapis)** | `getTargetTrackConfig`, `setTargetTrackConfig` (`target_track.target_track_info`) | `error_code: 0` | Zwraca i ustawia `enabled` (`on`/`off`), `track_mode: "pantilt"`, `back_time: "30"` |
| **Patrol (odczyt)** | `getPatrolStatus` (`patrol: {"get_patrol_status": {}}`) | `error_code: 0` | Zwraca `patrol.patrol.value` (`["off"]`) |
| **Karta microSD (odczyt)** | `getSdCardStatus` (`harddisk_manage: {"table": ["hd_info"]}`) | `error_code: 0` | Zwraca `hd_info_1`: `status` (`normal`/`unformatted`), `detect_status`, `rw_attr` (`rw`), `free_space` (`6.3GB`), `video_total_space` |
| **Karta microSD (formatowanie)** | `formatSdCard` (`harddisk_manage: {"format_hd": "1"}`) | `error_code: 0` | Potwierdzone na żywo: karta przeszła z `unformatted` na `status: "normal"`, `rw_attr: "rw"`, `6.3GB` wolne |
| **Presety PTZ (odczyt i zapis)** | `getPresetConfig`, `addMotorPostion`, `motorMoveToPreset`, `deletePreset` | `error_code: 0` | Pełny cykl: odczyt, zapis (`id`/`name`), ruch do presetu i usuwanie |
| **Strefa czasowa i odczyt zegara** | `getTimezone`, `setTimezone`, `getClockStatus` | `error_code: 0` | `Europe/Warsaw`, `UTC+01:00`, `timing_mode`: `"ntp"` / `"manual"` |
| **ONVIF czas (zapis)** | `SetSystemDateAndTime` (`2020/TCP`) | `200 OK` | Działa (również ręczne ustawienie); po restarcie wraca data firmware (brak baterii RTC) |
| **SoftAP onboarding (`192.168.191.1`)** | `handshake1` + weryfikacja offline `device_confirm` | `error_code: 0` (`Handshake2 complete`) | Publiczne domyślne hasło ekosystemu Tapo/Mercusys (`TPL075526460603`), wzór: `SHA256(cnonce + SHA256(pw).upper() + nonce).upper()` (0 zmarnowanych prób `max_time=10`) |

---

## 2. NIE DZIAŁA / NIEOBSŁUGIWANE (potwierdzone błędami)

| Funkcja / Parametr | Zwrócony błąd | Przyczyna (zweryfikowana) |
|---|---|---|
| **Kodek `H265` na `stream1`** | RTSP `406 (Not Acceptable)` | SoC Ingenic **T23N** (VPU Helix) ma sprzętowy enkoder tylko dla **H.264** i JPEG |
| **30 fps (`65566`) / 60 Hz trick** | `setFrameRate` → `-40106` | Wersja EU `1.0.2` obsługuje maks. **25 fps** (`65561`) |
| **Surowe `get`** | `-40210` | Każda sekcja ma własną metodę (`getOsd`, `getThirdAccount`, itd.) |
| **`getOsdConfig`, `getVideoRotation`, `getDayNightMode`** | `-40210` | Nazwy dla MC200 to `getOsd`, `getRotationStatus`, `getDayNightModeConfig` (do sprawdzenia w sekcji 3) |
| **Telnet / SSH w stock `1.0.2`** | Brak w `/bin`, `/usr/bin`, `/usr/sbin` | Brak demona konsoli w fabrycznym `SquashFS` |
| **`setClockStatus` (HTTPS `443`)** | `unsupported method` / `-40106` | Nie istnieje w `bin/main` — do ręcznego ustawienia czasu służy **ONVIF `SetSystemDateAndTime`** (`2020/TCP`) lub lokalny NTP (np. na MikroTiku) |

---

## 3. DO ZWERYFIKOWANIA (opcjonalnie)

- `getSdCardFormatStatus` (postęp formatowania — opcjonalnie podczas kolejnego formatowania)
- `setRecordPlan` (włączenie/wyłączenie harmonogramu nagrywania na microSD)
- `cruiseStop` / `stopMove` (zatrzymanie ruchu silników)
