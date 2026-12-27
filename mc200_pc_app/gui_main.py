"""PySide6 Desktop GUI for Mercusys MC200 (EU V1) — v0.6.0 (verified ISP, alerts, schedules, SD recording)."""

from __future__ import annotations

import asyncio
import json
import math
import os
import shutil
import subprocess
import sys
import threading
import time
from collections import deque
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Tuple
from urllib.parse import quote

from PySide6.QtCore import QDateTime, QEasingCurve, QObject, QPropertyAnimation, Qt, QThread, QTimer, Signal
from PySide6.QtGui import QAction, QActionGroup, QIcon, QImage, QPixmap
from PySide6.QtWidgets import (
    QApplication,
    QCheckBox,
    QComboBox,
    QDateTimeEdit,
    QDialog,
    QDialogButtonBox,
    QFileDialog,
    QFormLayout,
    QFrame,
    QGraphicsOpacityEffect,
    QGridLayout,
    QGroupBox,
    QHBoxLayout,
    QHeaderView,
    QInputDialog,
    QLabel,
    QLineEdit,
    QMainWindow,
    QMessageBox,
    QPlainTextEdit,
    QPushButton,
    QScrollArea,
    QSizePolicy,
    QSlider,
    QSplitter,
    QStackedWidget,
    QTableWidget,
    QTableWidgetItem,
    QTabWidget,
    QVBoxLayout,
    QWidget,
)

from app.camera_client import CameraClient
from app.lan_scanner import DiscoveredCamera, scan_lan_cameras
from app.openfw_panel import OpenFWPanel
from app.config import (
    CameraProfile,
    export_profiles_file,
    get_data_dir,
    import_profiles_file,
    load_profiles,
    save_profile,
)

# Unified Slate + Sky/Cyan dark theme (with generous menu item right padding)
DARK_QSS = """
QMainWindow, QWidget { background-color: #0f172a; color: #e2e8f0; font-family: "Segoe UI", sans-serif; font-size: 13px; }
QMenuBar { background-color: #0f172a; color: #e2e8f0; border-bottom: 1px solid #1e293b; }
QMenuBar::item { padding: 5px 12px; }
QMenuBar::item:selected { background-color: #1e293b; border-radius: 4px; }
QMenu { background-color: #1e293b; color: #e2e8f0; border: 1px solid #334155; padding: 4px; }
QMenu::item { padding: 6px 32px 6px 14px; border-radius: 4px; }
QMenu::item:selected { background-color: #0284c7; color: #ffffff; }
QMenu::separator { height: 1px; background: #334155; margin: 4px 10px; }
QGroupBox { border: 1px solid #334155; border-radius: 8px; margin-top: 12px; padding: 10px; font-weight: bold; color: #38bdf8; }
QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 6px; }
QFrame#TopBar { background-color: #162033; border: 1px solid #293548; border-radius: 8px; padding: 4px; }
QLineEdit, QComboBox, QDateTimeEdit, QPlainTextEdit, QTableWidget {
    background-color: #1e293b; border: 1px solid #334155; border-radius: 6px; padding: 5px 8px; color: #f8fafc;
}
QLineEdit:focus, QComboBox:focus, QDateTimeEdit:focus { border: 1px solid #38bdf8; }
QPushButton {
    background-color: #0284c7; color: #f8fafc; border: 1px solid #0ea5e9; border-radius: 6px;
    padding: 6px 11px; font-weight: 600;
}
QPushButton:hover { background-color: #0ea5e9; }
QPushButton:pressed {
    background-color: #0369a1; border-color: #0284c7;
    padding-top: 8px; padding-bottom: 4px;
}
QPushButton[secondary="true"] {
    background-color: #1e293b; color: #cbd5e1; border: 1px solid #475569;
}
QPushButton[secondary="true"]:hover { background-color: #334155; border-color: #64748b; }
QPushButton[secondary="true"]:pressed {
    background-color: #0f172a; padding-top: 8px; padding-bottom: 4px;
}
QPushButton[activeToggle="true"] {
    background-color: #0c4a6e; color: #7dd3fc; border: 1px solid #38bdf8;
}
QPushButton[activeToggle="true"]:hover { background-color: #075985; }
QPushButton[danger="true"] { background-color: #991b1b; color: #fef2f2; border: 1px solid #dc2626; }
QPushButton[danger="true"]:hover { background-color: #b91c1c; }
QPushButton[danger="true"]:pressed { background-color: #7f1d1d; padding-top: 8px; padding-bottom: 4px; }
QPushButton[chip="true"] {
    background-color: #1e293b; color: #7dd3fc; border: 1px solid #334155;
    border-radius: 10px; padding: 3px 9px; font-size: 12px; font-weight: normal;
}
QPushButton[chip="true"]:hover { background-color: #0c4a6e; border-color: #38bdf8; }
QSlider::groove:horizontal { height: 6px; background: #334155; border-radius: 3px; }
QSlider::handle:horizontal { width: 14px; margin: -4px 0; background: #38bdf8; border-radius: 7px; }
QSlider::sub-page:horizontal { background: #0284c7; border-radius: 3px; }
QTabWidget::pane { border: 1px solid #334155; border-radius: 8px; padding: 6px; background: #0f172a; }
QTabBar::tab {
    background: #1e293b; color: #94a3b8; padding: 6px 10px;
    border-top-left-radius: 6px; border-top-right-radius: 6px; margin-right: 3px;
}
QTabBar::tab:selected { background: #0284c7; color: #ffffff; font-weight: bold; }
QHeaderView::section { background-color: #1e293b; color: #cbd5e1; padding: 6px; border: none; }
QSplitter::handle { background-color: #334155; width: 4px; }
QScrollArea { border: none; background: transparent; }
QCheckBox { spacing: 6px; }
QCheckBox::indicator { width: 15px; height: 15px; border: 1px solid #64748b; border-radius: 3px; background-color: #1e293b; }
QCheckBox::indicator:hover { border-color: #38bdf8; }
QCheckBox::indicator:checked { background-color: #0284c7; border-color: #38bdf8; }
QStatusBar { background-color: #0f172a; color: #94a3b8; border-top: 1px solid #1e293b; }
"""

LIGHT_QSS = """
QMainWindow, QWidget { background-color: #f1f5f9; color: #0f172a; font-family: "Segoe UI", sans-serif; font-size: 13px; }
QMenuBar { background-color: #f8fafc; color: #0f172a; border-bottom: 1px solid #cbd5e1; }
QMenuBar::item { padding: 5px 12px; }
QMenuBar::item:selected { background-color: #e2e8f0; border-radius: 4px; }
QMenu { background-color: #ffffff; color: #0f172a; border: 1px solid #cbd5e1; padding: 4px; }
QMenu::item { padding: 6px 32px 6px 14px; border-radius: 4px; }
QMenu::item:selected { background-color: #0284c7; color: #ffffff; }
QMenu::separator { height: 1px; background: #e2e8f0; margin: 4px 10px; }
QGroupBox { border: 1px solid #cbd5e1; border-radius: 8px; margin-top: 12px; padding: 10px; font-weight: bold; color: #0369a1; background-color: #ffffff; }
QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 6px; }
QFrame#TopBar { background-color: #ffffff; border: 1px solid #cbd5e1; border-radius: 8px; padding: 4px; }
QLineEdit, QComboBox, QDateTimeEdit, QPlainTextEdit, QTableWidget {
    background-color: #ffffff; border: 1px solid #cbd5e1; border-radius: 6px; padding: 5px 8px; color: #0f172a;
}
QLineEdit:focus, QComboBox:focus, QDateTimeEdit:focus { border: 1px solid #0284c7; }
QPushButton {
    background-color: #0284c7; color: #ffffff; border: 1px solid #0369a1; border-radius: 6px;
    padding: 6px 11px; font-weight: 600;
}
QPushButton:hover { background-color: #0369a1; }
QPushButton:pressed {
    background-color: #075985;
    padding-top: 8px; padding-bottom: 4px;
}
QPushButton[secondary="true"] {
    background-color: #f8fafc; color: #1e293b; border: 1px solid #cbd5e1;
}
QPushButton[secondary="true"]:hover { background-color: #e2e8f0; border-color: #94a3b8; }
QPushButton[secondary="true"]:pressed {
    background-color: #cbd5e1; padding-top: 8px; padding-bottom: 4px;
}
QPushButton[activeToggle="true"] {
    background-color: #e0f2fe; color: #0369a1; border: 1px solid #0284c7;
}
QPushButton[activeToggle="true"]:hover { background-color: #bae6fd; }
QPushButton[danger="true"] { background-color: #dc2626; color: #ffffff; border: 1px solid #b91c1c; }
QPushButton[danger="true"]:hover { background-color: #b91c1c; }
QPushButton[danger="true"]:pressed { background-color: #991b1b; padding-top: 8px; padding-bottom: 4px; }
QPushButton[chip="true"] {
    background-color: #f1f5f9; color: #0369a1; border: 1px solid #cbd5e1;
    border-radius: 10px; padding: 3px 9px; font-size: 12px; font-weight: normal;
}
QPushButton[chip="true"]:hover { background-color: #e0f2fe; border-color: #0284c7; }
QSlider::groove:horizontal { height: 6px; background: #cbd5e1; border-radius: 3px; }
QSlider::handle:horizontal { width: 14px; margin: -4px 0; background: #0284c7; border-radius: 7px; }
QSlider::sub-page:horizontal { background: #0284c7; border-radius: 3px; }
QTabWidget::pane { border: 1px solid #cbd5e1; border-radius: 8px; padding: 6px; background: #f8fafc; }
QTabBar::tab {
    background: #e2e8f0; color: #475569; padding: 6px 10px;
    border-top-left-radius: 6px; border-top-right-radius: 6px; margin-right: 3px;
}
QTabBar::tab:selected { background: #0284c7; color: #ffffff; font-weight: bold; }
QHeaderView::section { background-color: #e2e8f0; color: #1e293b; padding: 6px; border: none; }
QSplitter::handle { background-color: #cbd5e1; width: 4px; }
QScrollArea { border: none; background: transparent; }
QCheckBox { spacing: 6px; }
QCheckBox::indicator { width: 15px; height: 15px; border: 1px solid #64748b; border-radius: 3px; background-color: #ffffff; }
QCheckBox::indicator:hover { border-color: #0284c7; }
QCheckBox::indicator:checked { background-color: #0284c7; border-color: #0369a1; }
QStatusBar { background-color: #f8fafc; color: #475569; border-top: 1px solid #cbd5e1; }
"""

