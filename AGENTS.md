# Kontekst projektu: Mercusys MC200 (EU V1) — lokalny konfigurator PC i analiza API/FW

> Uwaga: Najnowszy rejestr metod zweryfikowanych na żywej kamerze (`192.168.77.21`) znajduje się w [MC200_ZWERYFIKOWANE_FUNKCJE.md](MC200_ZWERYFIKOWANE_FUNKCJE.md), a pełna analiza zrzutu `MC200_orig.bin` i GPL SDK w [MC200_SCIAGA.md](MC200_SCIAGA.md).

## 1. Cel projektu
1. Stworzenie aplikacji na **Windows 11** (`mc200_pc_app/` w **PySide6 + PyInstaller + NSIS**) do lokalnej konfiguracji i analizy API kamery **Mercusys MC200 (EU/1.0)** bez aplikacji mobilnej MERCUSYS i bez chmury producenta.
2. Analiza bezpieczeństwa i możliwości budowy otwartego firmware (zainstalowana wersja: `1.0.2 Build 250418 Rel.37970n`).

## 2. Środowisko deweloperskie i wnioski techniczne
- **OS (docelowy):** Windows 11, Windows PowerShell 5.1.
  - `curl` w PS 5.1 to alias `Invoke-WebRequest` — używać `curl.exe`.
  - PS 5.1 ma problemy z plikami `.ps1` w UTF-8 bez BOM; dla narzędzi pomocniczych używać **Pythona** (`subprocess.run`) lub bezpośredniego `kasa.exe`.
- **Linux (build):** kompilacja `.exe` (`PyInstaller --onefile`) pod Wine 64-bit (`Python 3.13.2` w `/home/dev/.wine_py313`) oraz instalator NSIS (`makensis installer.nsi`).
- **Python:** w środowisku użytkownika może występować `Python 3.15` (`python-kasa` działa poprawnie). Gotowa binarka `MercusysMC200.exe` jest w pełni standalone (`--onefile`).

## 3. Sprzęt, tabliczka znamionowa i firmware (potwierdzone / znane)
- **Model:** Mercusys `MC200` (`device_type: "MER.IPCAMERA"`, `device_info: "MC200 1.0 IPC"`, `manufacturer_name: "MERCUSYS"`).
- **Wersja sprzętowa / region:** `EU/1.0` (`hw_version: "1.0"`, `region: "EU"`).
- **Zasilanie i obudowa:** `9 V DC, 0.6 A`; brak portu Ethernet (RJ45), brak zewnętrznego portu debugowania, brak kodu QR ani indywidualnego PIN-u/hasła na etykiecie.
- **Dane zredagowane:** `S/N: [REDACTED_SN]`, `MAC: 08-8A-F1-XX-XX-XX`, `dev_id`/`hw_id`/`oem_id: [REDACTED]`.
- **Wnętrze PCB (zainstalowany dump `MC200_orig.bin` `1.0.2` vs GPL/Thingino `#1469`):**
  - SoC Ingenic `T23N`, sensor `SC2331`, pamięć SPI NOR Flash `XM25QH64D` (8 MB / 8192 kB, 3,3 V).
  - Rewizja w zrzucie `1.0.2`: moduł Wi-Fi **Espressif ESP32 SDIO** (`esp32.ko`) + `TMI8150B` SPI0 PTZ/IR-Cut.
  - Rewizja w GPL Dec 2025 / Thingino `#1469`: moduł Wi-Fi `WQ9001` USB (`hawk_usb.ko`).
