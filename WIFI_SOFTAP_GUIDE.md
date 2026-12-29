# Mercusys MC200 OpenFW — Ściągawka: Przenoszenie kamery i tryb ratunkowy Wi-Fi (SoftAP)

> **EN summary:** If you move the camera to a new location out of range of your saved Wi-Fi, wait ~35–40s for the **Red + Green** LEDs, connect to **`MC200-OpenFW`** (WPA2 password: **`openfw1234`**), open **`http://192.168.4.1`**, scan your new 2.4 GHz network in the Wi-Fi Wizard, and save & reboot.

---

## 1. Przenoszenie kamery do nowej lokalizacji (bez kabli i bez UART)

Gdy kamera po włączeniu przez **~35 sekund** nie połączy się z zapisaną siecią Wi-Fi (albo straci połączenie na >35 s), automatycznie uruchamia **tryb ratunkowy SoftAP**:

- **Nazwa sieci Wi-Fi (SSID):** `MC200-OpenFW`
- **Hasło (WPA2-PSK):** `openfw1234`
- **Adres panelu WWW:** `http://192.168.4.1`
- **Sygnalizacja LED:** zapalają się **jednocześnie dioda czerwona i zielona** (tryb ratunkowy AP)

### Krok po kroku:
1. Podłącz kamerę do zasilania w nowym lokalu i poczekaj ok. **35–40 sekund**.
2. Na telefonie lub laptopie połącz się z siecią Wi-Fi **`MC200-OpenFW`** (hasło: **`openfw1234`**).
3. Otwórz w przeglądarce **`http://192.168.4.1`**.
4. Wejdź w **Kreator Sieci i Wi-Fi** → kliknij **Skanuj Wi-Fi**.
5. Wybierz docelową sieć **2.4 GHz**, wpisz hasło, ustaw tryb **DHCP** (lub statyczne IP) i kliknij **Zapisz i uruchom ponownie**.
6. Po restarcie kamera połączy się z nowym routerem (zielona dioda).

> **Uwaga:** Jeśli przed wyjściem z domu wiesz już, jakie SSID i hasło ma nowa sieć, możesz wpisać je w Kreatorze Wi-Fi jeszcze w domu — po przeniesieniu kamera połączy się z nową siecią od razu po starcie.

---

## 2. Wymagania sieci Wi-Fi
- **Pasmo:** wyłącznie **2.4 GHz** (kanały 1–13; moduł `WQ9001` nie obsługuje 5 GHz).
- **Szyfrowanie:** `WPA-PSK` / `WPA2-PSK` (AES/CCMP) lub sieć otwarta.
- **PMF (`802.11w` / Management Frame Protection):** na routerach MikroTik / Wi-Fi 6 (AX) ustawić `allowed` lub `disabled` (nie `required`, ponieważ `wpa_supplicant` z `1.0.2` nie wspiera wymuszonego PMF).
- **DHCP:** upewnij się, że router/bridge na docelowym SSID ma włączony serwer DHCP (lub ustaw ręcznie statyczne IP w Kreatorze Sieci).

---

## 3. Diagnostyka przez przeglądarkę (`/api/logs`)
OpenFW udostępnia pod adresem `http://<IP_KAMERY>/api/logs` (lub `http://192.168.4.1/api/logs` w trybie SoftAP) podgląd logów systemowych tylko do odczytu:
- `openfw_rtsp.log`, `openfw_mac.log`, `openfw_dhcp.log`, `softap_watchdog.log`, `openfw_r2.log`, `openfw_tunnel.log`
- wynik `ps`, `lsmod`, `df -h`, `free`.

---

## 4. Jak działa pamięć ustawień i MAC w OpenFW `v0.3.1`
- **Fabryczny MAC:** przy starcie `openfw_mac` odczytuje oryginalny adres MAC z partycji `mtd1` (`factory_info`) i ustawia go na `wlan0` przed podniesieniem interfejsu (dzięki temu router DHCP zawsze rozpoznaje kamerę po jej prawdziwym MAC).
- **Zapis konfiguracji Wi-Fi:** ustawienia zapisują się w pamięci SPI Flash **`mtd8` (`/tmp/usr_def_audio/wpa.conf`, `net.conf`)** oraz (jeśli włożona) na karcie SD (`/tmp/sd/`), więc kamera łączy się z Wi-Fi **również bez karty SD**.
- **Bezpieczny zapis na SD/Flash:** zapis `wpa.conf` i `net.conf` używa `unlink()` + `fflush()` + `fsync()`, co zapobiega zostawianiu starych bajtów przy szybkim restarcie.