TR: Dict[str, Dict[str, str]] = {
    "pl": {
        "window_title": "Mercusys MC200 — Panel Kamery",
        "menu_file": "Plik",
        "menu_snap": "Zapisz zdjęcie (Snapshot)...",
        "menu_export_cfg": "Eksportuj konfigurację...",
        "menu_import_cfg": "Importuj konfigurację...",
        "menu_exit": "Zakończ",
        "cfg_exported": "Zapisano konfigurację do pliku.",
        "cfg_imported": "Wczytano konfigurację (profile: {n}).",
        "menu_camera": "Kamera",
        "menu_refresh": "Odśwież stan kamery",
        "menu_wizard": "Kreator nowej kamery (tryb AP)...",
        "menu_new_profile": "Dodaj profil kamery...",
        "menu_unlock": "Odblokuj Guard (max_time=10)",
        "menu_reboot": "Restartuj kamerę...",
        "menu_view": "Widok",
        "menu_theme": "Motyw",
        "theme_auto": "Automatyczny (system)",
        "theme_dark": "Ciemny",
        "theme_light": "Jasny",
        "menu_lang": "Język",
        "menu_help": "Pomoc",
        "menu_about": "O programie",
        "about_title": "Mercusys MC200 Panel v0.6.3",
        "about_body": (
            "Lokalny panel sterowania kamerą Mercusys MC200 (EU V1).\n"
            "Tylko zweryfikowane funkcje firmware 1.0.2 (H.264, 15–25 FPS, microSD + harmonogram, ONVIF czas, ISP setImageCommonConfig).\n"
            "Reguły alertów (setAlertConfig/setAlertPlan), detekcja (setDetectionConfig), lokalna detekcja ruchu (PC) i auto-sabotaż.\n"
            "Offline-weryfikacja SoftAP (handshake1 / device_confirm) i ochrona max_time=10."
        ),
        "cam_profile": "Profil:",
        "cam_ip": "IP:",
        "cam_pw_ph": "Hasło kamery",
        "remember": "Zapamiętaj",
        "connect": "Połącz",
        "disconnect": "Rozłącz",
        "stream_rtsp": "RTSP:",
        "rtsp_user_ph": "Login RTSP",
        "rtsp_pw_ph": "Hasło RTSP",
        "set_rtsp": "Ustaw RTSP",
        "rtsp_hint": "Za pierwszym razem nadaj własne hasło RTSP (min. 6 znaków, bez '$') i kliknij „Ustaw RTSP”, chyba że konto już istnieje.",
        "rtsp_401_hint": "Błąd 401 (brak autoryzacji RTSP): sprawdź hasło albo nadaj je przyciskiem „Ustaw RTSP” i zrestartuj kamerę.",
        "connected": "Połączono",
        "disconnected": "Rozłączono",
        "guard_locked": "Guard: BLOKADA",
        "status_ready": "Gotowy. Wpisz hasło kamery i kliknij Połącz.",
        "status_connecting": "Łączenie z kamerą...",
        "status_connected": "Połączono! Pobieranie ustawień...",
        "video_idle": "Połącz się z kamerą i kliknij ▶ Start",
        "video_connecting": "Łączenie ze strumieniem RTSP...",
        "video_stopped": "Podgląd zatrzymany.",
        "stream_s2": "stream2 (720p szybki)",
        "stream_s1": "stream1 (1080p pełny)",
        "btn_start": "▶ Start",
        "btn_stop": "■ Stop",
        "btn_snap": "Zdjęcie",
        "btn_audio_off": "Audio: OFF",
        "btn_audio_on": "Audio: ON",
        "privacy_lbl": "Prywatny",
        "siren_lbl": "Syrena",
        "tab_control": "Sterowanie",
        "tab_image": "Obraz",
        "tab_sd_net": "SD i Czas",
        "tab_console": "Konsola",
        "grp_ptz": "Obrót kamery (Pan / Tilt)",
        "ptz_center_tip": "Wyśrodkuj / kalibruj kamerę (manualCalibrate)",
        "invert_pan": "Odwróć Lewo / Prawo (sufit)",
        "grp_alerts": "Alerty i harmonogram",
        "alert_cfg_chk": "Alert kamery (syrena/światło)",
        "alert_plan_chk": "Harmonogram alertów 24/7",
        "det_motion_chk": "Detekcja ruchu (motion_det)",
        "det_people_chk": "Detekcja osób (people_enabled)",
        "btn_alerts_save": "Zapisz alerty i detekcję",
        "lbl_rec_mode": "Nagrywanie SD:",
        "rec_off": "Wyłączone",
        "rec_event": "Po zdarzeniu",
        "rec_cont": "Ciągłe (24/7)",
        "btn_rec_save": "Zapisz",
        "grp_events": "Zdarzenia na żywo",
        "evt_monitor_chk": "Monitor kamery (getLastAlarmInfo)",
        "evt_local_motion_chk": "Lokalny ruch PC (RTSP)",
        "evt_motion_sens": "Czułość:",
        "evt_snap_chk": "Auto-PNG",
        "evt_beep_chk": "Dźwięk",
        "evt_siren_chk": "Syrena",
        "evt_none": "Brak zdarzeń",
        "evt_motion": "RUCH",
        "evt_motion_pc": "RUCH (PC)",
        "evt_person": "OSOBA",
        "evt_baby_cry": "PŁACZ",
        "evt_detected": "Wykryto: {kind} ({ts})",
        "grp_track": "Śledzenie i Auto-sabotaż (5 s)",
        "target_track_lbl": "Śledzenie ruchu (TargetTrack)",
        "lbl_back_time": "Powrót (s):",
        "track_hint": "Wymaga włączonej detekcji ruchu i osób.",
        "tamper_watchdog": "Auto-sabotaż w aplikacji (5 s zasłonięcia → Syrena ON/OFF)",
        "tamper_sens": "Czułość:",
        "tamper_alert_on": "Wykryto zasłonięcie obrazu (>5 s)! Włączono syrenę alarmową.",
        "tamper_alert_off": "Obraz wrócił do normy. Wyłączono syrenę alarmową.",
        "grp_presets": "Zapisane pozycje (Presety)",
        "preset_hint": "Ustaw kamerę strzałkami, wpisz lub kliknij gotową nazwę i zapisz.",
        "preset_chips": "Wejście,Salon,Okno,Drzwi,Środek",
        "btn_go": "Idź",
        "btn_del": "Usuń",
        "btn_save": "Zapisz",
        "preset_ph": "Nazwa nowej pozycji...",
        "grp_switches": "Przełączniki funkcji",
        "switches_hint": "Połącz się z kamerą, aby wczytać przełączniki.",
        "on": "WŁĄCZONE",
        "off": "WYŁĄCZONE",
        "grp_video": "Parametry strumienia i tryb nocny (H.264)",
        "lbl_fps": "Płynność (FPS):",
        "lbl_bitrate": "Bitrate (kbps):",
        "lbl_codec": "Kodek (zweryfikowany):",
        "lbl_dn": "Tryb Dzień / Noc:",
        "dn_auto": "auto (Automatyczny)",
        "dn_on": "on (Noc / IR)",
        "dn_off": "off (Dzień)",
        "btn_apply_vid": "Zastosuj parametry wideo",
        "grp_rot": "Obrót obrazu (180°)",
        "btn_rot_off": "Normalny (OFF)",
        "btn_rot_on": "Odwrócony 180° (ON)",
        "grp_osd": "Napisy na obrazie (OSD)",
        "osd_date": "Data i godzina",
        "osd_week": "Dzień tygodnia",
        "osd_ph": "Etykieta (np. MC200)",
        "lbl_osd_pos": "Pozycja:",
        "osd_pos_tl": "Lewy górny",
        "osd_pos_tr": "Prawy górny",
        "osd_pos_bl": "Lewy dolny",
        "osd_pos_br": "Prawy dolny",
        "btn_osd": "Zapisz OSD",
        "grp_isp": "Obraz (ISP)",
        "lbl_luma": "Jasność:",
        "lbl_contrast": "Kontrast:",
        "lbl_sat": "Nasycenie:",
        "lbl_sharp": "Ostrość:",
        "btn_isp_save": "Zapisz obraz",
        "btn_isp_reset": "Domyślne (50)",
        "grp_audio": "Głośność Audio (0–100%)",
        "lbl_mic": "Mikrofon:",
        "lbl_spk": "Głośnik:",
        "grp_sd": "Karta microSD i Nagrywanie",
        "sd_hint": "Kliknij „Sprawdź kartę SD”, aby odczytać aktualny stan.",
        "btn_sd_check": "Sprawdź kartę SD",
        "btn_sd_format": "Formatuj kartę SD...",
        "sd_format_title": "Formatowanie karty microSD",
        "sd_format_confirm": "Czy na pewno sformatować kartę microSD?\nWszystkie nagrania na karcie zostaną bezpowrotnie usunięte!",
        "sd_format_ok": "Wysłano polecenie formatowania karty SD. Poczekaj kilkanaście sekund i kliknij Sprawdź.",
        "sd_missing": "Karta SD: Brak karty lub karta niesformatowana.",
        "sd_status_fmt": "Karta SD ({ts}): status={status}, tryb={rw}, zajęte={pct}%, wolne={free}, wideo={vtotal}",
        "sd_checked_msg": "Sprawdzono kartę SD ({ts}).",
        "rec_plan_on": "Harmonogram nagrywania: Włączony",
        "rec_plan_off": "Harmonogram nagrywania: Wyłączony",
        "grp_time": "Czas i strefa czasowa",
        "lbl_clock": "Zegar kamery:",
        "lbl_tz": "Strefa czasowa:",
        "lbl_timing": "Tryb czasu:",
        "lbl_manual_dt": "Ręczny czas:",
        "btn_tz_save": "Zapisz strefę",
        "btn_onvif_sync": "Synchronizuj z PC (ONVIF)",
        "btn_onvif_manual": "Ustaw wybrany czas (ONVIF)",
        "auto_sync_chk": "Auto-czas ONVIF po połączeniu",
        "onvif_ok": "Czas ustawiony przez ONVIF (UTC).",
        "onvif_need_rtsp": "Wpisz login i hasło RTSP na górnym pasku (wymagane do autoryzacji ONVIF).",
        "grp_wifi": "Sieć Wi-Fi 2.4 GHz",
        "btn_wifi_scan": "Skanuj sieci Wi-Fi",
        "wifi_ssid_ph": "Wybrane SSID",
        "wifi_pw_ph": "Hasło Wi-Fi",
        "btn_wifi_join": "Połącz kamerę z Wi-Fi",
        "console_write": "Zapis (WRITE)",
        "btn_send_json": "Wyślij JSON",
        "btn_logs": "Logi",
        "btn_clear": "Wyczyść",
        "err_title": "Uwaga",
        "err_no_ffplay": "Nie znaleziono ffplay.exe (audio na żywo wymaga ffplay z pakietu FFmpeg).",
        "err_no_ffmpeg": "Brak ffmpeg.exe obok aplikacji.",
        "err_no_host": "Wpisz adres IP kamery na górnym pasku.",
        "err_no_snap": "Najpierw uruchom podgląd wideo.",
        "reboot_title": "Restart kamery",
        "reboot_confirm": "Czy na pewno zrestartować kamerę?\nUwaga: po restarcie zegar kamery wróci do daty firmware (możesz włączyć auto-ONVIF).",
        "wifi_change_title": "Zmiana Wi-Fi",
        "wifi_change_confirm": "Czy na pewno połączyć kamerę z siecią '{ssid}'?",
        "rtsp_saved_title": "Konto RTSP",
        "rtsp_saved_msg": "Zapisano konto RTSP na kamerze.\nJeśli strumień nadal zwraca 401, wybierz Kamera → Restartuj kamerę.",
        "wizard_title": "Kreator nowej kamery (tryb AP)",
        "wizard_body": (
            "Fabrycznie nowa lub zresetowana kamera MC200 w trybie AP (192.168.191.1) "
            "używa publicznego domyślnego hasła SoftAP (TPL075526460603).\n\n"
            "Krok 1: Połącz komputer z Wi-Fi kamery (Mercusys_Cam_XXXX).\n"
            "Krok 2: Kliknij „Tak”, aby zweryfikować hasło OFFLINE (handshake1 — 0 zużytych prób max_time=10) i ustawić IP 192.168.191.1.\n"
            "Krok 3: Połącz się i w zakładce „SD, Czas i Wi-Fi” dołącz kamerę do domowego Wi-Fi."
        ),
        "wizard_match": "Zgodność offline: kamera na 192.168.191.1 używa domyślnego hasła SoftAP!\nLicznik prób: {t}/{m}.\nUzupełniono IP i login admin — kliknij Połącz.",
        "wizard_nomatch": "Połączono z handshake1, ale hasło domyślne SoftAP NIE pasuje (kamera ma już własne hasło).\nLicznik prób: {t}/{m}.",
        "new_profile_title": "Nowy profil kamery",
        "new_profile_prompt": "Podaj nazwę profilu (np. Garaż, Salon):",
        "sw_led": "Dioda statusowa LED",
        "sw_motion_detection": "Detekcja ruchu",
        "sw_person_detection": "Detekcja osób",
        "sw_baby_cry_detection": "Detekcja płaczu",
        "sw_tamper_detection": "Alarm sabotażu (kamera)",
        "sw_state": "Kamera aktywna",
        "tip_guard": "Licznik prób logowania (max 10). Po błędzie hasła Guard blokuje kolejne próby, żeby nie zablokować kamery.",
        "tip_rtsp": "Konto RTSP/ONVIF (hasło min. 6 znaków bez '$'). Po pierwszym zapisie wymagany restart kamery.",
        "tip_stream": "stream2 = 720p (szybki podgląd), stream1 = 1080p (pełna rozdzielczość).",
        "tip_audio": "Odsłuch mikrofonu kamery na żywo (wymaga ffplay.exe z pakietu FFmpeg).",
        "tip_privacy": "Zasłania obiektyw i wstrzymuje podgląd/nagrywanie (LensMask).",
        "tip_siren": "Ręcznie włącza lub wyłącza syrenę alarmową 88 dB na kamerze (doManualAlarm).",
        "tip_ptz_center": "Wyśrodkowuje i kalibruje głowicę Pan/Tilt (manualCalibrate).",
        "tip_alerts": "Włącza regułę alarmu na kamerze + harmonogram 24/7 + detekcję ruchu/osób (wymaga zapisu).",
        "tip_evt_cam": "Odpytuje kamerę co 2,5 s o zdarzenia (getLastAlarmInfo).",
        "tip_evt_pc": "Wykrywa ruch bezpośrednio na klatkach RTSP w komputerze — działa w 100% lokalnie bez chmury.",
        "tip_track": "Automatyczne podążanie głowicy za ruchem (wymaga włączonej detekcji ruchu i osób).",
        "tip_tamper": "Włącza syrenę po 5 s zasłonięcia/ciemności (np. worek, ręka) i wyłącza po powrocie obrazu.",
        "tip_tamper_sens": "5 profili czułości (1 = najmniej czuły, 3 = środek, 5 = najwyższa czułość).",
        "tip_fps": "15/20/25 fps (EU 1.0.2 obsługuje maks. 25 fps; w nocy kamera może schodzić niżej).",
        "tip_isp": "Parametry obrazu na żywo (luma, kontrast, nasycenie, ostrość — setImageCommonConfig).",
        "tip_sd_fmt": "Formatuje kartę microSD w kamerze (usuwa wszystkie nagrania!).",
        "tip_rec_mode": "Wyłączone / Po zdarzeniu (:2) / Ciągłe 24/7 (:1) — setRecordPlan.",
        "tip_onvif_time": "MC200 nie ma baterii zegara RTC — po restarcie ustaw czas przez ONVIF (2020/TCP).",
        "tip_write": "Wymagane przy wysyłaniu komend zapisujących (set* / add* / delete* / do*).",
    },
    "en": {
        "window_title": "Mercusys MC200 — Camera Panel",
        "menu_file": "File",
        "menu_snap": "Save Snapshot...",
        "menu_export_cfg": "Export config...",
        "menu_import_cfg": "Import config...",
        "menu_exit": "Exit",
        "cfg_exported": "Configuration exported.",
        "cfg_imported": "Configuration imported (profiles: {n}).",
        "menu_camera": "Camera",
        "menu_refresh": "Refresh camera state",
        "menu_wizard": "New camera wizard (AP mode)...",
        "menu_new_profile": "Add camera profile...",
        "menu_unlock": "Unlock Guard (max_time=10)",
        "menu_reboot": "Reboot camera...",
        "menu_view": "View",
        "menu_theme": "Theme",
        "theme_auto": "Automatic (system)",
        "theme_dark": "Dark",
        "theme_light": "Light",
        "menu_lang": "Language",
        "menu_help": "Help",
        "menu_about": "About",
        "about_title": "Mercusys MC200 Panel v0.6.3",
        "about_body": (
            "Local control panel for Mercusys MC200 (EU V1).\n"
            "Verified firmware 1.0.2 features only (H.264, 15–25 FPS, microSD + schedule, ONVIF time, ISP setImageCommonConfig).\n"
            "Alert rules (setAlertConfig/setAlertPlan), detection (setDetectionConfig), local PC motion & auto-tamper.\n"
            "SoftAP offline verification (handshake1 / device_confirm) & max_time=10 guard."
        ),
        "cam_profile": "Profile:",
        "cam_ip": "IP:",
        "cam_pw_ph": "Camera password",
        "remember": "Remember",
        "connect": "Connect",
        "disconnect": "Disconnect",
        "stream_rtsp": "RTSP:",
        "rtsp_user_ph": "RTSP user",
        "rtsp_pw_ph": "RTSP password",
        "set_rtsp": "Set RTSP",
        "rtsp_hint": "First time setup: set your own RTSP password (min 6 chars, no '$') and click 'Set RTSP', unless already configured.",
        "rtsp_401_hint": "401 Unauthorized: check RTSP password or set it with 'Set RTSP' and reboot the camera.",
        "connected": "Connected",
        "disconnected": "Disconnected",
        "guard_locked": "Guard: LOCKED",
        "status_ready": "Ready. Enter camera password and click Connect.",
        "status_connecting": "Connecting to camera...",
        "status_connected": "Connected! Loading settings...",
        "video_idle": "Connect to camera and click ▶ Start",
        "video_connecting": "Connecting to RTSP stream...",
        "video_stopped": "Preview stopped.",
        "stream_s2": "stream2 (720p fast)",
        "stream_s1": "stream1 (1080p full)",
        "btn_start": "▶ Start",
        "btn_stop": "■ Stop",
        "btn_snap": "Snapshot",
        "btn_audio_off": "Audio: OFF",
        "btn_audio_on": "Audio: ON",
        "privacy_lbl": "Privacy",
        "siren_lbl": "Siren",
        "tab_control": "Control",
        "tab_image": "Image",
        "tab_sd_net": "SD & Time",
        "tab_console": "Console",
        "grp_ptz": "Camera Movement (Pan / Tilt)",
        "ptz_center_tip": "Center / calibrate camera (manualCalibrate)",
        "invert_pan": "Invert Left / Right (ceiling)",
        "grp_alerts": "Alerts & Schedule",
        "alert_cfg_chk": "Camera alert (siren/light)",
        "alert_plan_chk": "Alert schedule 24/7",
        "det_motion_chk": "Motion detection (motion_det)",
        "det_people_chk": "Person detection (people_enabled)",
        "btn_alerts_save": "Save alerts & detection",
        "lbl_rec_mode": "SD recording:",
        "rec_off": "Off",
        "rec_event": "Event",
        "rec_cont": "Continuous (24/7)",
        "btn_rec_save": "Save",
        "grp_events": "Live Events",
        "evt_monitor_chk": "Camera monitor (getLastAlarmInfo)",
        "evt_local_motion_chk": "Local PC motion (RTSP)",
        "evt_motion_sens": "Sensitivity:",
        "evt_snap_chk": "Auto-PNG",
        "evt_beep_chk": "Beep",
        "evt_siren_chk": "Siren",
        "evt_none": "No events",
        "evt_motion": "MOTION",
        "evt_motion_pc": "MOTION (PC)",
        "evt_person": "PERSON",
        "evt_baby_cry": "BABY CRY",
        "evt_detected": "Detected: {kind} ({ts})",
        "grp_track": "Tracking & Auto-tamper (5 s)",
        "target_track_lbl": "Auto-tracking (TargetTrack)",
        "lbl_back_time": "Return (s):",
        "track_hint": "Requires Motion and Person detection enabled.",
        "tamper_watchdog": "App auto-tamper (5 s covered → Siren ON/OFF)",
        "tamper_sens": "Sensitivity:",
        "tamper_alert_on": "Camera obstruction detected (>5 s)! Siren turned ON.",
        "tamper_alert_off": "Image back to normal. Siren turned OFF.",
        "grp_presets": "Saved Positions (Presets)",
        "preset_hint": "Move camera with arrows, type or click a quick name, then Save.",
        "preset_chips": "Entrance,Living,Window,Door,Center",
        "btn_go": "Go",
        "btn_del": "Delete",
        "btn_save": "Save",
        "preset_ph": "New preset name...",
        "grp_switches": "Camera Switches",
        "switches_hint": "Connect to camera to load switches.",
        "on": "ON",
        "off": "OFF",
        "grp_video": "Stream & Night Mode (H.264)",
        "lbl_fps": "Frame rate (FPS):",
        "lbl_bitrate": "Bitrate (kbps):",
        "lbl_codec": "Codec (verified):",
        "lbl_dn": "Day / Night Mode:",
        "dn_auto": "auto (Automatic)",
        "dn_on": "on (Night / IR)",
        "dn_off": "off (Day)",
        "btn_apply_vid": "Apply video settings",
        "grp_rot": "Image Rotation (180°)",
        "btn_rot_off": "Normal (OFF)",
        "btn_rot_on": "Flipped 180° (ON)",
        "grp_osd": "On-Screen Display (OSD)",
        "osd_date": "Date & time",
        "osd_week": "Day of week",
        "osd_ph": "Label (e.g. MC200)",
        "lbl_osd_pos": "Position:",
        "osd_pos_tl": "Top-left",
        "osd_pos_tr": "Top-right",
        "osd_pos_bl": "Bottom-left",
        "osd_pos_br": "Bottom-right",
        "btn_osd": "Save OSD",
        "grp_isp": "Image (ISP)",
        "lbl_luma": "Brightness:",
        "lbl_contrast": "Contrast:",
        "lbl_sat": "Saturation:",
        "lbl_sharp": "Sharpness:",
        "btn_isp_save": "Save image",
        "btn_isp_reset": "Defaults (50)",
        "grp_audio": "Audio Volume (0–100%)",
        "lbl_mic": "Microphone:",
        "lbl_spk": "Speaker:",
        "grp_sd": "microSD Card & Recording",
        "sd_hint": "Click 'Check SD Card' to read live status.",
        "btn_sd_check": "Check SD Card",
        "btn_sd_format": "Format SD Card...",
        "sd_format_title": "Format microSD Card",
        "sd_format_confirm": "Format the microSD card now?\nAll recordings on the card will be permanently erased!",
        "sd_format_ok": "Format command sent. Wait a few seconds and click Check.",
        "sd_missing": "SD Card: No card or unformatted.",
        "sd_status_fmt": "SD Card ({ts}): status={status}, mode={rw}, used={pct}%, free={free}, video={vtotal}",
        "sd_checked_msg": "SD card checked ({ts}).",
        "rec_plan_on": "Recording schedule: ON",
        "rec_plan_off": "Recording schedule: OFF",
        "grp_time": "Time & Timezone",
        "lbl_clock": "Camera clock:",
        "lbl_tz": "Timezone:",
        "lbl_timing": "Timing mode:",
        "lbl_manual_dt": "Manual time:",
        "btn_tz_save": "Save timezone",
        "btn_onvif_sync": "Sync with PC (ONVIF)",
        "btn_onvif_manual": "Set chosen time (ONVIF)",
        "auto_sync_chk": "Auto-sync time (ONVIF) on connect",
        "onvif_ok": "Time set via ONVIF (UTC).",
        "onvif_need_rtsp": "Enter RTSP username and password in the top bar (required for ONVIF auth).",
        "grp_wifi": "2.4 GHz Wi-Fi Network",
        "btn_wifi_scan": "Scan Wi-Fi",
        "wifi_ssid_ph": "Selected SSID",
        "wifi_pw_ph": "Wi-Fi password",
        "btn_wifi_join": "Connect camera to Wi-Fi",
        "console_write": "Write (WRITE)",
        "btn_send_json": "Send JSON",
        "btn_logs": "Logs",
        "btn_clear": "Clear",
        "err_title": "Warning",
        "err_no_ffplay": "ffplay.exe not found (live audio listening requires ffplay from FFmpeg).",
        "err_no_ffmpeg": "ffmpeg.exe not found next to the application.",
        "err_no_host": "Enter the camera IP address in the top bar.",
        "err_no_snap": "Start the live video preview first.",
        "reboot_title": "Reboot Camera",
        "reboot_confirm": "Reboot camera now?\nNote: camera clock resets to firmware date after reboot (enable auto-ONVIF sync).",
        "wifi_change_title": "Change Wi-Fi",
        "wifi_change_confirm": "Connect camera to Wi-Fi network '{ssid}'?",
        "rtsp_saved_title": "RTSP Account",
        "rtsp_saved_msg": "RTSP account saved on camera.\nIf stream still returns 401, use Camera → Reboot camera.",
        "wizard_title": "New Camera Wizard (AP Mode)",
        "wizard_body": (
            "A factory-new or reset MC200 in AP mode (192.168.191.1) uses the public default SoftAP password "
            "(TPL075526460603).\n\n"
            "Step 1: Connect your PC to the camera Wi-Fi AP (Mercusys_Cam_XXXX).\n"
            "Step 2: Click 'Yes' to verify OFFLINE (handshake1 — 0 wasted max_time=10 attempts) and set IP 192.168.191.1.\n"
            "Step 3: Connect and join your home Wi-Fi in 'SD, Time & Wi-Fi'."
        ),
        "wizard_match": "Offline match: camera at 192.168.191.1 uses the default SoftAP password!\nAttempts remaining: {t}/{m}.\nIP and admin login filled — click Connect.",
        "wizard_nomatch": "handshake1 OK, but default SoftAP password did NOT match (camera already has a custom password).\nAttempts remaining: {t}/{m}.",
        "new_profile_title": "New Camera Profile",
        "new_profile_prompt": "Enter profile name (e.g. Garage, Living):",
        "sw_led": "Status LED",
        "sw_motion_detection": "Motion detection",
        "sw_person_detection": "Person detection",
        "sw_baby_cry_detection": "Baby cry detection",
        "sw_tamper_detection": "Tamper alarm (camera)",
        "sw_state": "Camera active",
        "tip_guard": "Login attempt guard (max 10). Trips after 1 auth error to prevent camera lockout.",
        "tip_rtsp": "RTSP/ONVIF account (min 6 chars, no '$'). Reboot camera after first-time setup.",
        "tip_stream": "stream2 = 720p (fast preview), stream1 = 1080p (full HD).",
        "tip_audio": "Listen to live camera microphone (requires ffplay.exe from FFmpeg).",
        "tip_privacy": "Masks lens and pauses live view/recording (LensMask).",
        "tip_siren": "Manually starts or stops the 88 dB siren on the camera (doManualAlarm).",
        "tip_ptz_center": "Centers and calibrates the Pan/Tilt head (manualCalibrate).",
        "tip_alerts": "Enables camera alert action + 24/7 schedule + motion/person detection.",
        "tip_evt_cam": "Polls camera every 2.5 s for events (getLastAlarmInfo).",
        "tip_evt_pc": "Detects motion directly on RTSP frames on your PC — works 100% offline.",
        "tip_track": "Auto-tracks movement with Pan/Tilt (requires motion & person detection enabled).",
        "tip_tamper": "Triggers siren after 5 s of obstruction/darkness and turns off when view returns.",
        "tip_tamper_sens": "5 sensitivity profiles (1 = lowest, 3 = centered, 5 = highest).",
        "tip_fps": "15/20/25 fps (EU 1.0.2 max is 25 fps; drops dynamically in low light).",
        "tip_isp": "Live image tuning (brightness, contrast, saturation, sharpness — setImageCommonConfig).",
        "tip_sd_fmt": "Formats the microSD card in the camera (erases all recordings!).",
        "tip_rec_mode": "Off / Event (:2) / Continuous 24/7 (:1) — setRecordPlan.",
        "tip_onvif_time": "MC200 has no RTC battery — sync clock via ONVIF (2020/TCP) after reboot.",
        "tip_write": "Required when sending mutating JSON commands (set* / add* / delete* / do*).",
    },
}