- **Zainstalowane firmware:** `1.0.2 Build 250418 Rel.37970n` (`isp_sw_version: "1.0.2_Build_250418_Rel.37970n"`, `isp_version: 1`, brak baterii RTC — po restarcie wraca `2025-04-18 03:22:44`).
- **Kontekst bezpieczeństwa:** brak oficjalnych CVE wymieniających wprost `Mercusys MC200` (stan na grudzień 2026 r.), ale urządzenie dzieli protokół i komponenty z TP-Link Tapo. **Na czas analizy wersji `1.0.2` blokować dostęp kamery do internetu (WAN)**, żeby nie łączyła się z `iotCloud` i nie pobrała aktualizacji (wersje `1.1.3+` bez downgrade'u).

## 4. Sieć i porty w trybie SoftAP (`MC200_XXXX`)
- **Brama kamery:** `192.168.191.1` (PC otrzymuje `192.168.191.100`).
- **Porty:**
  - `80/TCP`: zamknięty (brak zwykłego HTTP / panelu WWW)
  - `443/TCP`: otwarty (HTTPS JSON API; `POST /` oraz `POST /stok=<TOKEN>/ds`)
  - `554/TCP`: otwarty (RTSP H.264 + `pcm_alaw` 8 kHz mono)
  - `2020/TCP`: otwarty (ONVIF SOAP XML — m.in. `SetSystemDateAndTime`)
  - `8800/TCP`: otwarty (własny binarny strumień aplikacji)
  - `22/TCP` (SSH), `23/TCP` (Telnet), `21443/TCP`: zamknięte

## 5. Jak zweryfikowano hasło SoftAP i protokół uwierzytelniania
- **Domyślne poświadczenia SoftAP (potwierdzone):** `username = "admin"`, `password = "TPL075526460603"` (publiczne hasło domyślne znane z `kennedn/tapo-onboarding`).
- **Metoda weryfikacji offline (0 zmarnowanych prób `max_time=10`):**
  1. Pojedyncze `POST https://192.168.191.1/` (`handshake1`) z `cnonce`, `encrypt_type = "3"`, `username = "admin"`.
  2. Kamera zwraca `error_code: -40413`, `code: -40401`, `time`, `max_time: 10`, klucz RSA 512-bit, `nonce` i `device_confirm`.
  3. **Offline** porównać pierwsze 64 znaki `device_confirm`:
     ```text
     SHA256(cnonce + SHA256(password).upper() + nonce).upper() + nonce + cnonce == device_confirm
     ```
  4. Dopiero po trafieniu offline logować się przez `python-kasa` (`DeviceFamily.SmartIpCamera` -> `SmartCamDevice`).
- **KLUCZOWE WYMAGANIE (ochrona przed blokadą):** reużywać sesję `stok` i natychmiast przerywać próby po błędzie uwierzytelniania (brak pętli retry; `max_time: 10`).
- **Szczegół protokołu:** w `multipleRequest` pole czasu pisze się `request_time_milis` (jedno `l`).

## 6. Pełna lista `app_component_list` (41 komponentów)
```text
sdCard(v1), timezone(v1), timeFormat(v1), system(v3), led(v1), playback(v6),
detection(v3), alert(v2), firmware(v2), account(v2), quickSetup(v1), ptz(v1),
video(v3), lensMask(v2), lightFrequency(v1), dayNightMode(v1), osd(v3), record(v1),
videoRotation(v1), audio(v3), diagnose(v1), msgPush(v3), deviceShare(v1),
tamperDetection(v1), patrol(v1), tapoCare(v1), targetTrack(v1), blockZone(v1),
personDetection(v2), babyCryDetection(v1), needSubscriptionServiceList(v1), nvmp(v1),
detectionRegion(v2), recordDownload(v1), iotCloud(v1), upnpc(v2), staticIp(v2),
relayPreConnection(v1), cipcV2Relay(v1), panoramicView(v1), manualAlarm(v1)
```

## 7. Zasady bezpieczeństwa i architektury
- Nie hardkodować prywatnych haseł użytkownika ani tokenów (`profiles.json`, `logs/`, `.env*` muszą być ignorowane).
- Nie implementować automatycznego wgrywania firmware przez moduł `firmware` (ryzyko uceglenia).
- Do aplikacji PC trafiają **wyłącznie** zweryfikowane funkcje (np. **bez** `H265`, **bez** `30 fps`, **bez** `setClockStatus` przez HTTPS `443`).