CONSOLE_TEMPLATES: List[Tuple[str, str, Dict[str, Any]]] = [
    ("[READ] Lista komponentów (getAppComponentList)", "[READ] Component list (getAppComponentList)", {"getAppComponentList": {"app_component": {"name": "app_component_list"}}}),
    (
        "[READ] Info o kamerze i sieci (getDeviceInfo)",
        "[READ] Device & network info (getDeviceInfo)",
        {
            "multipleRequest": {
                "requests": [
                    {"method": "getDeviceInfo", "params": {"device_info": {"name": ["basic_info", "info"]}}},
                    {"method": "getConnectionType", "params": {"network": {"get_connection_type": {}}}},
                ]
            }
        },
    ),
    ("[READ] Konto RTSP (getThirdAccount)", "[READ] RTSP account (getThirdAccount)", {"getThirdAccount": {"user_management": {"name": ["third_account"]}}}),
    (
        "[READ] Wideo i możliwości (getVideoConf + getVideoCapability)",
        "[READ] Video config & capabilities",
        {
            "multipleRequest": {
                "requests": [
                    {"method": "getVideoConf", "params": {"video": {"name": ["main", "minor"]}}},
                    {"method": "getVideoCapability", "params": {"video_capability": {"name": ["main", "minor"]}}},
                ]
            }
        },
    ),
    (
        "[READ] Obraz ISP, Dzień/Noc i obrót",
        "[READ] Image ISP, Day/Night & rotation",
        {
            "multipleRequest": {
                "requests": [
                    {"method": "getImageConfig", "params": {"image": {"name": ["common"]}}},
                    {"method": "getRotationStatus", "params": {"image": {"name": ["switch"]}}},
                ]
            }
        },
    ),
    ("[READ] Napisy OSD (getOsd)", "[READ] OSD overlay (getOsd)", {"getOsd": {"OSD": {"name": ["date", "week", "label_info_1"]}}}),
    ("[READ] Audio mikrofon/głośnik (getAudioConfig)", "[READ] Audio config (getAudioConfig)", {"getAudioConfig": {"audio_config": {"name": ["microphone", "speaker"]}}}),
    (
        "[READ] Karta microSD i harmonogram (getSdCardStatus + getRecordPlan)",
        "[READ] SD card & recording plan",
        {
            "multipleRequest": {
                "requests": [
                    {"method": "getSdCardStatus", "params": {"harddisk_manage": {"table": ["hd_info"]}}},
                    {"method": "getRecordPlan", "params": {"record_plan": {"name": ["chn1_channel"]}}},
                ]
            }
        },
    ),
    (
        "[READ] Alerty i detekcje (ruch / osoby / sabotaż)",
        "[READ] Alerts & detections (motion / person / tamper)",
        {
            "multipleRequest": {
                "requests": [
                    {"method": "getAlertConfig", "params": {"msg_alarm": {"name": ["chn1_msg_alarm_info"]}}},
                    {"method": "getAlertPlan", "params": {"msg_alarm_plan": {"name": ["chn1_msg_alarm_plan"]}}},
                    {"method": "getDetectionConfig", "params": {"motion_detection": {"name": ["motion_det"]}}},
                    {"method": "getPersonDetectionConfig", "params": {"people_detection": {"name": ["detection"]}}},
                    {"method": "getTamperDetectionConfig", "params": {"tamper_detection": {"name": ["tamper_det"]}}},
                ]
            }
        },
    ),
    ("[READ] Ostatni alarm (getLastAlarmInfo)", "[READ] Last alarm (getLastAlarmInfo)", {"getLastAlarmInfo": {"system": {"name": ["last_alarm_info"]}}}),
    (
        "[READ] PTZ: śledzenie, presety i patrol",
        "[READ] PTZ: TargetTrack, presets & patrol",
        {
            "multipleRequest": {
                "requests": [
                    {"method": "getTargetTrackConfig", "params": {"target_track": {"name": ["target_track_info"]}}},
                    {"method": "getPresetConfig", "params": {"preset": {"name": ["preset"]}}},
                    {"method": "getPatrolStatus", "params": {"patrol": {"get_patrol_status": {}}}},
                ]
            }
        },
    ),
    ("[READ] Tryb prywatny (getLensMaskConfig)", "[READ] Privacy mode (getLensMaskConfig)", {"getLensMaskConfig": {"lens_mask": {"name": ["lens_mask_info"]}}}),
    (
        "[READ] Czas i strefa (getTimezone + getClockStatus)",
        "[READ] Time & timezone (getTimezone + getClockStatus)",
        {
            "multipleRequest": {
                "requests": [
                    {"method": "getTimezone", "params": {"system": {"name": ["basic"]}}},
                    {"method": "getClockStatus", "params": {"system": {"name": ["clock_status"]}}},
                ]
            }
        },
    ),
    (
        "[WRITE] Obraz ISP domyślne 50 (setImageCommonConfig)",
        "[WRITE] Reset ISP image to 50 (setImageCommonConfig)",
        {"multipleRequest": {"requests": [{"method": "setImageCommonConfig", "params": {"image": {"common": {"luma": "50", "contrast": "50", "saturation": "50", "sharpness": "50"}}}}]}},
    ),
    (
        "[WRITE] Płynność 25 FPS (setFrameRate=65561)",
        "[WRITE] Set 25 FPS (setFrameRate=65561)",
        {"multipleRequest": {"requests": [{"method": "setFrameRate", "params": {"video": {"main": {"frame_rate": "65561"}, "minor": {"frame_rate": "65561"}}}}]}},
    ),
    (
        "[WRITE] Tryb Dzień/Noc: auto (setDayNightModeConfig)",
        "[WRITE] Day/Night mode: auto (setDayNightModeConfig)",
        {"multipleRequest": {"requests": [{"method": "setDayNightModeConfig", "params": {"image": {"common": {"inf_type": "auto"}}}}]}},
    ),
    (
        "[WRITE] Obrót obrazu 180° OFF/ON (setRotationStatus)",
        "[WRITE] Image flip 180° OFF (setRotationStatus)",
        {"multipleRequest": {"requests": [{"method": "setRotationStatus", "params": {"image": {"switch": {"flip_type": "off"}}}}]}},
    ),
    (
        "[WRITE] Napisy OSD z marginesem (setOsd)",
        "[WRITE] OSD overlay with safe margin (setOsd)",
        {"multipleRequest": {"requests": [{"method": "setOsd", "params": {"OSD": {"date": {"enabled": "on", "x_coor": "300", "y_coor": "300"}, "week": {"enabled": "on", "x_coor": "300", "y_coor": "900"}, "label_info_1": {"enabled": "on", "text": "Mercusys", "x_coor": "300", "y_coor": "1500", "link_chn_to_dev": "off"}}}}]}},
    ),
    (
        "[WRITE] Tryb prywatny OFF (setLensMaskConfig)",
        "[WRITE] Privacy mode OFF (setLensMaskConfig)",
        {"multipleRequest": {"requests": [{"method": "setLensMaskConfig", "params": {"lens_mask": {"lens_mask_info": {"enabled": "off"}}}}]}},
    ),
    (
        "[WRITE] Syrena START (doManualAlarm)",
        "[WRITE] Siren START (doManualAlarm)",
        {"multipleRequest": {"requests": [{"method": "doManualAlarm", "params": {"msg_alarm": {"manual_alarm": {"action": "start"}}}}]}},
    ),
    (
        "[WRITE] Syrena STOP (doManualAlarm)",
        "[WRITE] Siren STOP (doManualAlarm)",
        {"multipleRequest": {"requests": [{"method": "doManualAlarm", "params": {"msg_alarm": {"manual_alarm": {"action": "stop"}}}}]}},
    ),
    (
        "[WRITE] Wyśrodkowanie PTZ (manualCalibrate)",
        "[WRITE] Center / calibrate PTZ (manualCalibrate)",
        {"multipleRequest": {"requests": [{"method": "manualCalibrate", "params": {"motor": {"manual_cali": ""}}}]}},
    ),
    (
        "[WRITE] Śledzenie ruchu ON (setTargetTrackConfig)",
        "[WRITE] Auto-tracking ON (setTargetTrackConfig)",
        {"multipleRequest": {"requests": [{"method": "setTargetTrackConfig", "params": {"target_track": {"target_track_info": {"enabled": "on", "track_mode": "pantilt", "back_time": "30", "track_time": "0"}}}}]}},
    ),
    (
        "[WRITE] Alerty + harmonogram 24/7 + detekcja ON",
        "[WRITE] Alerts + 24/7 schedule + detection ON",
        {
            "multipleRequest": {
                "requests": [
                    {"method": "setAlertConfig", "params": {"msg_alarm": {"chn1_msg_alarm_info": {"enabled": "on", "sound_alarm_enabled": "on", "light_alarm_enabled": "on", "alarm_volume": "high"}}}},
                    {"method": "setAlertPlan", "params": {"msg_alarm_plan": {"chn1_msg_alarm_plan": {"enabled": "on", "alarm_plan_1": "0000-2359,127"}}}},
                    {"method": "setDetectionConfig", "params": {"motion_detection": {"motion_det": {"enabled": "on", "people_enabled": "on", "sensitivity": "high", "digital_sensitivity": "60"}}}},
                ]
            }
        },
    ),
    (
        "[WRITE] Nagrywanie SD po zdarzeniu (setRecordPlan)",
        "[WRITE] SD recording on event (setRecordPlan)",
        {"multipleRequest": {"requests": [{"method": "setRecordPlan", "params": {"record_plan": {"chn1_channel": {"enabled": "on", "monday": "[\"0000-2400:2\"]", "tuesday": "[\"0000-2400:2\"]", "wednesday": "[\"0000-2400:2\"]", "thursday": "[\"0000-2400:2\"]", "friday": "[\"0000-2400:2\"]", "saturday": "[\"0000-2400:2\"]", "sunday": "[\"0000-2400:2\"]"}}}}]}},
    ),
    (
        "[WRITE] Głośność mikrofonu i głośnika 80%",
        "[WRITE] Mic & speaker volume 80%",
        {
            "multipleRequest": {
                "requests": [
                    {"method": "setMicrophoneVolume", "params": {"audio_config": {"microphone": {"volume": "80"}}}},
                    {"method": "setSpeakerVolume", "params": {"audio_config": {"speaker": {"volume": "80"}}}},
                ]
            }
        },
    ),
    (
        "[WRITE] Strefa czasowa Europe/Warsaw (setTimezone)",
        "[WRITE] Timezone Europe/Warsaw (setTimezone)",
        {"multipleRequest": {"requests": [{"method": "setTimezone", "params": {"system": {"basic": {"timing_mode": "manual", "zone_id": "Europe/Warsaw", "timezone": "UTC+01:00"}}}}]}},
    ),
    (
        "[WRITE] Formatuj kartę microSD (formatSdCard)",
        "[WRITE] Format microSD card (formatSdCard)",
        {"formatSdCard": {"harddisk_manage": {"format_hd": "1"}}},
    ),
    (
        "[WRITE] Restart kamery (rebootDevice)",
        "[WRITE] Reboot camera (rebootDevice)",
        {"multipleRequest": {"requests": [{"method": "rebootDevice", "params": {"system": {"reboot": "null"}}}]}},
    ),
]

TIMEZONE_PRESETS = [
    ("Europe/Warsaw", "UTC+01:00"),
    ("Europe/London", "UTC-00:00"),
    ("Europe/Berlin", "UTC+01:00"),
    ("UTC", "UTC+00:00"),
]


def attach_click_animation(btn: QPushButton) -> None:
    """Attach a smooth opacity pulse animation whenever a button is pressed."""
    effect = QGraphicsOpacityEffect(btn)
    effect.setOpacity(1.0)
    btn.setGraphicsEffect(effect)
    anim = QPropertyAnimation(effect, b"opacity", btn)
    anim.setDuration(140)
    anim.setStartValue(0.65)
    anim.setEndValue(1.0)
    anim.setEasingCurve(QEasingCurve.OutCubic)
    btn.pressed.connect(anim.start)


def make_button(text: str, secondary: bool = False, danger: bool = False, chip: bool = False) -> QPushButton:
    btn = QPushButton(text)
    if secondary:
        btn.setProperty("secondary", True)
    if danger:
        btn.setProperty("danger", True)
    if chip:
        btn.setProperty("chip", True)
    attach_click_animation(btn)
    return btn


def find_binary(name: str) -> Optional[str]:
    exe_name = f"{name}.exe"
    if getattr(sys, "frozen", False):
        bundled = Path(sys.executable).resolve().parent / exe_name
        if bundled.is_file():
            return str(bundled)
    local_bundled = Path(__file__).resolve().parent / exe_name
    if local_bundled.is_file():
        return str(local_bundled)
    found = shutil.which(name)
    if found:
        return found
    local_app = os.environ.get("LOCALAPPDATA")
    candidates = [Path(rf"C:\ffmpeg\bin\{exe_name}")]
    if local_app:
        candidates.append(Path(local_app) / "Microsoft" / "WinGet" / "Links" / exe_name)
        pkg_root = Path(local_app) / "Microsoft" / "WinGet" / "Packages"
        if pkg_root.exists():
            candidates.extend(pkg_root.glob(f"Gyan.FFmpeg*/*/bin/{exe_name}"))
    for path in candidates:
        if path.is_file():
            return str(path)
    return None


def analyze_frame_obstruction(img: QImage, sensitivity: int = 5) -> Tuple[float, float, float, bool]:
    """Compute brightness mean, stddev, and edge energy on a 32x24 grayscale thumbnail.
    Detects dark boxes, covered lenses, AND bright IR reflections off a hand/wall."""
    tiny = img.scaled(32, 24, Qt.IgnoreAspectRatio, Qt.FastTransformation).convertToFormat(QImage.Format_Grayscale8)
    w, h = tiny.width(), tiny.height()
    if w < 2 or h < 2:
        return 128.0, 50.0, 20.0, False
    ptr = tiny.constBits()
    stride = tiny.bytesPerLine()
    rows: List[bytes] = [bytes(ptr[y * stride : y * stride + w]) for y in range(h)]

    total = 0.0
    total_sq = 0.0
    edge_sum = 0.0
    edge_n = 0
    n = w * h
    for y in range(h):
        r = rows[y]
        r_prev = rows[y - 1] if y > 0 else None
        for x in range(w):
            v = float(r[x])
            total += v
            total_sq += v * v
            if x > 0:
                edge_sum += abs(v - float(r[x - 1]))
                edge_n += 1
            if r_prev is not None:
                edge_sum += abs(v - float(r_prev[x]))
                edge_n += 1
    mean = total / n
    var = max(0.0, (total_sq / n) - (mean * mean))
    stddev = math.sqrt(var)
    edge = edge_sum / max(1, edge_n)

    # 5 sensitivity profiles (1..5) stepping by 2, centered at 3 (dark_thr=32, std_thr=19)
    s = max(1, min(5, sensitivity))
    dark_thr = 26.0 + s * 2.0        # 28, 30, 32, 34, 36
    std_thr = 13.0 + s * 2.0         # 15, 17, 19, 21, 23
    edge_thr = 2.0 + s * 0.5         # 2.5, 3.0, 3.5, 4.0, 4.5
    std_cap = 24.0 + s * 2.0         # 26, 28, 30, 32, 34
    is_obstructed = (mean < dark_thr) or (stddev < std_thr) or (edge < edge_thr and stddev < std_cap)
    return mean, stddev, edge, is_obstructed


def image_to_tiny_gray(img: QImage) -> bytes:
    """Return raw 32x24 grayscale bytes for fast frame-diff motion detection."""
    tiny = img.scaled(32, 24, Qt.IgnoreAspectRatio, Qt.FastTransformation).convertToFormat(QImage.Format_Grayscale8)
    w, h = tiny.width(), tiny.height()
    ptr = tiny.constBits()
    stride = tiny.bytesPerLine()
    return b"".join(bytes(ptr[y * stride : y * stride + w]) for y in range(h))


def compute_frame_motion(prev_gray: bytes, cur_gray: bytes, sensitivity: int = 5) -> Tuple[float, bool]:
    """Mean absolute pixel difference between two 32x24 grayscale frames."""
    if not prev_gray or len(prev_gray) != len(cur_gray):
        return 0.0, False
    diff_sum = sum(abs(a - b) for a, b in zip(prev_gray, cur_gray))
    mean_diff = diff_sum / max(1, len(cur_gray))
    # Sensitivity 1..10: higher sensitivity = lower threshold (20..4)
    thr = max(3.5, 22.0 - sensitivity * 1.8)
    return mean_diff, mean_diff >= thr


class AsyncBridge(QObject):
    """Runs a dedicated asyncio event loop in a daemon thread and marshals results to Qt."""

    completed = Signal(object, object)
    failed = Signal(object, str)

    def __init__(self) -> None:
        super().__init__()
        self.loop = asyncio.new_event_loop()
        self._thread = threading.Thread(target=self._run_loop, daemon=True)
        self._thread.start()
        self.completed.connect(lambda cb, res: cb(res) if cb else None)
        self.failed.connect(lambda cb, msg: cb(msg) if cb else None)

    def _run_loop(self) -> None:
        asyncio.set_event_loop(self.loop)
        self.loop.run_forever()

    def run(
        self,
        coro: Any,
        on_done: Optional[Callable[[Any], None]] = None,
        on_err: Optional[Callable[[str], None]] = None,
    ) -> None:
        future = asyncio.run_coroutine_threadsafe(coro, self.loop)

        def _done_cb(fut: Any) -> None:
            try:
                res = fut.result()
                self.completed.emit(on_done, res)
            except Exception as exc:
                self.failed.emit(on_err, str(exc))

        future.add_done_callback(_done_cb)

    def shutdown(self) -> None:
        self.loop.call_soon_threadsafe(self.loop.stop)


class VideoWorker(QThread):
    """Streams MJPEG frames from RTSP via ffmpeg subprocess without blocking UI."""

    frame_ready = Signal()
    stream_error = Signal(str)

    def __init__(self, rtsp_url: str, ffmpeg_bin: str) -> None:
        super().__init__()
        self.rtsp_url = rtsp_url
        self.ffmpeg_bin = ffmpeg_bin
        self._stop_flag = False
        self._proc: Optional[subprocess.Popen[bytes]] = None
        self._frame_lock = threading.Lock()
        self._latest_frame: Optional[QImage] = None

    def take_latest_frame(self) -> Optional[QImage]:
        with self._frame_lock:
            img = self._latest_frame
            self._latest_frame = None
            return img

    def stop(self) -> None:
        self._stop_flag = True
        if self._proc and self._proc.poll() is None:
            self._proc.kill()

    def run(self) -> None:
        cmd = [
            self.ffmpeg_bin,
            "-loglevel",
            "error",
            "-fflags",
            "nobuffer",
            "-flags",
            "low_delay",
            "-probesize",
            "32768",
            "-analyzeduration",
            "0",
            "-timeout",
            "5000000",
            "-rtsp_transport",
            "tcp",
            "-i",
            self.rtsp_url,
            "-fps_mode",
            "passthrough",
            "-f",
            "mpjpeg",
            "-q:v",
            "4",
            "pipe:1",
        ]
        creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        try:
            self._proc = subprocess.Popen(
                cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, creationflags=creationflags
            )
        except Exception as exc:
            self.stream_error.emit(f"ffmpeg error: {exc}")
            return

        assert self._proc.stdout is not None
        assert self._proc.stderr is not None

        # Drain stderr continuously in a daemon thread to prevent pipe buffer deadlock on Windows
        err_lines: deque[str] = deque(maxlen=20)

        def _drain_stderr() -> None:
            assert self._proc is not None and self._proc.stderr is not None
            try:
                for raw_line in iter(self._proc.stderr.readline, b""):
                    txt = raw_line.decode("utf-8", errors="replace").strip()
                    if txt:
                        err_lines.append(txt)
            except Exception:
                pass

        stderr_thread = threading.Thread(target=_drain_stderr, daemon=True)
        stderr_thread.start()

        buf = bytearray()
        got_any_frame = False
        read_fn = getattr(self._proc.stdout, "read1", self._proc.stdout.read)
        while not self._stop_flag:
            chunk = read_fn(65536)
            if not chunk:
                break
            buf.extend(chunk)
            latest_jpg: Optional[bytes] = None
            pos = 0
            while True:
                soi = buf.find(b"\xff\xd8", pos)
                if soi == -1:
                    break
                eoi = buf.find(b"\xff\xd9", soi + 2)
                if eoi == -1:
                    pos = soi
                    break
                latest_jpg = bytes(buf[soi : eoi + 2])
                pos = eoi + 2
            if pos > 0:
                del buf[:pos]
            if latest_jpg is not None:
                img = QImage.fromData(latest_jpg, "JPEG")
                if not img.isNull():
                    got_any_frame = True
                    with self._frame_lock:
                        self._latest_frame = img
                    self.frame_ready.emit()

        if not self._stop_flag and not got_any_frame:
            stderr_thread.join(timeout=0.5)
            err = "\n".join(err_lines).strip()
            self.stream_error.emit(err or "No RTSP frames received.")
        if self._proc.poll() is None:
            self._proc.kill()
            self._proc.wait()


class MainWindow(QMainWindow):
    """Main desktop window: responsive live view on left, verified settings tabs on right."""

    _sig_lan_found = Signal(object)

    def __init__(self) -> None:
        super().__init__()
        self._sig_lan_found.connect(self._on_lan_scan_done)
        self.client = CameraClient()
        self.bridge = AsyncBridge()
        self.video_worker: Optional[VideoWorker] = None
        self.audio_proc: Optional[subprocess.Popen[bytes]] = None
        self.last_image: Optional[QImage] = None
        self._last_summary: Dict[str, Any] = {}
        self._switch_buttons: Dict[str, QPushButton] = {}
        self._preset_chips: List[QPushButton] = []
        self._mask_enabled = False
        self._alarm_active = False
        self._track_enabled = False
        self._last_clock_text = "—"

        # Tamper watchdog state
        self._tamper_last_check = 0.0
        self._tamper_bad_since: Optional[float] = None
        self._tamper_good_since: Optional[float] = None
        self._tamper_triggered = False

        # Live event monitor state (getLastAlarmInfo + local PC motion diff)
        self._last_alarm_ts_seen: str = ""
        self._event_history: List[str] = []
        self._prev_motion_gray: bytes = b""
        self._last_pc_motion_ts: float = 0.0
        self._event_poll_timer = QTimer(self)
        self._event_poll_timer.setInterval(2500)
        self._event_poll_timer.timeout.connect(self._poll_last_alarm)

        # Load profiles (multi-camera ready)
        self.profiles: Dict[str, CameraProfile] = load_profiles()
        self.current_profile_name = "default" if "default" in self.profiles else next(iter(self.profiles))
        prof = self.profiles.get(self.current_profile_name)
        self.lang = prof.language if (prof and prof.language in ("pl", "en")) else "pl"
        self.theme_mode = prof.theme if (prof and prof.theme in ("auto", "dark", "light")) else "auto"

        self.setMinimumSize(740, 560)
        self.resize(1160, 760)
        self._build_menu()
        self._build_ui()
        self._populate_profile_combo()
        self._load_profile_into_ui(prof)
        self._apply_theme(self.theme_mode, persist=False)
        self._apply_language()
        self._refresh_guard_badge()

        app = QApplication.instance()
        if app is not None and hasattr(app.styleHints(), "colorSchemeChanged"):
            app.styleHints().colorSchemeChanged.connect(self._on_system_color_scheme_changed)

    def t(self, key: str) -> str:
        return TR.get(self.lang, TR["pl"]).get(key, key)

    def _build_menu(self) -> None:
        menu = self.menuBar()
        self.m_file = menu.addMenu("")
        self.act_snap = QAction(self)
        self.act_snap.triggered.connect(self.on_snapshot)
        self.act_export_cfg = QAction(self)
        self.act_export_cfg.triggered.connect(self.on_export_config)
        self.act_import_cfg = QAction(self)
        self.act_import_cfg.triggered.connect(self.on_import_config)
        self.act_exit = QAction(self)
        self.act_exit.triggered.connect(self.close)
        self.m_file.addAction(self.act_snap)
        self.m_file.addSeparator()
        self.m_file.addActions([self.act_export_cfg, self.act_import_cfg])
        self.m_file.addSeparator()
        self.m_file.addAction(self.act_exit)

        self.m_cam = menu.addMenu("")
        self.act_refresh = QAction(self)
        self.act_refresh.triggered.connect(self.on_refresh_all)
        self.act_wizard = QAction(self)
        self.act_wizard.triggered.connect(self.on_open_ap_wizard)
        self.act_new_profile = QAction(self)
        self.act_new_profile.triggered.connect(self.on_add_profile)
        self.act_unlock = QAction(self)
        self.act_unlock.triggered.connect(self.on_unlock_guard)
        self.act_reboot = QAction(self)
        self.act_reboot.triggered.connect(self.on_reboot_camera)
        self.m_cam.addActions([self.act_refresh, self.act_wizard, self.act_new_profile])
        self.m_cam.addSeparator()
        self.m_cam.addActions([self.act_unlock, self.act_reboot])

        self.m_view = menu.addMenu("")
        self.m_theme = self.m_view.addMenu("")
        theme_grp = QActionGroup(self)
        self.act_theme_auto = QAction(self, checkable=True)
        self.act_theme_dark = QAction(self, checkable=True)
        self.act_theme_light = QAction(self, checkable=True)
        for act, mode in (
            (self.act_theme_auto, "auto"),
            (self.act_theme_dark, "dark"),
            (self.act_theme_light, "light"),
        ):
            theme_grp.addAction(act)
            self.m_theme.addAction(act)
            act.triggered.connect(lambda _=False, m=mode: self._apply_theme(m, persist=True))

        self.m_lang = self.m_view.addMenu("")
        lang_grp = QActionGroup(self)
        self.act_lang_pl = QAction("Polski", self, checkable=True)
        self.act_lang_en = QAction("English", self, checkable=True)
        lang_grp.addAction(self.act_lang_pl)
        lang_grp.addAction(self.act_lang_en)
        self.m_lang.addActions([self.act_lang_pl, self.act_lang_en])
        self.act_lang_pl.triggered.connect(lambda: self._set_language("pl"))
        self.act_lang_en.triggered.connect(lambda: self._set_language("en"))

        self.m_help = menu.addMenu("")
        self.act_about = QAction(self)
        self.act_about.triggered.connect(
            lambda: QMessageBox.information(self, self.t("about_title"), self.t("about_body"))
        )
        self.m_help.addAction(self.act_about)

    def _build_ui(self) -> None:
        central = QWidget()
        self.setCentralWidget(central)
        root = QVBoxLayout(central)
        root.setContentsMargins(8, 6, 8, 6)
        root.setSpacing(6)

        # Compact 3-row TopBar so nothing clips on narrower windows or 125-150% DPI scaling
        top_frame = QFrame()
        top_frame.setObjectName("TopBar")
        top_vbox = QVBoxLayout(top_frame)
        top_vbox.setContentsMargins(8, 5, 8, 5)
        top_vbox.setSpacing(4)

        # Row 1: Profile + Camera HTTPS (443)
        row1 = QHBoxLayout()
        row1.setSpacing(5)
        self.lbl_profile = QLabel()
        self.profile_combo = QComboBox()
        self.profile_combo.setMinimumWidth(70)
        self.profile_combo.setMaximumWidth(120)
        self.profile_combo.currentTextChanged.connect(self.on_profile_changed)

        self.lbl_cam_ip = QLabel()
        self.host_edit = QLineEdit("192.168.1.100")
        self.host_edit.setMinimumWidth(98)
        self.host_edit.setMaximumWidth(130)
        self.user_edit = QLineEdit("admin")
        self.user_edit.setMinimumWidth(56)
        self.user_edit.setMaximumWidth(82)
        self.pass_edit = QLineEdit()
        self.pass_edit.setEchoMode(QLineEdit.Password)
        self.pass_edit.setMinimumWidth(80)
        self.save_cam_pw_chk = QCheckBox()
        self.btn_connect = make_button("")
        self.btn_connect.clicked.connect(self.on_connect)
        self.btn_disconnect = make_button("", secondary=True)
        self.btn_disconnect.clicked.connect(self.on_disconnect)
        self.mode_combo = QComboBox()
        self.mode_combo.addItems(["OpenFW :80", "Stock :443"])
        self.mode_combo.currentIndexChanged.connect(self.on_mode_changed)
        self.btn_scan_lan = make_button("Skanuj LAN", secondary=True)
        self.btn_scan_lan.clicked.connect(self.on_scan_lan)

        row1.addWidget(self.lbl_profile)
        row1.addWidget(self.profile_combo)
        row1.addWidget(self.mode_combo)
        row1.addWidget(self.lbl_cam_ip)
        row1.addWidget(self.host_edit)
        row1.addWidget(self.btn_scan_lan)
        row1.addWidget(self.user_edit)
        row1.addWidget(self.pass_edit, stretch=1)
        row1.addWidget(self.save_cam_pw_chk)
        row1.addWidget(self.btn_connect)
        row1.addWidget(self.btn_disconnect)
        top_vbox.addLayout(row1)

        # Row 2: RTSP Stream (554) + Connection/Guard status badges
        row2 = QHBoxLayout()
        row2.setSpacing(5)
        self.lbl_rtsp = QLabel()
        self.rtsp_user_edit = QLineEdit("mc200rtsp")
        self.rtsp_user_edit.setMinimumWidth(78)
        self.rtsp_user_edit.setMaximumWidth(115)
        self.rtsp_pass_edit = QLineEdit()
        self.rtsp_pass_edit.setEchoMode(QLineEdit.Password)
        self.rtsp_pass_edit.setMinimumWidth(80)
        self.save_rtsp_pw_chk = QCheckBox()
        self.btn_rtsp_save = make_button("", secondary=True)
        self.btn_rtsp_save.clicked.connect(self.on_save_rtsp_account)
        self.conn_badge = QLabel()
        self.guard_badge = QLabel()

        row2.addWidget(self.lbl_rtsp)
        row2.addWidget(self.rtsp_user_edit)
        row2.addWidget(self.rtsp_pass_edit, stretch=1)
        row2.addWidget(self.save_rtsp_pw_chk)
        row2.addWidget(self.btn_rtsp_save)
        row2.addStretch()
        row2.addWidget(self.conn_badge)
        row2.addWidget(self.guard_badge)
        top_vbox.addLayout(row2)

        # Row 3: Full-width wrapping RTSP hint (never clips mid-word)
        self.lbl_rtsp_hint = QLabel()
        self.lbl_rtsp_hint.setStyleSheet("color: #94a3b8; font-size: 11px;")
        self.lbl_rtsp_hint.setWordWrap(True)
        top_vbox.addWidget(self.lbl_rtsp_hint)
        root.addWidget(top_frame)

        # Responsive Splitter
        self.openfw_panel = OpenFWPanel(lambda: self.host_edit.text().strip())
        self.video_stack = QStackedWidget()
        self.video_stack.addWidget(self._build_video_pane())
        self.video_stack.addWidget(self.openfw_panel.video_pane)

        self.right_stack = QStackedWidget()
        self.right_stack.addWidget(self._build_right_tabs())
        self.right_stack.addWidget(self.openfw_panel)

        self.splitter = QSplitter(Qt.Horizontal)
        self.splitter.addWidget(self.video_stack)
        self.splitter.addWidget(self.right_stack)
        self.splitter.setCollapsible(0, False)
        self.splitter.setCollapsible(1, False)
        self.splitter.setStretchFactor(0, 3)
        self.splitter.setStretchFactor(1, 2)
        self.splitter.setSizes([640, 500])
        root.addWidget(self.splitter, stretch=1)
        self.on_mode_changed(0)

    def _build_video_pane(self) -> QWidget:
        pane = QWidget()
        layout = QVBoxLayout(pane)
        layout.setContentsMargins(0, 0, 4, 0)
        layout.setSpacing(6)

        # QSizePolicy.Ignored ensures QPixmap never blocks shrinking the window!
        self.video_label = QLabel()
        self.video_label.setAlignment(Qt.AlignCenter)
        self.video_label.setMinimumSize(320, 200)
        self.video_label.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Ignored)
        self.video_label.setWordWrap(True)
        self.video_label.setStyleSheet(
            "background:#020617; color:#64748b; border:1px solid #334155; border-radius:8px; font-size:14px; padding:8px;"
        )
        layout.addWidget(self.video_label, stretch=1)

        # 2-row compact control bar below video
        vctrl1 = QHBoxLayout()
        vctrl1.setSpacing(6)
        self.stream_combo = QComboBox()
        self.stream_combo.addItems(["stream2", "stream1"])
        self.btn_start = make_button("")
        self.btn_start.clicked.connect(self.on_start_video)
        self.btn_stop = make_button("", secondary=True)
        self.btn_stop.clicked.connect(self.on_stop_video)
        self.btn_snap = make_button("", secondary=True)
        self.btn_snap.clicked.connect(self.on_snapshot)
        self.btn_audio_listen = make_button("", secondary=True)
        self.btn_audio_listen.clicked.connect(self.on_toggle_audio_listen)
        vctrl1.addWidget(self.stream_combo, stretch=1)
        vctrl1.addWidget(self.btn_start)
        vctrl1.addWidget(self.btn_stop)
        vctrl1.addWidget(self.btn_snap)
        vctrl1.addWidget(self.btn_audio_listen)
        layout.addLayout(vctrl1)

        vctrl2 = QHBoxLayout()
        vctrl2.setSpacing(6)
        self.btn_privacy = make_button("", secondary=True)
        self.btn_privacy.clicked.connect(self.on_toggle_privacy)
        self.btn_alarm = make_button("", danger=True)
        self.btn_alarm.clicked.connect(self.on_toggle_alarm)
        self.evt_badge_lbl = QLabel()
        self.evt_badge_lbl.setStyleSheet("padding:4px 8px; border-radius:6px; background:#1e293b; color:#94a3b8; font-size:12px;")
        vctrl2.addWidget(self.btn_privacy)
        vctrl2.addWidget(self.btn_alarm)
        vctrl2.addStretch()
        vctrl2.addWidget(self.evt_badge_lbl)
        layout.addLayout(vctrl2)
        return pane

    def _build_right_tabs(self) -> QTabWidget:
        self.tabs = QTabWidget()
        self.tabs.setMinimumWidth(400)
        self.tabs.addTab(self._build_control_tab(), "")
        self.tabs.addTab(self._build_image_tab(), "")
        self.tabs.addTab(self._build_network_sd_tab(), "")
        self.tabs.addTab(self._build_console_tab(), "")
        return self.tabs

    def _build_control_tab(self) -> QWidget:
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
        w = QWidget()
        layout = QVBoxLayout(w)

        # Symmetrical 3x3 PTZ D-Pad
        self.grp_ptz = QGroupBox()
        ptz_outer = QVBoxLayout(self.grp_ptz)
        grid = QGridLayout()
        grid.setSpacing(6)
        btn_up = make_button("▲", secondary=True)
        btn_down = make_button("▼", secondary=True)
        btn_left = make_button("◀", secondary=True)
        btn_right = make_button("▶", secondary=True)
        self.btn_ptz_center = make_button("●", secondary=True)
        for b in (btn_up, btn_down, btn_left, btn_right, self.btn_ptz_center):
            b.setFixedSize(58, 40)
            b.setStyleSheet("font-size: 15px;")
        btn_up.clicked.connect(lambda: self.on_ptz("tilt_up"))
        btn_down.clicked.connect(lambda: self.on_ptz("tilt_down"))
        btn_left.clicked.connect(lambda: self.on_ptz_horizontal("left"))
        btn_right.clicked.connect(lambda: self.on_ptz_horizontal("right"))
        self.btn_ptz_center.clicked.connect(self.on_ptz_center)
        grid.addWidget(btn_up, 0, 1, Qt.AlignCenter)
        grid.addWidget(btn_left, 1, 0, Qt.AlignCenter)
        grid.addWidget(self.btn_ptz_center, 1, 1, Qt.AlignCenter)
        grid.addWidget(btn_right, 1, 2, Qt.AlignCenter)
        grid.addWidget(btn_down, 2, 1, Qt.AlignCenter)
        grid_wrap = QHBoxLayout()
        grid_wrap.addStretch()
        grid_wrap.addLayout(grid)
        grid_wrap.addStretch()
        ptz_outer.addLayout(grid_wrap)
        self.invert_pan_chk = QCheckBox()
        ptz_outer.addWidget(self.invert_pan_chk)
        layout.addWidget(self.grp_ptz)

        # Camera Alerts & 24/7 Schedule (verified: setAlertConfig, setAlertPlan, setDetectionConfig)
        self.grp_alerts = QGroupBox()
        al_lay = QVBoxLayout(self.grp_alerts)
        self.alert_cfg_chk = QCheckBox()
        self.alert_plan_chk = QCheckBox()
        self.det_motion_chk = QCheckBox()
        self.det_people_chk = QCheckBox()
        self.btn_alerts_save = make_button("")
        self.btn_alerts_save.clicked.connect(self.on_save_alerts)
        al_lay.addWidget(self.alert_cfg_chk)
        al_lay.addWidget(self.alert_plan_chk)
        al_lay.addWidget(self.det_motion_chk)
        al_lay.addWidget(self.det_people_chk)
        al_lay.addWidget(self.btn_alerts_save)
        layout.addWidget(self.grp_alerts)

        # Live Event Monitor (Point 11: getLastAlarmInfo polling)
        self.grp_events = QGroupBox()
        ev_lay = QVBoxLayout(self.grp_events)
        self.evt_monitor_chk = QCheckBox()
        self.evt_monitor_chk.toggled.connect(self._on_event_monitor_toggled)
        ev_lay.addWidget(self.evt_monitor_chk)
        self.evt_local_motion_chk = QCheckBox()
        ev_lay.addWidget(self.evt_local_motion_chk)
        ms_row = QHBoxLayout()
        self.lbl_motion_sens = QLabel()
        self.motion_sens_slider = QSlider(Qt.Horizontal)
        self.motion_sens_slider.setRange(1, 10)
        self.motion_sens_slider.setValue(6)
        self.motion_sens_val = QLabel("6")
        self.motion_sens_slider.valueChanged.connect(lambda v: self.motion_sens_val.setText(str(v)))
        ms_row.addWidget(self.lbl_motion_sens)
        ms_row.addWidget(self.motion_sens_slider, stretch=1)
        ms_row.addWidget(self.motion_sens_val)
        ev_lay.addLayout(ms_row)
        ev_opts = QHBoxLayout()
        self.evt_snap_chk = QCheckBox()
        self.evt_beep_chk = QCheckBox()
        self.evt_beep_chk.setChecked(True)
        self.evt_siren_chk = QCheckBox()
        ev_opts.addWidget(self.evt_snap_chk)
        ev_opts.addWidget(self.evt_beep_chk)
        ev_opts.addWidget(self.evt_siren_chk)
        ev_lay.addLayout(ev_opts)
        self.evt_history_edit = QPlainTextEdit()
        self.evt_history_edit.setReadOnly(True)
        self.evt_history_edit.setMaximumHeight(90)
        ev_lay.addWidget(self.evt_history_edit)
        layout.addWidget(self.grp_events)

        # TargetTrack + upgraded Auto-tamper watchdog with live readout & sensitivity
        self.grp_track = QGroupBox()
        tr_lay = QVBoxLayout(self.grp_track)
        track_row = QHBoxLayout()
        self.btn_target_track = make_button("", secondary=True)
        self.btn_target_track.clicked.connect(self.on_toggle_target_track)
        self.lbl_back_time = QLabel()
        self.back_time_combo = QComboBox()
        self.back_time_combo.addItems(["15", "30", "60"])
        self.back_time_combo.setCurrentText("30")
        track_row.addWidget(self.btn_target_track, stretch=1)
        track_row.addWidget(self.lbl_back_time)
        track_row.addWidget(self.back_time_combo)
        self.track_hint_lbl = QLabel()
        self.track_hint_lbl.setStyleSheet("color: #94a3b8; font-size: 11px;")
        self.track_hint_lbl.setWordWrap(True)
        self.tamper_watchdog_chk = QCheckBox()
        sens_row = QHBoxLayout()
        self.lbl_tamper_sens = QLabel()
        self.tamper_sens_slider = QSlider(Qt.Horizontal)
        self.tamper_sens_slider.setRange(1, 5)
        self.tamper_sens_slider.setValue(3)
        self.tamper_sens_val = QLabel("3")
        self.tamper_sens_slider.valueChanged.connect(lambda v: self.tamper_sens_val.setText(str(v)))
        sens_row.addWidget(self.lbl_tamper_sens)
        sens_row.addWidget(self.tamper_sens_slider, stretch=1)
        sens_row.addWidget(self.tamper_sens_val)
        self.tamper_diag_lbl = QLabel("—")
        self.tamper_diag_lbl.setStyleSheet("color: #94a3b8; font-size: 11px;")
        self.tamper_diag_lbl.setWordWrap(True)
        tr_lay.addLayout(track_row)
        tr_lay.addWidget(self.track_hint_lbl)
        tr_lay.addWidget(self.tamper_watchdog_chk)
        tr_lay.addLayout(sens_row)
        tr_lay.addWidget(self.tamper_diag_lbl)
        layout.addWidget(self.grp_track)

        # Presets with hint & clickable quick-name chips
        self.grp_presets = QGroupBox()
        p_lay = QVBoxLayout(self.grp_presets)
        r1 = QHBoxLayout()
        self.preset_combo_ptz = QComboBox()
        self.btn_p_go = make_button("")
        self.btn_p_del = make_button("", secondary=True)
        self.btn_p_go.clicked.connect(self.on_goto_preset)
        self.btn_p_del.clicked.connect(self.on_delete_preset)
        r1.addWidget(self.preset_combo_ptz, stretch=1)
        r1.addWidget(self.btn_p_go)
        r1.addWidget(self.btn_p_del)
        p_lay.addLayout(r1)

        self.preset_hint_lbl = QLabel()
        self.preset_hint_lbl.setStyleSheet("color: #94a3b8; font-size: 11px;")
        self.preset_hint_lbl.setWordWrap(True)
        p_lay.addWidget(self.preset_hint_lbl)

        self.chips_lay = QHBoxLayout()
        self.chips_lay.setSpacing(4)
        p_lay.addLayout(self.chips_lay)

        r2 = QHBoxLayout()
        self.preset_name_edit = QLineEdit()
        self.btn_p_save = make_button("", secondary=True)
        self.btn_p_save.clicked.connect(self.on_save_preset)
        r2.addWidget(self.preset_name_edit, stretch=1)
        r2.addWidget(self.btn_p_save)
        p_lay.addLayout(r2)
        layout.addWidget(self.grp_presets)

        # Switches
        self.grp_switches = QGroupBox()
        self.sw_layout = QVBoxLayout(self.grp_switches)
        self.sw_hint_lbl = QLabel()
        self.sw_layout.addWidget(self.sw_hint_lbl)
        layout.addWidget(self.grp_switches)
        layout.addStretch()
        scroll.setWidget(w)
        return scroll

    def _build_image_tab(self) -> QWidget:
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
        w = QWidget()
        layout = QVBoxLayout(w)

        self.grp_video = QGroupBox()
        vf = QFormLayout(self.grp_video)
        self.fps_combo = QComboBox()
        self.fps_combo.addItems(["15", "20", "25"])
        self.fps_combo.setCurrentText("25")
        self.bitrate_combo = QComboBox()
        self.bitrate_combo.addItems(["256", "512", "1024", "1228", "2048"])
        self.bitrate_combo.setCurrentText("2048")
        self.encode_combo = QComboBox()
        self.encode_combo.addItems(["H264"])
        self.encode_combo.setEnabled(False)
        self.dn_combo = QComboBox()
        self.dn_combo.addItems(["auto", "on", "off"])
        self.btn_apply_vid = make_button("")
        self.btn_apply_vid.clicked.connect(self.on_apply_video_settings)

        self.lbl_fps = QLabel()
        self.lbl_bitrate = QLabel()
        self.lbl_codec = QLabel()
        self.lbl_dn = QLabel()
        vf.addRow(self.lbl_fps, self.fps_combo)
        vf.addRow(self.lbl_bitrate, self.bitrate_combo)
        vf.addRow(self.lbl_codec, self.encode_combo)
        vf.addRow(self.lbl_dn, self.dn_combo)
        vf.addRow(self.btn_apply_vid)
        layout.addWidget(self.grp_video)

        # Isolated 180-degree rotation
        self.grp_rot = QGroupBox()
        rot_lay = QHBoxLayout(self.grp_rot)
        self.btn_rot_off = make_button("", secondary=True)
        self.btn_rot_on = make_button("", secondary=True)
        self.btn_rot_off.clicked.connect(lambda: self.on_set_rotation(False))
        self.btn_rot_on.clicked.connect(lambda: self.on_set_rotation(True))
        rot_lay.addWidget(self.btn_rot_off)
        rot_lay.addWidget(self.btn_rot_on)
        layout.addWidget(self.grp_rot)

        # ISP Image Sliders (verified image.common: luma, contrast, saturation, sharpness)
        self.grp_isp = QGroupBox()
        isp_v = QVBoxLayout(self.grp_isp)
        self.lbl_luma = QLabel()
        self.luma_slider, self.luma_val_lbl, luma_row = self._make_volume_row(50)
        self.lbl_contrast = QLabel()
        self.contrast_slider, self.contrast_val_lbl, contrast_row = self._make_volume_row(50)
        self.lbl_sat = QLabel()
        self.sat_slider, self.sat_val_lbl, sat_row = self._make_volume_row(50)
        self.lbl_sharp = QLabel()
        self.sharp_slider, self.sharp_val_lbl, sharp_row = self._make_volume_row(50)
        isp_btns = QHBoxLayout()
        self.btn_isp_save = make_button("")
        self.btn_isp_save.clicked.connect(self.on_save_isp)
        self.btn_isp_reset = make_button("", secondary=True)
        self.btn_isp_reset.clicked.connect(self.on_reset_isp)
        isp_btns.addWidget(self.btn_isp_save)
        isp_btns.addWidget(self.btn_isp_reset)
        for lbl, row in (
            (self.lbl_luma, luma_row),
            (self.lbl_contrast, contrast_row),
            (self.lbl_sat, sat_row),
            (self.lbl_sharp, sharp_row),
        ):
            isp_v.addWidget(lbl)
            isp_v.addLayout(row)
        isp_v.addLayout(isp_btns)
        layout.addWidget(self.grp_isp)

        # OSD
        self.grp_osd = QGroupBox()
        osd_lay = QVBoxLayout(self.grp_osd)
        chk_row = QHBoxLayout()
        self.osd_date_chk = QCheckBox()
        self.osd_date_chk.setChecked(True)
        self.osd_week_chk = QCheckBox()
        chk_row.addWidget(self.osd_date_chk)
        chk_row.addWidget(self.osd_week_chk)
        osd_lay.addLayout(chk_row)
        pos_row = QHBoxLayout()
        self.lbl_osd_pos = QLabel()
        self.osd_pos_combo = QComboBox()
        pos_row.addWidget(self.lbl_osd_pos)
        pos_row.addWidget(self.osd_pos_combo, stretch=1)
        osd_lay.addLayout(pos_row)
        lbl_row = QHBoxLayout()
        self.osd_label_edit = QLineEdit()
        self.btn_osd = make_button("", secondary=True)
        self.btn_osd.clicked.connect(self.on_set_osd)
        lbl_row.addWidget(self.osd_label_edit, stretch=1)
        lbl_row.addWidget(self.btn_osd)
        osd_lay.addLayout(lbl_row)
        layout.addWidget(self.grp_osd)

        # Audio volume with explicit - / slider / + / % readout
        self.grp_audio = QGroupBox()
        aud_v = QVBoxLayout(self.grp_audio)
        self.lbl_mic = QLabel()
        self.mic_slider, self.mic_val_lbl, mic_row = self._make_volume_row(80)
        aud_v.addWidget(self.lbl_mic)
        aud_v.addLayout(mic_row)
        self.lbl_spk = QLabel()
        self.spk_slider, self.spk_val_lbl, spk_row = self._make_volume_row(80)
        aud_v.addWidget(self.lbl_spk)
        aud_v.addLayout(spk_row)
        self.btn_audio_save = make_button("", secondary=True)
        self.btn_audio_save.clicked.connect(self.on_set_audio)
        aud_v.addWidget(self.btn_audio_save)
        layout.addWidget(self.grp_audio)

        layout.addStretch()
        scroll.setWidget(w)
        return scroll

    def _make_volume_row(self, initial: int) -> Tuple[QSlider, QLabel, QHBoxLayout]:
        row = QHBoxLayout()
        btn_minus = make_button("−", secondary=True)
        btn_minus.setFixedSize(32, 28)
        slider = QSlider(Qt.Horizontal)
        slider.setRange(0, 100)
        slider.setValue(initial)
        btn_plus = make_button("+", secondary=True)
        btn_plus.setFixedSize(32, 28)
        val_lbl = QLabel(f"{initial}%")
        val_lbl.setFixedWidth(38)
        val_lbl.setAlignment(Qt.AlignRight | Qt.AlignVCenter)
        slider.valueChanged.connect(lambda v: val_lbl.setText(f"{v}%"))
        btn_minus.clicked.connect(lambda: slider.setValue(max(0, slider.value() - 5)))
        btn_plus.clicked.connect(lambda: slider.setValue(min(100, slider.value() + 5)))
        row.addWidget(btn_minus)
        row.addWidget(slider, stretch=1)
        row.addWidget(btn_plus)
        row.addWidget(val_lbl)
        return slider, val_lbl, row

    def _build_network_sd_tab(self) -> QWidget:
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
        w = QWidget()
        layout = QVBoxLayout(w)

        # microSD card + Recording schedule
        self.grp_sd = QGroupBox()
        sd_lay = QVBoxLayout(self.grp_sd)
        self.sd_status_label = QLabel()
        self.sd_status_label.setWordWrap(True)
        sd_btns = QHBoxLayout()
        self.btn_sd_check = make_button("", secondary=True)
        self.btn_sd_check.clicked.connect(lambda: self.on_read_sd(manual=True))
        self.btn_sd_format = make_button("", danger=True)
        self.btn_sd_format.clicked.connect(self.on_format_sd)
        sd_btns.addWidget(self.btn_sd_check)
        sd_btns.addWidget(self.btn_sd_format)
        rec_row = QHBoxLayout()
        self.lbl_rec_mode = QLabel()
        self.rec_mode_combo = QComboBox()
        self.btn_rec_save = make_button("")
        self.btn_rec_save.clicked.connect(self.on_save_record_plan)
        rec_row.addWidget(self.lbl_rec_mode)
        rec_row.addWidget(self.rec_mode_combo, stretch=1)
        rec_row.addWidget(self.btn_rec_save)
        sd_lay.addWidget(self.sd_status_label)
        sd_lay.addLayout(sd_btns)
        sd_lay.addLayout(rec_row)
        layout.addWidget(self.grp_sd)

        # Time & Timezone (PC sync + manual QDateTimeEdit + auto-sync on connect)
        self.grp_time = QGroupBox()
        tf = QFormLayout(self.grp_time)
        self.lbl_clock_title = QLabel()
        self.clock_val_lbl = QLabel("—")
        self.lbl_tz = QLabel()
        self.tz_combo = QComboBox()
        for zone_id, utc_off in TIMEZONE_PRESETS:
            self.tz_combo.addItem(f"{zone_id} ({utc_off})", (zone_id, utc_off))
        self.lbl_timing = QLabel()
        self.timing_combo = QComboBox()
        self.timing_combo.addItems(["manual", "ntp"])
        self.lbl_manual_dt = QLabel()
        self.manual_dt_edit = QDateTimeEdit(QDateTime.currentDateTime())
        self.manual_dt_edit.setDisplayFormat("yyyy-MM-dd HH:mm:ss")
        self.manual_dt_edit.setCalendarPopup(True)

        self.btn_tz_save = make_button("", secondary=True)
        self.btn_tz_save.clicked.connect(self.on_save_timezone)
        self.btn_onvif_sync = make_button("")
        self.btn_onvif_sync.clicked.connect(lambda: self.on_sync_time_onvif(manual_dt=False))
        self.btn_onvif_manual = make_button("", secondary=True)
        self.btn_onvif_manual.clicked.connect(lambda: self.on_sync_time_onvif(manual_dt=True))
        self.auto_sync_chk = QCheckBox()
        self.auto_sync_chk.toggled.connect(lambda _: self._persist_current_profile())

        tf.addRow(self.lbl_clock_title, self.clock_val_lbl)
        tf.addRow(self.lbl_tz, self.tz_combo)
        tf.addRow(self.lbl_timing, self.timing_combo)
        tf.addRow(self.lbl_manual_dt, self.manual_dt_edit)
        tf.addRow(self.btn_tz_save)
        tf.addRow(self.btn_onvif_sync)
        tf.addRow(self.btn_onvif_manual)
        tf.addRow(self.auto_sync_chk)
        layout.addWidget(self.grp_time)

        # Wi-Fi 2.4 GHz
        self.grp_wifi = QGroupBox()
        wl = QVBoxLayout(self.grp_wifi)
        self.btn_wifi_scan = make_button("", secondary=True)
        self.btn_wifi_scan.clicked.connect(self.on_wifi_scan)
        wl.addWidget(self.btn_wifi_scan)
        self.wifi_table = QTableWidget(0, 4)
        self.wifi_table.setHorizontalHeaderLabels(["SSID", "RSSI", "auth", "enc"])
        self.wifi_table.horizontalHeader().setSectionResizeMode(QHeaderView.Stretch)
        self.wifi_table.setMinimumHeight(130)
        self.wifi_table.cellClicked.connect(self.on_wifi_row_clicked)
        wl.addWidget(self.wifi_table)
        self.wifi_ssid_edit = QLineEdit()
        self.wifi_pass_edit = QLineEdit()
        self.wifi_pass_edit.setEchoMode(QLineEdit.Password)
        self.btn_wifi_join = make_button("")
        self.btn_wifi_join.clicked.connect(self.on_wifi_join)
        wl.addWidget(self.wifi_ssid_edit)
        wl.addWidget(self.wifi_pass_edit)
        wl.addWidget(self.btn_wifi_join)
        layout.addWidget(self.grp_wifi)

        layout.addStretch()
        scroll.setWidget(w)
        return scroll

    def _build_console_tab(self) -> QWidget:
        tab = QWidget()
        layout = QVBoxLayout(tab)

        # 2 compact rows so Console toolbar never overflows
        self.preset_combo = QComboBox()
        self.preset_combo.currentIndexChanged.connect(self._load_console_preset_idx)
        layout.addWidget(self.preset_combo)

        btn_row = QHBoxLayout()
        self.console_write_chk = QCheckBox()
        self.btn_send_json = make_button("")
        self.btn_send_json.clicked.connect(self.on_send_raw)
        self.btn_logs = make_button("", secondary=True)
        self.btn_logs.clicked.connect(self._refresh_logs)
        self.btn_clear_console = make_button("", secondary=True)
        self.btn_clear_console.clicked.connect(lambda: self.raw_output.clear())
        btn_row.addWidget(self.console_write_chk)
        btn_row.addStretch()
        btn_row.addWidget(self.btn_send_json)
        btn_row.addWidget(self.btn_logs)
        btn_row.addWidget(self.btn_clear_console)
        layout.addLayout(btn_row)

        self.raw_input = QPlainTextEdit()
        self.raw_output = QPlainTextEdit()
        self.raw_output.setReadOnly(True)
        layout.addWidget(self.raw_input, stretch=1)
        layout.addWidget(self.raw_output, stretch=2)
        return tab

    # --- Theme & Language ---
    def _effective_dark(self, mode: str) -> bool:
        if mode == "dark":
            return True
        if mode == "light":
            return False
        app = QApplication.instance()
        if app is not None and hasattr(app.styleHints(), "colorScheme"):
            return app.styleHints().colorScheme() != Qt.ColorScheme.Light
        return True

    def _apply_theme(self, mode: str, persist: bool = True) -> None:
        self.theme_mode = mode if mode in ("auto", "dark", "light") else "auto"
        self.act_theme_auto.setChecked(self.theme_mode == "auto")
        self.act_theme_dark.setChecked(self.theme_mode == "dark")
        self.act_theme_light.setChecked(self.theme_mode == "light")
        is_dark = self._effective_dark(self.theme_mode)
        app = QApplication.instance()
        if app is not None:
            app.setStyleSheet(DARK_QSS if is_dark else LIGHT_QSS)
        self._refresh_guard_badge()
        if persist:
            self._persist_current_profile()

    def _on_system_color_scheme_changed(self, _scheme: Any) -> None:
        if self.theme_mode == "auto":
            self._apply_theme("auto", persist=False)

    def _set_language(self, lang: str) -> None:
        self.lang = "en" if lang == "en" else "pl"
        self._apply_language()
        self._persist_current_profile()

    def _rebuild_preset_chips(self) -> None:
        while self.chips_lay.count():
            item = self.chips_lay.takeAt(0)
            if item.widget():
                item.widget().deleteLater()
        self._preset_chips.clear()
        for name in self.t("preset_chips").split(","):
            chip = make_button(name.strip(), chip=True)
            chip.clicked.connect(lambda _=False, n=name.strip(): self.preset_name_edit.setText(n))
            self.chips_lay.addWidget(chip)
            self._preset_chips.append(chip)
        self.chips_lay.addStretch()

    def _apply_language(self) -> None:
        self.setWindowTitle(self.t("window_title"))
        self.act_lang_pl.setChecked(self.lang == "pl")
        self.act_lang_en.setChecked(self.lang == "en")

        self.m_file.setTitle(self.t("menu_file"))
        self.act_snap.setText(self.t("menu_snap"))
        self.act_export_cfg.setText(self.t("menu_export_cfg"))
        self.act_import_cfg.setText(self.t("menu_import_cfg"))
        self.act_exit.setText(self.t("menu_exit"))
        self.m_cam.setTitle(self.t("menu_camera"))
        self.act_refresh.setText(self.t("menu_refresh"))
        self.act_wizard.setText(self.t("menu_wizard"))
        self.act_new_profile.setText(self.t("menu_new_profile"))
        self.act_unlock.setText(self.t("menu_unlock"))
        self.act_reboot.setText(self.t("menu_reboot"))
        self.m_view.setTitle(self.t("menu_view"))
        self.m_theme.setTitle(self.t("menu_theme"))
        self.act_theme_auto.setText(self.t("theme_auto"))
        self.act_theme_dark.setText(self.t("theme_dark"))
        self.act_theme_light.setText(self.t("theme_light"))
        self.m_lang.setTitle(self.t("menu_lang"))
        self.m_help.setTitle(self.t("menu_help"))
        self.act_about.setText(self.t("menu_about"))

        self.lbl_profile.setText(self.t("cam_profile"))
        self.lbl_cam_ip.setText(self.t("cam_ip"))
        self.pass_edit.setPlaceholderText(self.t("cam_pw_ph"))
        self.save_cam_pw_chk.setText(self.t("remember"))
        self.btn_connect.setText(self.t("connect"))
        self.btn_disconnect.setText(self.t("disconnect"))
        self.lbl_rtsp.setText(self.t("stream_rtsp"))
        self.rtsp_user_edit.setPlaceholderText(self.t("rtsp_user_ph"))
        self.rtsp_pass_edit.setPlaceholderText(self.t("rtsp_pw_ph"))
        self.save_rtsp_pw_chk.setText(self.t("remember"))
        self.btn_rtsp_save.setText(self.t("set_rtsp"))
        self.lbl_rtsp_hint.setText(self.t("rtsp_hint"))

        idx = self.stream_combo.currentIndex()
        self.stream_combo.blockSignals(True)
        self.stream_combo.clear()
        self.stream_combo.addItem(self.t("stream_s2"), "stream2")
        self.stream_combo.addItem(self.t("stream_s1"), "stream1")
        self.stream_combo.setCurrentIndex(max(0, idx))
        self.stream_combo.blockSignals(False)
        if self.video_worker is None and self.last_image is None:
            self.video_label.setText(self.t("video_idle"))
        self.btn_start.setText(self.t("btn_start"))
        self.btn_stop.setText(self.t("btn_stop"))
        self.btn_snap.setText(self.t("btn_snap"))
        self.btn_audio_listen.setText(self.t("btn_audio_on") if self.audio_proc else self.t("btn_audio_off"))
        self._update_privacy_btn()
        self._update_alarm_btn()
        if not self._event_history:
            self.evt_badge_lbl.setText(self.t("evt_none"))

        self.tabs.setTabText(0, self.t("tab_control"))
        self.tabs.setTabText(1, self.t("tab_image"))
        self.tabs.setTabText(2, self.t("tab_sd_net"))
        self.tabs.setTabText(3, self.t("tab_console"))

        self.grp_ptz.setTitle(self.t("grp_ptz"))
        self.btn_ptz_center.setToolTip(self.t("ptz_center_tip"))
        self.invert_pan_chk.setText(self.t("invert_pan"))

        self.grp_alerts.setTitle(self.t("grp_alerts"))
        self.alert_cfg_chk.setText(self.t("alert_cfg_chk"))
        self.alert_plan_chk.setText(self.t("alert_plan_chk"))
        self.det_motion_chk.setText(self.t("det_motion_chk"))
        self.det_people_chk.setText(self.t("det_people_chk"))
        self.btn_alerts_save.setText(self.t("btn_alerts_save"))

        self.grp_events.setTitle(self.t("grp_events"))
        self.evt_monitor_chk.setText(self.t("evt_monitor_chk"))
        self.evt_local_motion_chk.setText(self.t("evt_local_motion_chk"))
        self.lbl_motion_sens.setText(self.t("evt_motion_sens"))
        self.evt_snap_chk.setText(self.t("evt_snap_chk"))
        self.evt_beep_chk.setText(self.t("evt_beep_chk"))
        self.evt_siren_chk.setText(self.t("evt_siren_chk"))

        self.grp_track.setTitle(self.t("grp_track"))
        self._update_track_btn()
        self.lbl_back_time.setText(self.t("lbl_back_time"))
        self.track_hint_lbl.setText(self.t("track_hint"))
        self.tamper_watchdog_chk.setText(self.t("tamper_watchdog"))
        self.lbl_tamper_sens.setText(self.t("tamper_sens"))

        self.grp_presets.setTitle(self.t("grp_presets"))
        self.preset_hint_lbl.setText(self.t("preset_hint"))
        self._rebuild_preset_chips()
        self.btn_p_go.setText(self.t("btn_go"))
        self.btn_p_del.setText(self.t("btn_del"))
        self.btn_p_save.setText(self.t("btn_save"))
        self.preset_name_edit.setPlaceholderText(self.t("preset_ph"))
        self.grp_switches.setTitle(self.t("grp_switches"))
        if self._last_summary:
            self._populate_switches(self._last_summary)
        else:
            self.sw_hint_lbl.setText(self.t("switches_hint"))

        self.grp_video.setTitle(self.t("grp_video"))
        self.lbl_fps.setText(self.t("lbl_fps"))
        self.lbl_bitrate.setText(self.t("lbl_bitrate"))
        self.lbl_codec.setText(self.t("lbl_codec"))
        self.lbl_dn.setText(self.t("lbl_dn"))
        dn_idx = self.dn_combo.currentIndex()
        self.dn_combo.clear()
        self.dn_combo.addItems([self.t("dn_auto"), self.t("dn_on"), self.t("dn_off")])
        self.dn_combo.setCurrentIndex(max(0, dn_idx))
        self.btn_apply_vid.setText(self.t("btn_apply_vid"))
        self.grp_rot.setTitle(self.t("grp_rot"))
        self.btn_rot_off.setText(self.t("btn_rot_off"))
        self.btn_rot_on.setText(self.t("btn_rot_on"))
        self.grp_isp.setTitle(self.t("grp_isp"))
        self.lbl_luma.setText(self.t("lbl_luma"))
        self.lbl_contrast.setText(self.t("lbl_contrast"))
        self.lbl_sat.setText(self.t("lbl_sat"))
        self.lbl_sharp.setText(self.t("lbl_sharp"))
        self.btn_isp_save.setText(self.t("btn_isp_save"))
        self.btn_isp_reset.setText(self.t("btn_isp_reset"))

        self.grp_osd.setTitle(self.t("grp_osd"))
        self.osd_date_chk.setText(self.t("osd_date"))
        self.osd_week_chk.setText(self.t("osd_week"))
        self.lbl_osd_pos.setText(self.t("lbl_osd_pos"))
        p_idx = max(0, self.osd_pos_combo.currentIndex())
        self.osd_pos_combo.blockSignals(True)
        self.osd_pos_combo.clear()
        for key, code in (
            ("osd_pos_tl", "top_left"),
            ("osd_pos_tr", "top_right"),
            ("osd_pos_bl", "bottom_left"),
            ("osd_pos_br", "bottom_right"),
        ):
            self.osd_pos_combo.addItem(self.t(key), code)
        self.osd_pos_combo.setCurrentIndex(p_idx)
        self.osd_pos_combo.blockSignals(False)
        self.osd_label_edit.setPlaceholderText(self.t("osd_ph"))
        self.btn_osd.setText(self.t("btn_osd"))
        self.grp_audio.setTitle(self.t("grp_audio"))
        self.lbl_mic.setText(self.t("lbl_mic"))
        self.lbl_spk.setText(self.t("lbl_spk"))
        self.btn_audio_save.setText(self.t("btn_save"))

        self.grp_sd.setTitle(self.t("grp_sd"))
        if not self.client.is_connected:
            self.sd_status_label.setText(self.t("sd_hint"))
        self.btn_sd_check.setText(self.t("btn_sd_check"))
        self.btn_sd_format.setText(self.t("btn_sd_format"))
        self.lbl_rec_mode.setText(self.t("lbl_rec_mode"))
        r_idx = max(0, self.rec_mode_combo.currentIndex())
        self.rec_mode_combo.blockSignals(True)
        self.rec_mode_combo.clear()
        for key, code in (("rec_off", "off"), ("rec_event", "event"), ("rec_cont", "continuous")):
            self.rec_mode_combo.addItem(self.t(key), code)
        self.rec_mode_combo.setCurrentIndex(r_idx)
        self.rec_mode_combo.blockSignals(False)
        self.btn_rec_save.setText(self.t("btn_rec_save"))
        self.grp_time.setTitle(self.t("grp_time"))
        self.lbl_clock_title.setText(self.t("lbl_clock"))
        self.clock_val_lbl.setText(self._last_clock_text)
        self.lbl_tz.setText(self.t("lbl_tz"))
        self.lbl_timing.setText(self.t("lbl_timing"))
        self.lbl_manual_dt.setText(self.t("lbl_manual_dt"))
        self.btn_tz_save.setText(self.t("btn_tz_save"))
        self.btn_onvif_sync.setText(self.t("btn_onvif_sync"))
        self.btn_onvif_manual.setText(self.t("btn_onvif_manual"))
        self.auto_sync_chk.setText(self.t("auto_sync_chk"))
        self.grp_wifi.setTitle(self.t("grp_wifi"))
        self.btn_wifi_scan.setText(self.t("btn_wifi_scan"))
        self.wifi_ssid_edit.setPlaceholderText(self.t("wifi_ssid_ph"))
        self.wifi_pass_edit.setPlaceholderText(self.t("wifi_pw_ph"))
        self.btn_wifi_join.setText(self.t("btn_wifi_join"))

        cur_c_idx = max(0, self.preset_combo.currentIndex())
        self.preset_combo.blockSignals(True)
        self.preset_combo.clear()
        for pl_lbl, en_lbl, _payload in CONSOLE_TEMPLATES:
            self.preset_combo.addItem(pl_lbl if self.lang == "pl" else en_lbl)
        self.preset_combo.setCurrentIndex(cur_c_idx)
        self.preset_combo.blockSignals(False)
        self._load_console_preset_idx(cur_c_idx)
        self.console_write_chk.setText(self.t("console_write"))
        self.btn_send_json.setText(self.t("btn_send_json"))
        self.btn_logs.setText(self.t("btn_logs"))
        self.btn_clear_console.setText(self.t("btn_clear"))

        self._refresh_guard_badge()
        self._apply_tooltips()
        self.statusBar().showMessage(self.t("status_ready"))

    def _apply_tooltips(self) -> None:
        self.guard_badge.setToolTip(self.t("tip_guard"))
        self.rtsp_pass_edit.setToolTip(self.t("tip_rtsp"))
        self.btn_rtsp_save.setToolTip(self.t("tip_rtsp"))
        self.stream_combo.setToolTip(self.t("tip_stream"))
        self.btn_audio_listen.setToolTip(self.t("tip_audio"))
        self.btn_privacy.setToolTip(self.t("tip_privacy"))
        self.btn_alarm.setToolTip(self.t("tip_siren"))
        self.btn_ptz_center.setToolTip(self.t("tip_ptz_center"))
        self.grp_alerts.setToolTip(self.t("tip_alerts"))
        self.evt_monitor_chk.setToolTip(self.t("tip_evt_cam"))
        self.evt_local_motion_chk.setToolTip(self.t("tip_evt_pc"))
        self.btn_target_track.setToolTip(self.t("tip_track"))
        self.tamper_watchdog_chk.setToolTip(self.t("tip_tamper"))
        self.tamper_sens_slider.setToolTip(self.t("tip_tamper_sens"))
        self.fps_combo.setToolTip(self.t("tip_fps"))
        self.grp_isp.setToolTip(self.t("tip_isp"))
        self.btn_sd_format.setToolTip(self.t("tip_sd_fmt"))
        self.rec_mode_combo.setToolTip(self.t("tip_rec_mode"))
        self.btn_onvif_sync.setToolTip(self.t("tip_onvif_time"))
        self.btn_onvif_manual.setToolTip(self.t("tip_onvif_time"))
        self.auto_sync_chk.setToolTip(self.t("tip_onvif_time"))
        self.console_write_chk.setToolTip(self.t("tip_write"))

    # --- Profiles ---
    def _populate_profile_combo(self) -> None:
        self.profile_combo.blockSignals(True)
        self.profile_combo.clear()
        for name in self.profiles.keys():
            self.profile_combo.addItem(name)
        self.profile_combo.setCurrentText(self.current_profile_name)
        self.profile_combo.blockSignals(False)

    def _load_profile_into_ui(self, prof: Optional[CameraProfile]) -> None:
        if not prof:
            return
        self.host_edit.setText(prof.host)
        self.user_edit.setText(prof.username)
        self.save_cam_pw_chk.setChecked(prof.save_password)
        self.pass_edit.setText(prof.password or "")
        self.rtsp_user_edit.setText(prof.rtsp_username or "mc200rtsp")
        self.save_rtsp_pw_chk.setChecked(prof.save_rtsp_password)
        self.rtsp_pass_edit.setText(prof.rtsp_password or "")
        self.auto_sync_chk.setChecked(prof.auto_sync_time)

    def on_profile_changed(self, name: str) -> None:
        if name and name in self.profiles and name != self.current_profile_name:
            self.current_profile_name = name
            self._load_profile_into_ui(self.profiles[name])

    def on_add_profile(self) -> None:
        name, ok = QInputDialog.getText(self, self.t("new_profile_title"), self.t("new_profile_prompt"))
        clean = name.strip()
        if ok and clean:
            self.current_profile_name = clean
            prof = self._persist_current_profile()
            self.profiles[clean] = prof
            self._populate_profile_combo()

    def _persist_current_profile(self) -> CameraProfile:
        prof = CameraProfile(
            name=self.current_profile_name,
            host=self.host_edit.text().strip(),
            port=443,
            username=self.user_edit.text().strip(),
            password=self.pass_edit.text() or None,
            save_password=self.save_cam_pw_chk.isChecked(),
            rtsp_username=self.rtsp_user_edit.text().strip() or "mc200rtsp",
            rtsp_password=self.rtsp_pass_edit.text() or None,
            save_rtsp_password=self.save_rtsp_pw_chk.isChecked(),
            language=self.lang,
            theme=self.theme_mode,
            auto_sync_time=self.auto_sync_chk.isChecked(),
        )
        save_profile(prof)
        self.profiles[self.current_profile_name] = prof
        return prof

    def on_export_config(self) -> None:
        self._persist_current_profile()
        path, _ = QFileDialog.getSaveFileName(self, self.t("menu_export_cfg"), "mc200_config.json", "JSON (*.json)")
        if path:
            try:
                export_profiles_file(Path(path))
                self.statusBar().showMessage(self.t("cfg_exported"), 5000)
            except Exception as exc:
                self._show_error(str(exc))

    def on_import_config(self) -> None:
        path, _ = QFileDialog.getOpenFileName(self, self.t("menu_import_cfg"), "", "JSON (*.json)")
        if path:
            try:
                self.profiles = import_profiles_file(Path(path))
                if self.current_profile_name not in self.profiles:
                    self.current_profile_name = next(iter(self.profiles))
                self._populate_profile_combo()
                prof = self.profiles.get(self.current_profile_name)
                self._load_profile_into_ui(prof)
                if prof:
                    self._apply_theme(prof.theme, persist=False)
                    self._set_language(prof.language)
                self.statusBar().showMessage(self.t("cfg_imported").format(n=len(self.profiles)), 5000)
            except Exception as exc:
                self._show_error(str(exc))

    def on_open_ap_wizard(self) -> None:
        ans = QMessageBox.question(self, self.t("wizard_title"), self.t("wizard_body"), QMessageBox.Yes | QMessageBox.No, QMessageBox.Yes)
        if ans != QMessageBox.Yes:
            return
        self.host_edit.setText("192.168.191.1")
        self.user_edit.setText("admin")
        self.statusBar().showMessage("handshake1 offline check...", 4000)

        def _ok(res: Dict[str, Any]) -> None:
            t_rem = res.get("time", "?")
            t_max = res.get("max_time", 10)
            if res.get("matched"):
                self.pass_edit.setText("TPL075526460603")
                QMessageBox.information(self, self.t("wizard_title"), self.t("wizard_match").format(t=t_rem, m=t_max))
            else:
                QMessageBox.warning(self, self.t("wizard_title"), self.t("wizard_nomatch").format(t=t_rem, m=t_max))

        self.bridge.run(self.client.verify_softap_offline("192.168.191.1", "admin"), on_done=_ok, on_err=self._show_error)

    def _update_privacy_btn(self) -> None:
        self.btn_privacy.setText(f"{self.t('privacy_lbl')}: {'ON' if self._mask_enabled else 'OFF'}")

    def _update_alarm_btn(self) -> None:
        self.btn_alarm.setText(f"{self.t('siren_lbl')}: {'ON' if self._alarm_active else 'OFF'}")

    def _update_track_btn(self) -> None:
        state_txt = self.t("on") if self._track_enabled else self.t("off")
        self.btn_target_track.setText(f"{self.t('target_track_lbl')}: {state_txt}")
        self.btn_target_track.setProperty("secondary", not self._track_enabled)
        self.btn_target_track.setProperty("activeToggle", self._track_enabled)
        self.btn_target_track.style().unpolish(self.btn_target_track)
        self.btn_target_track.style().polish(self.btn_target_track)

    def _load_console_preset_idx(self, idx: int) -> None:
        if 0 <= idx < len(CONSOLE_TEMPLATES):
            self.raw_input.setPlainText(json.dumps(CONSOLE_TEMPLATES[idx][2], indent=2))

    def _refresh_guard_badge(self) -> None:
        snap = self.client.status_snapshot()
        g = snap["guard"]
        is_dark = self._effective_dark(self.theme_mode)
        if snap["connected"]:
            self.conn_badge.setText(f"{self.t('connected')} ({snap['host']})")
            self.conn_badge.setStyleSheet(
                "padding:4px 8px; border-radius:6px; background:#0c4a6e; border:1px solid #38bdf8; color:#e0f2fe; font-weight:bold; font-size:12px;"
                if is_dark
                else "padding:4px 8px; border-radius:6px; background:#e0f2fe; border:1px solid #0284c7; color:#0c4a6e; font-weight:bold; font-size:12px;"
            )
        else:
            self.conn_badge.setText(self.t("disconnected"))
            self.conn_badge.setStyleSheet(
                "padding:4px 8px; border-radius:6px; background:#1e293b; border:1px solid #475569; color:#94a3b8; font-weight:bold; font-size:12px;"
                if is_dark
                else "padding:4px 8px; border-radius:6px; background:#e2e8f0; border:1px solid #94a3b8; color:#334155; font-weight:bold; font-size:12px;"
            )

        if g["auth_locked"]:
            self.guard_badge.setText(self.t("guard_locked"))
            self.guard_badge.setStyleSheet(
                "padding:4px 8px; border-radius:6px; background:#7f1d1d; border:1px solid #ef4444; color:#fecaca; font-weight:bold; font-size:12px;"
            )
        else:
            rem = g["remaining_time"] if g["remaining_time"] is not None else "?"
            self.guard_badge.setText(f"Guard: {rem}/{g['max_time']}")
            self.guard_badge.setStyleSheet(
                "padding:4px 8px; border-radius:6px; background:#1e293b; border:1px solid #334155; color:#7dd3fc; font-weight:bold; font-size:12px;"
                if is_dark
                else "padding:4px 8px; border-radius:6px; background:#f8fafc; border:1px solid #cbd5e1; color:#0369a1; font-weight:bold; font-size:12px;"
            )

    def _show_error(self, msg: str) -> None:
        self._refresh_guard_badge()
        self.statusBar().showMessage(msg, 6000)
        QMessageBox.warning(self, self.t("err_title"), msg)

    def _populate_switches(self, summary: Dict[str, Any]) -> None:
        self._last_summary = summary
        while self.sw_layout.count():
            item = self.sw_layout.takeAt(0)
            if item.widget():
                item.widget().deleteLater()
        self._switch_buttons.clear()
        for fid, f in summary.get("features", {}).items():
            if f.get("type") == "Type.Switch":
                val = bool(f.get("value"))
                label = self.t(f"sw_{fid}") if f"sw_{fid}" in TR["pl"] else f.get("name", fid)
                btn = make_button(f"{label}: {self.t('on') if val else self.t('off')}", secondary=not val)
                if val:
                    btn.setProperty("activeToggle", True)
                btn.clicked.connect(lambda _=False, k=fid, v=not val: self.on_toggle_feature(k, v))
                self.sw_layout.addWidget(btn)
                self._switch_buttons[fid] = btn

    # --- Live Event Monitor (Point 11) ---
    def _on_event_monitor_toggled(self, checked: bool) -> None:
        if checked and self.client.is_connected:
            self._event_poll_timer.start()
        else:
            self._event_poll_timer.stop()

    def _poll_last_alarm(self) -> None:
        if not self.client.is_connected or not self.evt_monitor_chk.isChecked():
            return

        def _ok(res: Dict[str, Any]) -> None:
            info = res.get("response", {}).get("getLastAlarmInfo", {}).get("system", {}).get("last_alarm_info", {})
            atype = str(info.get("last_alarm_type", "") or "").strip()
            atime = str(info.get("last_alarm_time", "0") or "0")
            if not atype or atime == "0" or atime == self._last_alarm_ts_seen:
                return
            self._last_alarm_ts_seen = atime
            try:
                ts_str = datetime.fromtimestamp(int(atime)).strftime("%H:%M:%S")
            except Exception:
                ts_str = datetime.now().strftime("%H:%M:%S")
            kind_map = {
                "motion": self.t("evt_motion"),
                "person": self.t("evt_person"),
                "baby_cry": self.t("evt_baby_cry"),
            }
            kind = kind_map.get(atype.lower(), atype.upper())
            msg = self.t("evt_detected").format(kind=kind, ts=ts_str)
            self.evt_badge_lbl.setText(msg)
            self.evt_badge_lbl.setStyleSheet(
                "padding:4px 8px; border-radius:6px; background:#0c4a6e; border:1px solid #38bdf8; color:#e0f2fe; font-weight:bold; font-size:12px;"
            )
            self._event_history.insert(0, msg)
            del self._event_history[50:]
            self.evt_history_edit.setPlainText("\n".join(self._event_history))
            self.statusBar().showMessage(msg, 6000)
            if self.evt_beep_chk.isChecked():
                QApplication.beep()
            if self.evt_snap_chk.isChecked() and self.last_image is not None:
                snap_dir = get_data_dir() / "snapshots"
                snap_dir.mkdir(parents=True, exist_ok=True)
                self.last_image.save(str(snap_dir / f"mc200_{atype}_{datetime.now().strftime('%Y%m%d_%H%M%S')}.png"), "PNG")
            if self.evt_siren_chk.isChecked() and not self._alarm_active:
                self._alarm_active = True
                self._update_alarm_btn()
                self.bridge.run(self.client.set_manual_alarm(True, confirm_write=True), on_err=lambda _: None)

        self.bridge.run(self.client.get_last_alarm(), on_done=_ok, on_err=lambda _: None)

    # --- Actions ---
    def on_mode_changed(self, index: int) -> None:
        is_openfw = (index == 0)
        self.video_stack.setCurrentIndex(1 if is_openfw else 0)
        self.right_stack.setCurrentIndex(1 if is_openfw else 0)
        for w in (self.user_edit, self.pass_edit, self.save_cam_pw_chk):
            w.setVisible(not is_openfw)

    def on_scan_lan(self) -> None:
        self.btn_scan_lan.setEnabled(False)
        self.statusBar().showMessage("Skanowanie sieci LAN (/24)...")
        base_ip = self.host_edit.text().strip()

        def _worker() -> None:
            found = scan_lan_cameras(base_ip=base_ip)
            self._sig_lan_found.emit(found)

        threading.Thread(target=_worker, daemon=True).start()

    def _on_lan_scan_done(self, found: List[DiscoveredCamera]) -> None:
        self.btn_scan_lan.setEnabled(True)
        if not found:
            self.statusBar().showMessage("Nie znaleziono kamery w sieci LAN.", 4000)
            QMessageBox.information(self, "Skanuj LAN", "Nie znaleziono kamery MC200 w lokalnej podsieci /24.")
            return
        if len(found) == 1:
            cam = found[0]
        else:
            labels = [c.label for c in found]
            choice, ok = QInputDialog.getItem(self, "Wybierz kamerę", "Znalezione kamery:", labels, 0, False)
            if not ok:
                return
            cam = found[labels.index(choice)]
        self.host_edit.setText(cam.ip)
        self.mode_combo.setCurrentIndex(0 if cam.mode == "openfw" else 1)
        self.statusBar().showMessage(f"Znaleziono: {cam.label}", 5000)

    def on_connect(self) -> None:
        if self.mode_combo.currentIndex() == 0:
            self.openfw_panel.connect_openfw()
            self.statusBar().showMessage("Połączono z OpenFW (:80)", 4000)
            return
        prof = self._persist_current_profile()
        self.statusBar().showMessage(self.t("status_connecting"))

        def _ok(summary: Dict[str, Any]) -> None:
            self._refresh_guard_badge()
            self._populate_switches(summary)
            self.statusBar().showMessage(self.t("status_connected"), 4000)
            self.on_refresh_all()
            if self.auto_sync_chk.isChecked() and self.rtsp_user_edit.text().strip() and self.rtsp_pass_edit.text():
                self.on_sync_time_onvif(manual_dt=False, silent=True)
            if self.evt_monitor_chk.isChecked():
                self._event_poll_timer.start()

        self.bridge.run(self.client.connect(prof), on_done=_ok, on_err=self._show_error)

    def on_disconnect(self) -> None:
        if self.mode_combo.currentIndex() == 0:
            self.openfw_panel.disconnect_openfw()
            self.statusBar().showMessage("Rozłączono OpenFW", 3000)
            return
        self._event_poll_timer.stop()
        self.on_stop_video()
        self.bridge.run(self.client.disconnect(), on_done=lambda _: self._refresh_guard_badge(), on_err=self._show_error)

    def on_unlock_guard(self) -> None:
        self.client.guard.reset_manual_lock()
        self._refresh_guard_badge()

    def on_refresh_all(self) -> None:
        if not self.client.is_connected:
            return
        self.bridge.run(self.client.get_video_info(), on_done=self._apply_video_ui, on_err=lambda _: None)
        self.bridge.run(self.client.get_osd_and_audio(), on_done=self._apply_extra_ui, on_err=lambda _: None)
        self.bridge.run(self.client.get_alert_and_detection(), on_done=self._apply_alert_ui, on_err=lambda _: None)
        self.on_read_sd(manual=False)

    def _apply_alert_ui(self, res: Dict[str, Any]) -> None:
        responses = res.get("response", {}).get("multipleRequest", {}).get("responses", [])
        for item in responses:
            if item.get("error_code") != 0:
                continue
            m = item.get("method")
            r = item.get("result", {})
            if m == "getAlertConfig":
                info = r.get("msg_alarm", {}).get("chn1_msg_alarm_info", {})
                self.alert_cfg_chk.setChecked(info.get("enabled") == "on")
            elif m == "getAlertPlan":
                plan = r.get("msg_alarm_plan", {}).get("chn1_msg_alarm_plan", {})
                self.alert_plan_chk.setChecked(plan.get("enabled") == "on")
            elif m == "getDetectionConfig":
                det = r.get("motion_detection", {}).get("motion_det", {})
                self.det_motion_chk.setChecked(det.get("enabled") == "on")
                self.det_people_chk.setChecked(det.get("people_enabled") == "on")

    def on_save_alerts(self) -> None:
        ac = self.alert_cfg_chk.isChecked()
        ap = self.alert_plan_chk.isChecked()
        dm = self.det_motion_chk.isChecked()
        dp = self.det_people_chk.isChecked()

        async def _apply() -> None:
            await self.client.set_alert_config(ac, confirm_write=True)
            await self.client.set_alert_plan(ap, confirm_write=True)
            await self.client.set_detection_config(dm, people_enabled=dp, confirm_write=True)

        self.bridge.run(
            _apply(),
            on_done=lambda _: self.statusBar().showMessage(
                f"Alerts OK (alert={int(ac)}, plan={int(ap)}, motion={int(dm)}, people={int(dp)})", 4000
            ),
            on_err=self._show_error,
        )

    def on_save_record_plan(self) -> None:
        mode = str(self.rec_mode_combo.currentData() or "off")
        self.bridge.run(
            self.client.set_record_plan(mode, confirm_write=True),
            on_done=lambda _: (self.statusBar().showMessage(f"SD schedule OK: {mode}", 4000), self.on_read_sd(manual=False)),
            on_err=self._show_error,
        )

    def _apply_video_ui(self, res: Dict[str, Any]) -> None:
        responses = res.get("response", {}).get("multipleRequest", {}).get("responses", [])
        for item in responses:
            if item.get("error_code") != 0:
                continue
            m = item.get("method")
            r = item.get("result", {})
            if m == "getVideoConf":
                main_v = r.get("video", {}).get("main", {})
                fr = int(main_v.get("frame_rate", "65551")) - 65536
                if str(fr) in ("15", "20", "25"):
                    self.fps_combo.setCurrentText(str(fr))
                br = str(main_v.get("bitrate", "1228"))
                if self.bitrate_combo.findText(br) >= 0:
                    self.bitrate_combo.setCurrentText(br)
            elif m == "getDayNightModeConfig":
                common = r.get("image", {}).get("common", {})
                inf = common.get("inf_type", "auto")
                self.dn_combo.setCurrentIndex({"auto": 0, "on": 1, "off": 2}.get(inf, 0))
                for key, slider in (
                    ("luma", self.luma_slider),
                    ("contrast", self.contrast_slider),
                    ("saturation", self.sat_slider),
                    ("sharpness", self.sharp_slider),
                ):
                    if key in common:
                        try:
                            slider.setValue(max(0, min(100, int(common[key]))))
                        except Exception:
                            pass

    def _apply_extra_ui(self, res: Dict[str, Any]) -> None:
        responses = res.get("response", {}).get("multipleRequest", {}).get("responses", [])
        for item in responses:
            if item.get("error_code") != 0:
                continue
            m = item.get("method")
            r = item.get("result", {})
            if m == "getPresetConfig":
                p_data = r.get("preset", {}).get("preset", {})
                self.preset_combo_ptz.clear()
                for pid, pname in zip(p_data.get("id", []), p_data.get("name", [])):
                    self.preset_combo_ptz.addItem(f"{pname}", str(pid))
            elif m == "getLensMaskConfig":
                self._mask_enabled = r.get("lens_mask", {}).get("lens_mask_info", {}).get("enabled", "off") == "on"
                self._update_privacy_btn()
            elif m == "getTargetTrackConfig":
                ti = r.get("target_track", {}).get("target_track_info", {})
                self._track_enabled = ti.get("enabled", "off") == "on"
                bt = str(ti.get("back_time", "30"))
                if self.back_time_combo.findText(bt) >= 0:
                    self.back_time_combo.setCurrentText(bt)
                self._update_track_btn()
            elif m == "getOsd":
                osd = r.get("OSD", {})
                self.osd_date_chk.setChecked(osd.get("date", {}).get("enabled") == "on")
                self.osd_week_chk.setChecked(osd.get("week", {}).get("enabled") == "on")
                self.osd_label_edit.setText(osd.get("label_info_1", {}).get("text", ""))
            elif m == "getAudioConfig":
                ac = r.get("audio_config", {})
                if "microphone" in ac:
                    self.mic_slider.setValue(int(ac["microphone"].get("volume", 80)))
                if "speaker" in ac:
                    self.spk_slider.setValue(int(ac["speaker"].get("volume", 80)))
            elif m == "getTimezone":
                basic = r.get("system", {}).get("basic", {})
                zid = basic.get("zone_id", "")
                mode = basic.get("timing_mode", "manual")
                for i in range(self.tz_combo.count()):
                    data = self.tz_combo.itemData(i)
                    if data and data[0] == zid:
                        self.tz_combo.setCurrentIndex(i)
                        break
                if self.timing_combo.findText(mode) >= 0:
                    self.timing_combo.setCurrentText(mode)
            elif m == "getClockStatus":
                cs = r.get("system", {}).get("clock_status", {})
                self._last_clock_text = str(cs.get("local_time", "—"))
                self.clock_val_lbl.setText(self._last_clock_text)

    def on_toggle_feature(self, fid: str, new_val: bool) -> None:
        self.bridge.run(self.client.set_feature(fid, new_val, confirm_write=True), on_done=self._populate_switches, on_err=self._show_error)

    def on_toggle_target_track(self) -> None:
        target = not self._track_enabled
        back_t = int(self.back_time_combo.currentText() or "30")
        self.bridge.run(
            self.client.set_target_track(target, track_mode="pantilt", back_time=back_t, confirm_write=True),
            on_done=lambda _: (setattr(self, "_track_enabled", target), self._update_track_btn()),
            on_err=self._show_error,
        )

    def on_ptz(self, action_id: str) -> None:
        self.bridge.run(self.client.ptz_action(action_id, confirm_write=True), on_err=self._show_error)

    def on_ptz_center(self) -> None:
        self.bridge.run(
            self.client.center_ptz(confirm_write=True),
            on_done=lambda _: self.statusBar().showMessage("PTZ: center / manualCalibrate OK", 4000),
            on_err=self._show_error,
        )

    def on_ptz_horizontal(self, direction: str) -> None:
        inverted = self.invert_pan_chk.isChecked()
        action = ("pan_right" if inverted else "pan_left") if direction == "left" else ("pan_left" if inverted else "pan_right")
        self.on_ptz(action)

    def on_toggle_privacy(self) -> None:
        target = not self._mask_enabled
        self.bridge.run(
            self.client.set_lens_mask(target, confirm_write=True),
            on_done=lambda _: (setattr(self, "_mask_enabled", target), self._update_privacy_btn()),
            on_err=self._show_error,
        )

    def on_toggle_alarm(self) -> None:
        target = not self._alarm_active
        self.bridge.run(
            self.client.set_manual_alarm(target, confirm_write=True),
            on_done=lambda _: (setattr(self, "_alarm_active", target), self._update_alarm_btn()),
            on_err=self._show_error,
        )

    def on_apply_video_settings(self) -> None:
        fps = int(self.fps_combo.currentText())
        br = int(self.bitrate_combo.currentText())
        dn = ["auto", "on", "off"][self.dn_combo.currentIndex()]

        async def _apply() -> None:
            await self.client.set_video_fps(fps, confirm_write=True)
            await self.client.set_video_bitrate(br, confirm_write=True)
            await self.client.set_day_night_mode(dn, confirm_write=True)

        self.bridge.run(_apply(), on_done=lambda _: self.statusBar().showMessage(f"OK: {fps} FPS, {br} kbps, {dn}", 4000), on_err=self._show_error)

    def on_set_rotation(self, flip: bool) -> None:
        self.bridge.run(self.client.set_rotation(flip, confirm_write=True), on_done=lambda _: self.statusBar().showMessage(f"180°: {'ON' if flip else 'OFF'}", 4000), on_err=self._show_error)

    def on_save_isp(self) -> None:
        luma = self.luma_slider.value()
        con = self.contrast_slider.value()
        sat = self.sat_slider.value()
        shp = self.sharp_slider.value()
        self.bridge.run(
            self.client.set_image_params(luma, con, sat, shp, confirm_write=True),
            on_done=lambda _: self.statusBar().showMessage(f"ISP OK (L={luma}, C={con}, S={sat}, Sh={shp})", 4000),
            on_err=self._show_error,
        )

    def on_reset_isp(self) -> None:
        for s in (self.luma_slider, self.contrast_slider, self.sat_slider, self.sharp_slider):
            s.setValue(50)
        if self.client.is_connected:
            self.on_save_isp()

    def on_set_osd(self) -> None:
        pos = str(self.osd_pos_combo.currentData() or "top_left")
        self.bridge.run(
            self.client.set_osd_config(
                self.osd_date_chk.isChecked(),
                self.osd_week_chk.isChecked(),
                self.osd_label_edit.text(),
                position=pos,
                confirm_write=True,
            ),
            on_done=lambda _: self.statusBar().showMessage(f"OSD OK ({pos})", 4000),
            on_err=self._show_error,
        )

    def on_set_audio(self) -> None:
        self.bridge.run(
            self.client.set_audio_volumes(self.mic_slider.value(), self.spk_slider.value(), confirm_write=True),
            on_done=lambda _: self.statusBar().showMessage(f"Audio OK (Mic {self.mic_slider.value()}%, Spk {self.spk_slider.value()}%)", 4000),
            on_err=self._show_error,
        )

    def on_read_sd(self, manual: bool = False) -> None:
        def _ok(res: Dict[str, Any]) -> None:
            ts = datetime.now().strftime("%H:%M:%S")
            responses = res.get("response", {}).get("multipleRequest", {}).get("responses", [])
            lines = []
            for item in responses:
                if item.get("method") == "getSdCardStatus":
                    hd_list = item.get("result", {}).get("harddisk_manage", {}).get("hd_info", [])
                    if item.get("error_code") == 0 and hd_list:
                        info = next(iter(hd_list[0].values()), {})
                        lines.append(
                            self.t("sd_status_fmt").format(
                                ts=ts,
                                status=info.get("status", "?"),
                                rw=info.get("rw_attr", "?"),
                                pct=info.get("percent", "?"),
                                free=info.get("free_space", "?"),
                                vtotal=info.get("video_total_space", "?"),
                            )
                        )
                    else:
                        lines.append(f"{self.t('sd_missing')} ({ts})")
                elif item.get("method") == "getRecordPlan" and item.get("error_code") == 0:
                    ch = item.get("result", {}).get("record_plan", {}).get("chn1_channel", {})
                    en = ch.get("enabled", "off")
                    mon = str(ch.get("monday", ""))
                    code = "off" if en != "on" else ("continuous" if ":1" in mon else "event")
                    idx = self.rec_mode_combo.findData(code)
                    if idx >= 0:
                        self.rec_mode_combo.setCurrentIndex(idx)
                    lines.append(self.t("rec_plan_on") if en == "on" else self.t("rec_plan_off"))
            self.sd_status_label.setText("\n".join(lines) or f"{self.t('sd_missing')} ({ts})")
            if manual:
                self.statusBar().showMessage(self.t("sd_checked_msg").format(ts=ts), 4000)

        def _err(msg: str) -> None:
            self.sd_status_label.setText(f"{self.t('sd_missing')} [{msg}]")
            if manual:
                self._show_error(msg)

        self.bridge.run(self.client.get_sd_and_record(), on_done=_ok, on_err=_err)

    def on_format_sd(self) -> None:
        ans = QMessageBox.question(self, self.t("sd_format_title"), self.t("sd_format_confirm"), QMessageBox.Yes | QMessageBox.No, QMessageBox.No)
        if ans == QMessageBox.Yes:
            self.bridge.run(
                self.client.format_sd_card(confirm_write=True),
                on_done=lambda _: QMessageBox.information(self, self.t("sd_format_title"), self.t("sd_format_ok")),
                on_err=self._show_error,
            )

    def on_save_timezone(self) -> None:
        data = self.tz_combo.currentData()
        if not data:
            return
        zone_id, utc_off = data
        mode = self.timing_combo.currentText()
        self.bridge.run(
            self.client.set_timezone(zone_id, utc_off, timing_mode=mode, confirm_write=True),
            on_done=lambda _: self.statusBar().showMessage(f"TZ OK: {zone_id} ({utc_off}, {mode})", 4000),
            on_err=self._show_error,
        )

    def on_sync_time_onvif(self, manual_dt: bool = False, silent: bool = False) -> None:
        user = self.rtsp_user_edit.text().strip()
        pw = self.rtsp_pass_edit.text()
        if not user or not pw:
            if not silent:
                self._show_error(self.t("onvif_need_rtsp"))
            return
        target_utc: Optional[datetime] = None
        if manual_dt:
            qdt = self.manual_dt_edit.dateTime().toUTC()
            target_utc = datetime(
                qdt.date().year(), qdt.date().month(), qdt.date().day(),
                qdt.time().hour(), qdt.time().minute(), qdt.time().second(),
                tzinfo=timezone.utc,
            )

        def _ok(res: Dict[str, Any]) -> None:
            if res.get("ok"):
                if not silent:
                    QMessageBox.information(self, self.t("grp_time"), self.t("onvif_ok"))
                else:
                    self.statusBar().showMessage(self.t("onvif_ok"), 5000)
                self.on_refresh_all()
            elif not silent:
                self._show_error(f"ONVIF error (HTTP {res.get('status')}): {res.get('body', '')[:200]}")

        self.bridge.run(
            self.client.sync_time_onvif(user, pw, confirm_write=True, target_utc=target_utc),
            on_done=_ok,
            on_err=(lambda _: None) if silent else self._show_error,
        )

    def on_save_rtsp_account(self) -> None:
        self._persist_current_profile()
        self.bridge.run(
            self.client.set_third_account(self.rtsp_user_edit.text().strip(), self.rtsp_pass_edit.text(), confirm_write=True),
            on_done=lambda _: QMessageBox.information(self, self.t("rtsp_saved_title"), self.t("rtsp_saved_msg")),
            on_err=self._show_error,
        )

    def on_save_preset(self) -> None:
        self.bridge.run(self.client.save_ptz_preset(self.preset_name_edit.text().strip(), confirm_write=True), on_done=lambda _: self.on_refresh_all(), on_err=self._show_error)

    def on_goto_preset(self) -> None:
        pid = self.preset_combo_ptz.currentData()
        if pid:
            self.bridge.run(self.client.goto_ptz_preset(str(pid), confirm_write=True), on_err=self._show_error)

    def on_delete_preset(self) -> None:
        pid = self.preset_combo_ptz.currentData()
        if pid:
            self.bridge.run(self.client.delete_ptz_preset(str(pid), confirm_write=True), on_done=lambda _: self.on_refresh_all(), on_err=self._show_error)

    def on_wifi_scan(self) -> None:
        def _ok(nets: Any) -> None:
            self.wifi_table.setRowCount(0)
            for n in nets:
                row = self.wifi_table.rowCount()
                self.wifi_table.insertRow(row)
                self.wifi_table.setItem(row, 0, QTableWidgetItem(str(n.get("ssid", ""))))
                self.wifi_table.setItem(row, 1, QTableWidgetItem(str(n.get("rssi", ""))))
                self.wifi_table.setItem(row, 2, QTableWidgetItem(str(n.get("auth", 4))))
                self.wifi_table.setItem(row, 3, QTableWidgetItem(str(n.get("encryption", 3))))

        self.bridge.run(self.client.wifi_scan(), on_done=_ok, on_err=self._show_error)

    def on_wifi_row_clicked(self, row: int, _col: int) -> None:
        item = self.wifi_table.item(row, 0)
        if item:
            self.wifi_ssid_edit.setText(item.text())

    def on_wifi_join(self) -> None:
        ssid = self.wifi_ssid_edit.text().strip()
        if QMessageBox.question(self, self.t("wifi_change_title"), self.t("wifi_change_confirm").format(ssid=ssid)) == QMessageBox.Yes:
            self.bridge.run(
                self.client.wifi_join(ssid=ssid, password=self.wifi_pass_edit.text(), confirm_write=True),
                on_done=lambda res: QMessageBox.information(self, "Wi-Fi", json.dumps(res)),
                on_err=self._show_error,
            )

    def on_send_raw(self) -> None:
        try:
            payload = json.loads(self.raw_input.toPlainText())
        except Exception as exc:
            self._show_error(f"Invalid JSON: {exc}")
            return
        self.bridge.run(
            self.client.raw_query(payload, confirm_write=self.console_write_chk.isChecked()),
            on_done=lambda res: self.raw_output.setPlainText(json.dumps(res, indent=2, ensure_ascii=False)),
            on_err=self._show_error,
        )

    def _refresh_logs(self) -> None:
        self.raw_output.setPlainText(json.dumps(self.client.logger.recent(30), indent=2, ensure_ascii=False))

    def on_reboot_camera(self) -> None:
        if QMessageBox.question(self, self.t("reboot_title"), self.t("reboot_confirm")) == QMessageBox.Yes:
            self.bridge.run(self.client.reboot_camera(confirm_write=True), on_err=self._show_error)

    # --- Video & Audio ---
    def _build_rtsp_url(self) -> Optional[str]:
        host = self.host_edit.text().strip()
        if not host:
            self._show_error(self.t("err_no_host"))
            return None
        user = self.rtsp_user_edit.text().strip()
        pw = self.rtsp_pass_edit.text()
        auth = f"{quote(user, safe='')}:{quote(pw, safe='')}@" if user and pw else ""
        stream = self.stream_combo.currentData() or "stream2"
        return f"rtsp://{auth}{host}:554/{stream}"

    def on_start_video(self) -> None:
        rtsp_url = self._build_rtsp_url()
        if not rtsp_url:
            return
        ffmpeg_bin = find_binary("ffmpeg")
        if not ffmpeg_bin:
            self._show_error(self.t("err_no_ffmpeg"))
            return
        self._persist_current_profile()
        self.on_stop_video()
        self._tamper_bad_since = None
        self._tamper_good_since = None
        self.video_label.setText(self.t("video_connecting"))
        self.video_worker = VideoWorker(rtsp_url, ffmpeg_bin)
        self.video_worker.frame_ready.connect(self._on_video_frame_ready)
        self.video_worker.stream_error.connect(self._on_stream_error)
        self.video_worker.start()

    def _on_stream_error(self, err: str) -> None:
        if "401" in err:
            self.video_label.setText(f"{self.t('rtsp_401_hint')}\n\n({err})")
        else:
            self.video_label.setText(f"RTSP error:\n{err}")

    def on_stop_video(self) -> None:
        self._stop_audio_listen()
        if self.video_worker is not None:
            self.video_worker.stop()
            self.video_worker.wait(2000)
            self.video_worker = None
            self.video_label.setPixmap(QPixmap())
            self.video_label.setText(self.t("video_stopped"))

    def on_toggle_audio_listen(self) -> None:
        if self.audio_proc is not None:
            self._stop_audio_listen()
            return
        rtsp_url = self._build_rtsp_url()
        if not rtsp_url:
            return
        ffplay_bin = find_binary("ffplay")
        if not ffplay_bin:
            self._show_error(self.t("err_no_ffplay"))
            return
        creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        try:
            self.audio_proc = subprocess.Popen(
                [ffplay_bin, "-nodisp", "-loglevel", "error", "-rtsp_transport", "tcp", "-vn", rtsp_url],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                creationflags=creationflags,
            )
            self.btn_audio_listen.setText(self.t("btn_audio_on"))
        except Exception as exc:
            self._show_error(str(exc))

    def _stop_audio_listen(self) -> None:
        if self.audio_proc is not None:
            try:
                if self.audio_proc.poll() is None:
                    self.audio_proc.kill()
                    self.audio_proc.wait(timeout=1)
            except Exception:
                pass
            self.audio_proc = None
        self.btn_audio_listen.setText(self.t("btn_audio_off"))

    def _render_scaled_frame(self, smooth: bool = False) -> None:
        if self.last_image is not None and not self.video_label.size().isEmpty():
            mode = Qt.SmoothTransformation if smooth else Qt.FastTransformation
            pix = QPixmap.fromImage(self.last_image).scaled(
                self.video_label.size(), Qt.KeepAspectRatio, mode
            )
            self.video_label.setPixmap(pix)

    def _on_video_frame_ready(self) -> None:
        if self.video_worker is None:
            return
        img = self.video_worker.take_latest_frame()
        if img is not None:
            self._on_video_frame(img)

    def _on_video_frame(self, img: QImage) -> None:
        self.last_image = img
        self._render_scaled_frame(smooth=False)
        self._check_tamper_watchdog(img)

    def resizeEvent(self, event: Any) -> None:
        super().resizeEvent(event)
        self._render_scaled_frame(smooth=(self.video_worker is None))

    def _emit_local_event(self, kind_label: str, tag: str) -> None:
        ts_str = datetime.now().strftime("%H:%M:%S")
        msg = self.t("evt_detected").format(kind=kind_label, ts=ts_str)
        self.evt_badge_lbl.setText(msg)
        self.evt_badge_lbl.setStyleSheet(
            "padding:4px 8px; border-radius:6px; background:#0c4a6e; border:1px solid #38bdf8; color:#e0f2fe; font-weight:bold; font-size:12px;"
        )
        self._event_history.insert(0, msg)
        del self._event_history[50:]
        self.evt_history_edit.setPlainText("\n".join(self._event_history))
        self.statusBar().showMessage(msg, 6000)
        if self.evt_beep_chk.isChecked():
            QApplication.beep()
        if self.evt_snap_chk.isChecked() and self.last_image is not None:
            snap_dir = get_data_dir() / "snapshots"
            snap_dir.mkdir(parents=True, exist_ok=True)
            self.last_image.save(str(snap_dir / f"mc200_{tag}_{datetime.now().strftime('%Y%m%d_%H%M%S')}.png"), "PNG")
        if self.evt_siren_chk.isChecked() and self.client.is_connected and not self._alarm_active:
            self._alarm_active = True
            self._update_alarm_btn()
            self.bridge.run(self.client.set_manual_alarm(True, confirm_write=True), on_err=lambda _: None)

    def _check_tamper_watchdog(self, img: QImage) -> None:
        now = time.monotonic()
        if now - self._tamper_last_check < 0.5:
            return
        self._tamper_last_check = now

        # Local PC motion detection (independent of camera cloud)
        if self.evt_local_motion_chk.isChecked():
            cur_gray = image_to_tiny_gray(img)
            diff, moved = compute_frame_motion(self._prev_motion_gray, cur_gray, sensitivity=self.motion_sens_slider.value())
            self._prev_motion_gray = cur_gray
            if moved and (now - self._last_pc_motion_ts) >= 5.0:
                self._last_pc_motion_ts = now
                self._emit_local_event(f"{self.t('evt_motion_pc')} Δ={diff:.1f}", "motion_pc")
        else:
            self._prev_motion_gray = b""

        sens = self.tamper_sens_slider.value()
        mean, std, edge, obstructed = analyze_frame_obstruction(img, sensitivity=sens)
        if not self.tamper_watchdog_chk.isChecked():
            self.tamper_diag_lbl.setText(f"L={mean:.0f}  σ={std:.1f}  E={edge:.1f}  ({'OBST' if obstructed else 'OK'})")
            self._tamper_bad_since = None
            self._tamper_good_since = None
            return

        elapsed = (now - self._tamper_bad_since) if self._tamper_bad_since else 0.0
        state = f"OBST {min(elapsed, 5.0):.1f}/5s" if obstructed else "OK"
        self.tamper_diag_lbl.setText(f"L={mean:.0f}  σ={std:.1f}  E={edge:.1f}  [{state}]")

        if not self.client.is_connected:
            return
        if obstructed:
            self._tamper_good_since = None
            if self._tamper_bad_since is None:
                self._tamper_bad_since = now
            elif not self._tamper_triggered and (now - self._tamper_bad_since) >= 5.0:
                self._tamper_triggered = True
                self._alarm_active = True
                self._update_alarm_btn()
                self.bridge.run(self.client.set_manual_alarm(True, confirm_write=True), on_err=self._show_error)
                self.statusBar().showMessage(self.t("tamper_alert_on"), 10000)
                QApplication.beep()
        else:
            self._tamper_bad_since = None
            if self._tamper_triggered:
                if self._tamper_good_since is None:
                    self._tamper_good_since = now
                elif (now - self._tamper_good_since) >= 2.0:
                    self._tamper_triggered = False
                    self._alarm_active = False
                    self._update_alarm_btn()
                    self.bridge.run(self.client.set_manual_alarm(False, confirm_write=True), on_err=self._show_error)
                    self.statusBar().showMessage(self.t("tamper_alert_off"), 8000)

    def on_snapshot(self) -> None:
        if self.last_image is None:
            self._show_error(self.t("err_no_snap"))
            return
        default_name = f"mc200_{datetime.now().strftime('%Y%m%d_%H%M%S')}.png"
        path, _ = QFileDialog.getSaveFileName(self, self.t("menu_snap"), default_name, "PNG (*.png)")
        if path:
            self.last_image.save(path, "PNG")

    def closeEvent(self, event: Any) -> None:
        self._event_poll_timer.stop()
        self._persist_current_profile()
        self.on_stop_video()
        if hasattr(self, "openfw_panel"):
            self.openfw_panel.disconnect_openfw()
        self.bridge.shutdown()
        super().closeEvent(event)


def main() -> None:
    app = QApplication(sys.argv)
    base_dir = Path(getattr(sys, "_MEIPASS", Path(__file__).resolve().parent))
    icon_path = base_dir / "app.ico"
    if icon_path.is_file():
        app.setWindowIcon(QIcon(str(icon_path)))
    win = MainWindow()
    win.show()
    sys.exit(app.exec())


if __name__ == "__main__":
    main()
