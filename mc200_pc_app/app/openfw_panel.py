"""PySide6 OpenFW Control, Large Left MJPEG Video, RTSP PCMA Audio, Zones, PTZ, and SD/R2."""

from __future__ import annotations

import threading
from datetime import datetime
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional

from PySide6.QtCore import QPoint, QRect, Qt, QTimer, Signal
from PySide6.QtGui import QColor, QImage, QMouseEvent, QPainter, QPen, QPixmap, QWheelEvent
from PySide6.QtWidgets import (
    QApplication,
    QCheckBox,
    QComboBox,
    QDialog,
    QFileDialog,
    QFormLayout,
    QFrame,
    QGridLayout,
    QGroupBox,
    QHBoxLayout,
    QHeaderView,
    QLabel,
    QLineEdit,
    QMessageBox,
    QPushButton,
    QScrollArea,
    QSizePolicy,
    QSlider,
    QSpinBox,
    QTableWidget,
    QTableWidgetItem,
    QTabWidget,
    QVBoxLayout,
    QWidget,
)

from .openfw_audio import RtspPcmaAudioClient
from .openfw_client import OpenFWClient, parse_zone_tuple, project_zone_rect


ZONE_COLORS = [
    QColor(56, 189, 248),   # Sky
    QColor(245, 158, 11),   # Amber
    QColor(16, 185, 129),   # Emerald
]


class OpenFWVideoWidget(QWidget):
    """Large live MJPEG canvas with 1x-9x digital zoom, pan, and world-anchored zone drawing."""

    zone_drawn = Signal(int, int, int, int)
    zoom_changed = Signal(float)

    def __init__(self, parent: Optional[QWidget] = None) -> None:
        super().__init__(parent)
        self.setMinimumSize(320, 200)
        self.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Ignored)
        self.setMouseTracking(True)
        self._image: Optional[QImage] = None
        self._pixmap: Optional[QPixmap] = None
        self._privacy = False
        self._status_text = "Tryb OpenFW (:80) — kliknij Połącz, aby uruchomić podgląd"

        self.zoom = 1.0
        self.pan_x = 0.0
        self.pan_y = 0.0
        self._dragging_pan = False
        self._pan_start = QPoint()

        self.show_zones = True
        self.zone_count = 1
        self.active_zone = 0
        self.cur_pan = 178.0
        self.cur_tilt = 15.0
        self.zones: List[List[float]] = [
            [0.0, 0.0, 100.0, 100.0, 178.0, 14.0],
            [10.0, 10.0, 50.0, 50.0, 178.0, 14.0],
            [50.0, 50.0, 90.0, 90.0, 178.0, 14.0],
        ]
        self._drawing_zone = False
        self._draw_p0 = (0, 0)

    def current_image(self) -> Optional[QImage]:
        return self._image

    def set_frame(self, jpeg_bytes: bytes) -> None:
        img = QImage.fromData(jpeg_bytes, "JPG")
        if not img.isNull():
            self._image = img
            self._pixmap = QPixmap.fromImage(img)
            self._privacy = False
            self.update()

    def set_privacy(self, enabled: bool) -> None:
        self._privacy = enabled
        if enabled:
            self._pixmap = None
            self._status_text = "Tryb Prywatny (ON) — brak obrazu"
        self.update()

    def set_status_text(self, text: str) -> None:
        self._status_text = text
        self.update()

    def set_zoom(self, value: float) -> None:
        self.zoom = max(1.0, min(9.0, float(value)))
        if self.zoom <= 1.01:
            self.zoom = 1.0
            self.pan_x = 0.0
            self.pan_y = 0.0
        self.setCursor(Qt.CrossCursor if (self.zoom <= 1.0 and self.show_zones) else Qt.OpenHandCursor)
        self.zoom_changed.emit(self.zoom)
        self.update()

    def _video_rect(self) -> QRect:
        w, h = self.width(), self.height()
        target_w = w
        target_h = int(w * 9 / 16)
        if target_h > h:
            target_h = h
            target_w = int(h * 16 / 9)
        return QRect((w - target_w) // 2, (h - target_h) // 2, max(1, target_w), max(1, target_h))

    def _pt_to_pct(self, pos: QPoint) -> tuple[int, int]:
        vr = self._video_rect()
        px = max(0, min(100, round(((pos.x() - vr.left()) / vr.width()) * 100)))
        py = max(0, min(100, round(((pos.y() - vr.top()) / vr.height()) * 100)))
        return px, py

    def wheelEvent(self, event: QWheelEvent) -> None:
        delta = 0.5 if event.angleDelta().y() > 0 else -0.5
        self.set_zoom(self.zoom + delta)

    def mousePressEvent(self, event: QMouseEvent) -> None:
        if event.button() != Qt.LeftButton:
            return
        pos = event.position().toPoint()
        if self.zoom <= 1.0 and self.show_zones:
            self._drawing_zone = True
            self._draw_p0 = self._pt_to_pct(pos)
            return
        if self.zoom > 1.0:
            self._dragging_pan = True
            self._pan_start = pos
            self.setCursor(Qt.ClosedHandCursor)

    def mouseMoveEvent(self, event: QMouseEvent) -> None:
        pos = event.position().toPoint()
        if self._drawing_zone:
            x0, y0 = self._draw_p0
            x1, y1 = self._pt_to_pct(pos)
            zx1 = min(x0, x1)
            zy1 = min(y0, y1)
            zx2 = max(zx1 + 5, min(100, max(x0, x1)))
            zy2 = max(zy1 + 5, min(100, max(y0, y1)))
            zi = self.active_zone
            self.zones[zi] = [float(zx1), float(zy1), float(zx2), float(zy2), self.cur_pan, self.cur_tilt]
            self.zone_drawn.emit(zx1, zy1, zx2, zy2)
            self.update()
            return
        if self._dragging_pan and self.zoom > 1.0:
            dx = pos.x() - self._pan_start.x()
            dy = pos.y() - self._pan_start.y()
            self._pan_start = pos
            max_ox = self.width() * (self.zoom - 1.0) * 0.5
            max_oy = self.height() * (self.zoom - 1.0) * 0.5
            self.pan_x = max(-max_ox, min(max_ox, self.pan_x + dx))
            self.pan_y = max(-max_oy, min(max_oy, self.pan_y + dy))
            self.update()

    def mouseReleaseEvent(self, event: QMouseEvent) -> None:
        if event.button() == Qt.LeftButton:
            self._drawing_zone = False
            self._dragging_pan = False
            self.setCursor(Qt.CrossCursor if (self.zoom <= 1.0 and self.show_zones) else Qt.OpenHandCursor)

    def paintEvent(self, event: Any) -> None:
        painter = QPainter(self)
        painter.fillRect(self.rect(), QColor(2, 6, 23))
        vr = self._video_rect()

        if self._pixmap is not None and not self._privacy:
            painter.save()
            painter.setClipRect(vr)
            if self.zoom > 1.0:
                cx, cy = vr.center().x() + self.pan_x, vr.center().y() + self.pan_y
                zw = vr.width() * self.zoom
                zh = vr.height() * self.zoom
                target = QRect(int(cx - zw / 2), int(cy - zh / 2), int(zw), int(zh))
                painter.drawPixmap(target, self._pixmap)
            else:
                painter.drawPixmap(vr, self._pixmap)
            painter.restore()
        else:
            painter.setPen(QColor(148, 163, 184))
            painter.drawText(vr, Qt.AlignCenter, self._status_text)

        if self.show_zones and not self._privacy and self.zoom <= 1.0:
            for i in range(min(3, max(1, self.zone_count))):
                rect_pct = project_zone_rect(self.zones[i], self.cur_pan, self.cur_tilt)
                if rect_pct is None:
                    continue
                x1, y1, x2, y2 = rect_pct
                rx = vr.left() + int((x1 / 100.0) * vr.width())
                ry = vr.top() + int((y1 / 100.0) * vr.height())
                rw = max(4, int(((x2 - x1) / 100.0) * vr.width()))
                rh = max(4, int(((y2 - y1) / 100.0) * vr.height()))
                col = ZONE_COLORS[i]
                pen = QPen(col, 2, Qt.SolidLine if i == self.active_zone else Qt.DashLine)
                painter.setPen(pen)
                painter.fillRect(rx, ry, rw, rh, QColor(col.red(), col.green(), col.blue(), 36))
                painter.drawRect(rx, ry, rw, rh)
                painter.drawText(rx + 6, ry + 16, str(i + 1))


class OpenFWVideoPane(QWidget):
    """Left-pane container for OpenFW: large video, zoom, RTSP audio mute/vol, snapshot, telemetry."""

    def __init__(self, video: OpenFWVideoWidget, parent: Optional[QWidget] = None) -> None:
        super().__init__(parent)
        self.video = video
        lay = QVBoxLayout(self)
        lay.setContentsMargins(0, 0, 4, 0)
        lay.setSpacing(6)
        lay.addWidget(self.video, stretch=1)

        # Zoom + Snapshot + Audio row
        bar1 = QHBoxLayout()
        self.lbl_zoom = QLabel("Zoom: 1.0x")
        self.slider_zoom = QSlider(Qt.Horizontal)
        self.slider_zoom.setRange(10, 90)
        self.slider_zoom.setValue(10)
        self.btn_zreset = QPushButton("Reset 1x")
        self.btn_zreset.setProperty("secondary", True)
        self.btn_snap = QPushButton("Snapshot PNG")
        self.btn_snap.setProperty("secondary", True)
        self.btn_mute = QPushButton("Dźwięk: ON")
        self.btn_mute.setProperty("activeToggle", True)
        self.slider_pc_vol = QSlider(Qt.Horizontal)
        self.slider_pc_vol.setRange(0, 100)
        self.slider_pc_vol.setValue(85)
        self.slider_pc_vol.setMaximumWidth(90)

        bar1.addWidget(self.lbl_zoom)
        bar1.addWidget(self.slider_zoom, stretch=1)
        bar1.addWidget(self.btn_zreset)
        bar1.addWidget(self.btn_snap)
        bar1.addWidget(self.btn_mute)
        bar1.addWidget(self.slider_pc_vol)
        lay.addLayout(bar1)

        # Telemetry + Audio/Motion status row
        bar2 = QHBoxLayout()
        self.lbl_telem = QLabel("PAN 178° / TILT 15° | RAM: - | SD: - | R2: OFF")
        self.lbl_telem.setStyleSheet("color:#94a3b8; font-family:Consolas,monospace; font-size:12px;")
        self.lbl_msg = QLabel("")
        self.lbl_msg.setStyleSheet("color:#38bdf8; font-size:12px;")
        bar2.addWidget(self.lbl_telem, stretch=1)
        bar2.addWidget(self.lbl_msg)
        lay.addLayout(bar2)


class OpenFWPanel(QWidget):
    """Right-hand OpenFW :80 tabs synchronized with the large OpenFWVideoPane on the left."""

    _sig_frame = Signal(bytes)
    _sig_stream_err = Signal(str)
    _sig_status = Signal(object)
    _sig_config = Signal(object)
    _sig_recs = Signal(object)
    _sig_msg = Signal(str)

    def __init__(self, get_host_fn: Callable[[], str], parent: Optional[QWidget] = None) -> None:
        super().__init__(parent)
        self._get_host = get_host_fn
        self.client = OpenFWClient()
        self._audio: Optional[RtspPcmaAudioClient] = None
        self._audio_muted = False
        self._stream_stop = threading.Event()
        self._connected = False
        self._siren_on = False
        self._privacy_on = False
        self._last_motion = 0

        self.video = OpenFWVideoWidget()
        self.video_pane = OpenFWVideoPane(self.video)
        self.video.zone_drawn.connect(self._on_zone_drawn)
        self.video.zoom_changed.connect(self._on_zoom_changed)
        self.video_pane.slider_zoom.valueChanged.connect(lambda v: self.video.set_zoom(v / 10.0))
        self.video_pane.btn_zreset.clicked.connect(lambda: self.video.set_zoom(1.0))
        self.video_pane.btn_snap.clicked.connect(self.save_snapshot_png)
        self.video_pane.btn_mute.clicked.connect(self._toggle_audio_mute)
        self.video_pane.slider_pc_vol.valueChanged.connect(self._on_pc_vol_changed)

        self._sig_frame.connect(self._on_frame)
        self._sig_stream_err.connect(self._on_stream_err)
        self._sig_status.connect(self._on_status)
        self._sig_config.connect(self._on_config)
        self._sig_recs.connect(self._on_recs)
        self._sig_msg.connect(lambda m: self.video_pane.lbl_msg.setText(m))

        self._poll_timer = QTimer(self)
        self._poll_timer.setInterval(1000)
        self._poll_timer.timeout.connect(self._poll_status)

        self._build_ui()

    def _run_bg(self, fn: Callable[[], None]) -> None:
        threading.Thread(target=fn, daemon=True).start()

    def _sync_host(self) -> bool:
        host = self._get_host().strip()
        if not host:
            QMessageBox.warning(self, "OpenFW", "Wpisz adres IP kamery w górnym pasku.")
            return False
        self.client.host = host
        return True

    def _build_ui(self) -> None:
        root = QVBoxLayout(self)
        root.setContentsMargins(0, 0, 0, 0)
        sub = QTabWidget()
        sub.addTab(self._build_ptz_cam_tab(), "PTZ / Obraz / Audio")
        sub.addTab(self._build_ivs_tab(), "Strefy i Detekcja IVS")
        sub.addTab(self._build_sd_r2_tab(), "Nagrania SD i R2")
        root.addWidget(sub)

    def _build_ptz_cam_tab(self) -> QWidget:
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        w = QWidget()
        lay = QVBoxLayout(w)

        grp_ptz = QGroupBox("PTZ, Prywatność i Syrena")
        ptz_row = QHBoxLayout(grp_ptz)
        dpad = QGridLayout()
        b_up = QPushButton("▲")
        b_dn = QPushButton("▼")
        b_lt = QPushButton("◀")
        b_rt = QPushButton("▶")
        b_ct = QPushButton("Center")
        for b in (b_up, b_dn, b_lt, b_rt, b_ct):
            b.setProperty("secondary", True)
        b_up.clicked.connect(lambda: self._send_ptz(motor=1, direction=1))
        b_dn.clicked.connect(lambda: self._send_ptz(motor=1, direction=-1))
        b_lt.clicked.connect(lambda: self._send_ptz(motor=0, direction=1))
        b_rt.clicked.connect(lambda: self._send_ptz(motor=0, direction=-1))
        b_ct.clicked.connect(lambda: self._send_ptz(center=True))
        dpad.addWidget(b_up, 0, 1)
        dpad.addWidget(b_lt, 1, 0)
        dpad.addWidget(b_ct, 1, 1)
        dpad.addWidget(b_rt, 1, 2)
        dpad.addWidget(b_dn, 2, 1)
        ptz_row.addLayout(dpad)

        act_col = QVBoxLayout()
        self.btn_privacy = QPushButton("Prywatność: OFF")
        self.btn_privacy.setProperty("secondary", True)
        self.btn_privacy.clicked.connect(self._toggle_privacy)
        self.btn_siren = QPushButton("Syrena: OFF")
        self.btn_siren.setProperty("danger", True)
        self.btn_siren.clicked.connect(self._toggle_siren)
        self.cmb_siren_type = QComboBox()
        self.cmb_siren_type.addItems(["0: Syrena", "1: Red Alert", "2: Emergency", "3: Motion Alarm", "4: Dual-Tone"])
        act_col.addWidget(self.btn_privacy)
        act_col.addWidget(self.btn_siren)
        act_col.addWidget(self.cmb_siren_type)
        ptz_row.addLayout(act_col)
        lay.addWidget(grp_ptz)

        grp_cam = QGroupBox("Strumień, Dzień/Noc i Audio")
        form = QFormLayout(grp_cam)
        self.cmb_fps = QComboBox()
        self.cmb_fps.addItems(["15", "25", "30"])
        self.cmb_fps.setCurrentText("25")
        self.spn_bitrate = QSpinBox()
        self.spn_bitrate.setRange(512, 6144)
        self.spn_bitrate.setSingleStep(512)
        self.spn_bitrate.setValue(2048)
        self.cmb_night = QComboBox()
        self.cmb_night.addItems(["0: Dzień", "1: Noc", "2: Auto"])
        self.cmb_night.setCurrentIndex(2)
        self.cmb_ir = QComboBox()
        self.cmb_ir.addItems(["0: OFF", "1: ON", "2: Auto"])
        self.cmb_ir.setCurrentIndex(2)
        self.chk_hflip = QCheckBox("Odbicie poziome (HFlip)")
        self.chk_vflip = QCheckBox("Odbicie pionowe (VFlip)")
        self.chk_mic = QCheckBox("Mikrofon RTSP ON")
        self.chk_mic.setChecked(True)
        self.spn_mic_vol = QSpinBox()
        self.spn_mic_vol.setRange(0, 100)
        self.spn_mic_vol.setValue(75)
        self.spn_spk_vol = QSpinBox()
        self.spn_spk_vol.setRange(0, 100)
        self.spn_spk_vol.setValue(85)

        form.addRow("FPS:", self.cmb_fps)
        form.addRow("Bitrate (kbps):", self.spn_bitrate)
        form.addRow("Tryb Dzień/Noc:", self.cmb_night)
        form.addRow("IR LED (GPIO 49):", self.cmb_ir)
        form.addRow("", self.chk_hflip)
        form.addRow("", self.chk_vflip)
        form.addRow("", self.chk_mic)
        form.addRow("Głośność mikrofonu:", self.spn_mic_vol)
        form.addRow("Głośność głośnika:", self.spn_spk_vol)

        btn_save_cam = QPushButton("Zapisz ustawienia kamery i audio")
        btn_save_cam.clicked.connect(self._save_cam_cfg)
        form.addRow(btn_save_cam)
        lay.addWidget(grp_cam)
        lay.addStretch()
        scroll.setWidget(w)
        return scroll

    def _build_ivs_tab(self) -> QWidget:
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setFrameShape(QFrame.NoFrame)
        w = QWidget()
        lay = QVBoxLayout(w)
        form = QFormLayout()

        self.chk_motion = QCheckBox("Detekcja ruchu (IMP_IVS_Move)")
        self.chk_track = QCheckBox("Śledzenie celu PTZ")
        self.chk_patrol = QCheckBox("Patrol stref")
        self.chk_motion_siren = QCheckBox("Auto-syrena przy ruchu")
        self.chk_pc_beep = QCheckBox("Powiadomienie dźwiękowe na PC przy ruchu")
        self.chk_pc_beep.setChecked(True)
        self.chk_show_zones = QCheckBox("Pokaż strefy na wideo (rysuj myszką)")
        self.chk_show_zones.setChecked(True)
        self.chk_show_zones.toggled.connect(self._on_zone_ui_changed)

        self.spn_sense = QSpinBox()
        self.spn_sense.setRange(0, 4)
        self.spn_sense.setValue(4)
        self.cmb_zone_cnt = QComboBox()
        self.cmb_zone_cnt.addItems(["1", "2", "3"])
        self.cmb_zone_cnt.currentIndexChanged.connect(self._on_zone_ui_changed)
        self.cmb_active_zone = QComboBox()
        self.cmb_active_zone.addItems(["Strefa 1", "Strefa 2", "Strefa 3"])
        self.cmb_active_zone.currentIndexChanged.connect(self._on_zone_ui_changed)

        form.addRow("", self.chk_motion)
        form.addRow("", self.chk_track)
        form.addRow("", self.chk_patrol)
        form.addRow("", self.chk_motion_siren)
        form.addRow("", self.chk_pc_beep)
        form.addRow("", self.chk_show_zones)
        form.addRow("Czułość (0–4):", self.spn_sense)
        form.addRow("Liczba stref:", self.cmb_zone_cnt)
        form.addRow("Aktywna strefa:", self.cmb_active_zone)
        lay.addLayout(form)

        row_btns = QHBoxLayout()
        btn_full = QPushButton("Pełny kadr")
        btn_full.setProperty("secondary", True)
        btn_full.clicked.connect(self._set_full_zone)
        btn_save_ivs = QPushButton("Zapisz strefy i detekcję")
        btn_save_ivs.clicked.connect(self._save_ivs_cfg)
        row_btns.addWidget(btn_full)
        row_btns.addWidget(btn_save_ivs)
        lay.addLayout(row_btns)
        lay.addStretch()
        scroll.setWidget(w)
        return scroll

    def _build_sd_r2_tab(self) -> QWidget:
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setFrameShape(QFrame.NoFrame)
        w = QWidget()
        lay = QVBoxLayout(w)

        top = QHBoxLayout()
        btn_ref = QPushButton("Odśwież nagrania SD")
        btn_ref.setProperty("secondary", True)
        btn_ref.clicked.connect(self._refresh_recs)
        btn_dl = QPushButton("Pobierz zaznaczone")
        btn_dl.clicked.connect(self._download_selected_rec)
        btn_del = QPushButton("Usuń zaznaczone")
        btn_del.setProperty("danger", True)
        btn_del.clicked.connect(self._delete_selected_rec)
        btn_fmt = QPushButton("Formatuj kartę SD")
        btn_fmt.setProperty("danger", True)
        btn_fmt.clicked.connect(self._format_sd_card)
        top.addWidget(btn_ref)
        top.addWidget(btn_dl)
        top.addWidget(btn_del)
        top.addWidget(btn_fmt)
        lay.addLayout(top)

        top2 = QHBoxLayout()
        btn_flash_spi = QPushButton("Wgraj OpenFW (mtd7) do SPI przez Wi-Fi")
        btn_flash_spi.setProperty("danger", True)
        btn_flash_spi.clicked.connect(self._flash_mtd7_wifi)
        btn_sync_time = QPushButton("Synchronizuj czas")
        btn_sync_time.setProperty("secondary", True)
        btn_sync_time.clicked.connect(self._sync_camera_time)
        btn_r2_test = QPushButton("Test R2")
        btn_r2_test.setProperty("secondary", True)
        btn_r2_test.clicked.connect(self._test_r2_conn)
        btn_net_wiz = QPushButton("Kreator Wi-Fi / Sieć")
        btn_net_wiz.setProperty("secondary", True)
        btn_net_wiz.clicked.connect(self._open_net_wizard)
        top2.addWidget(btn_flash_spi)
        top2.addWidget(btn_sync_time)
        top2.addWidget(btn_r2_test)
        top2.addWidget(btn_net_wiz)
        lay.addLayout(top2)

        self.tbl_recs = QTableWidget(0, 2)
        self.tbl_recs.setHorizontalHeaderLabels(["Plik", "Rozmiar (KB)"])
        self.tbl_recs.horizontalHeader().setSectionResizeMode(0, QHeaderView.Stretch)
        self.tbl_recs.setSelectionBehavior(QTableWidget.SelectRows)
        self.tbl_recs.setSelectionMode(QTableWidget.SingleSelection)
        self.tbl_recs.setMinimumHeight(140)
        self.tbl_recs.setMaximumHeight(220)
        lay.addWidget(self.tbl_recs)

        grp_r2 = QGroupBox("Harmonogram nagrywania SD, Cloudflare R2 i Tunel WSS")
        rf = QFormLayout(grp_r2)
        self.cmb_sd_mode = QComboBox()
        self.cmb_sd_mode.addItems(["0: Wyłączony", "1: Ciągły", "2: Tylko przy ruchu"])
        self.cmb_sd_mode.setCurrentIndex(1)
        self.spn_sd_seg = QSpinBox()
        self.spn_sd_seg.setRange(10, 600)
        self.spn_sd_seg.setValue(60)
        self.spn_sd_post = QSpinBox()
        self.spn_sd_post.setRange(5, 300)
        self.spn_sd_post.setValue(20)
        self.chk_sd_sched = QCheckBox("Harmonogram SD")
        self.ed_sd_start = QLineEdit("00:00")
        self.ed_sd_end = QLineEdit("23:59")
        self.ed_sd_days = QLineEdit("1111111")

        self.cmb_r2_mode = QComboBox()
        self.cmb_r2_mode.addItems([
            "0: Wyłączony",
            "1: Wszystko (nagrania + snap)",
            "2: Tylko zdarzenia ruchu",
            "3: Tylko Snapshoty (co X s)",
        ])
        self.spn_r2_snap = QSpinBox()
        self.spn_r2_snap.setRange(10, 3600)
        self.spn_r2_snap.setValue(60)
        self.chk_r2_sched = QCheckBox("Harmonogram R2")
        self.ed_r2_start = QLineEdit("00:00")
        self.ed_r2_end = QLineEdit("23:59")
        self.ed_r2_days = QLineEdit("1111111")
        self.chk_r2_del = QCheckBox("Usuń z SD po udanym uploadzie do R2")
        self.ed_r2_ep = QLineEdit()
        self.ed_r2_ep.setPlaceholderText("https://<account_id>.r2.cloudflarestorage.com")
        self.ed_r2_bucket = QLineEdit()
        self.ed_r2_prefix = QLineEdit()
        self.ed_r2_ak = QLineEdit()
        self.ed_r2_sk = QLineEdit()
        self.ed_r2_sk.setEchoMode(QLineEdit.Password)

        self.chk_tunnel = QCheckBox("Zdalny podgląd na żywo (Tunel WSS → Worker)")
        self.ed_tunnel_url = QLineEdit()
        self.ed_tunnel_url.setPlaceholderText("wss://mc200-r2-viewer.xxx.workers.dev/ws/cam")
        self.ed_tunnel_token = QLineEdit()
        self.ed_tunnel_token.setEchoMode(QLineEdit.Password)
        self.ed_tunnel_token.setPlaceholderText("(pozostaw puste, aby nie zmieniać)")

        btn_save_r2 = QPushButton("Zapisz ustawienia SD, R2 i Tunelu")
        btn_save_r2.clicked.connect(self._save_sd_r2_cfg)

        rf.addRow("Tryb zapisu SD:", self.cmb_sd_mode)
        rf.addRow("Długość segmentu SD (s):", self.spn_sd_seg)
        rf.addRow("Dogrywanie po ruchu (s):", self.spn_sd_post)
        rf.addRow("", self.chk_sd_sched)
        rf.addRow("SD Od (HH:MM):", self.ed_sd_start)
        rf.addRow("SD Do (HH:MM):", self.ed_sd_end)
        rf.addRow("Dni SD (Pn-Nd 1/0):", self.ed_sd_days)
        rf.addRow("Tryb Cloudflare R2:", self.cmb_r2_mode)
        rf.addRow("Interwał snapshotów R2 (s):", self.spn_r2_snap)
        rf.addRow("", self.chk_r2_sched)
        rf.addRow("R2 Od (HH:MM):", self.ed_r2_start)
        rf.addRow("R2 Do (HH:MM):", self.ed_r2_end)
        rf.addRow("Dni R2 (Pn-Nd 1/0):", self.ed_r2_days)
        rf.addRow("", self.chk_r2_del)
        rf.addRow("R2 Endpoint:", self.ed_r2_ep)
        rf.addRow("R2 Bucket:", self.ed_r2_bucket)
        rf.addRow("R2 Prefix:", self.ed_r2_prefix)
        rf.addRow("Access Key:", self.ed_r2_ak)
        rf.addRow("Secret Key:", self.ed_r2_sk)
        rf.addRow("", self.chk_tunnel)
        rf.addRow("Tunnel URL:", self.ed_tunnel_url)
        rf.addRow("Tunnel Token:", self.ed_tunnel_token)
        rf.addRow(btn_save_r2)
        lay.addWidget(grp_r2)
        lay.addStretch()
        scroll.setWidget(w)
        return scroll

    def connect_openfw(self) -> None:
        if not self._sync_host():
            return
        self.disconnect_openfw()
        self._connected = True
        stop_ev = threading.Event()
        self._stream_stop = stop_ev
        self.video.set_status_text("Łączenie z OpenFW...")
        self._poll_timer.start()

        def _init() -> None:
            try:
                tz_min = int((datetime.now().astimezone().utcoffset().total_seconds()) // 60)
                self.client.sync_time(tz_offset_min=tz_min)
                cfg = self.client.get_config()
                self._sig_config.emit(cfg)
                st = self.client.get_status()
                self._sig_status.emit(st)
                recs = self.client.list_recordings()
                self._sig_recs.emit(recs)
            except Exception as exc:
                self._sig_msg.emit(f"Błąd OpenFW: {exc}")

        self._run_bg(_init)
        threading.Thread(
            target=self.client.stream_mjpeg,
            args=(stop_ev, self._sig_frame.emit, self._sig_stream_err.emit),
            daemon=True,
        ).start()

        self._audio = RtspPcmaAudioClient(self.client.host)
        self._audio.set_volume(self.video_pane.slider_pc_vol.value())
        self._audio.set_muted(self._audio_muted)
        self._audio.start(on_status=lambda m: self._sig_msg.emit(m))

    def disconnect_openfw(self) -> None:
        self._connected = False
        self._poll_timer.stop()
        self._stream_stop.set()
        if self._audio is not None:
            self._audio.stop()
            self._audio = None
        self.video.set_status_text("OpenFW: zatrzymano podgląd")

    def save_snapshot_png(self) -> None:
        img = self.video.current_image()
        if img is None or img.isNull():
            QMessageBox.information(self, "Snapshot", "Brak aktualnej klatki wideo do zapisania.")
            return
        default_name = f"mc200_openfw_{datetime.now().strftime('%Y%m%d_%H%M%S')}.png"
        path, _ = QFileDialog.getSaveFileName(self, "Zapisz Snapshot PNG", default_name, "PNG (*.png)")
        if path and img.save(path, "PNG"):
            self.video_pane.lbl_msg.setText(f"Zapisano snapshot: {Path(path).name}")

    def _toggle_audio_mute(self) -> None:
        self._audio_muted = not self._audio_muted
        self.video_pane.btn_mute.setText("Dźwięk: OFF" if self._audio_muted else "Dźwięk: ON")
        self.video_pane.btn_mute.setProperty("activeToggle", not self._audio_muted)
        self.video_pane.btn_mute.style().unpolish(self.video_pane.btn_mute)
        self.video_pane.btn_mute.style().polish(self.video_pane.btn_mute)
        if self._audio is not None:
            self._audio.set_muted(self._audio_muted)

    def _on_pc_vol_changed(self, val: int) -> None:
        if self._audio is not None:
            self._audio.set_volume(val)

    def _poll_status(self) -> None:
        if self._connected:
            self._run_bg(self._safe_status_fetch)

    def _safe_status_fetch(self) -> None:
        try:
            self._sig_status.emit(self.client.get_status())
        except Exception:
            pass

    def _on_frame(self, data: bytes) -> None:
        self.video.set_frame(data)

    def _on_stream_err(self, err: str) -> None:
        self.video.set_status_text(err)

    def _on_zoom_changed(self, zm: float) -> None:
        self.video_pane.lbl_zoom.setText(f"Zoom: {zm:.1f}x")
        self.video_pane.slider_zoom.blockSignals(True)
        self.video_pane.slider_zoom.setValue(int(round(zm * 10)))
        self.video_pane.slider_zoom.blockSignals(False)

    def _on_zone_drawn(self, x1: int, y1: int, x2: int, y2: int) -> None:
        self.video_pane.lbl_msg.setText(f"Strefa {self.video.active_zone + 1}: {x1},{y1} → {x2},{y2}")

    def _on_zone_ui_changed(self) -> None:
        self.video.show_zones = self.chk_show_zones.isChecked()
        self.video.zone_count = int(self.cmb_zone_cnt.currentText() or "1")
        self.video.active_zone = self.cmb_active_zone.currentIndex()
        self.video.set_zoom(self.video.zoom)

    def _set_full_zone(self) -> None:
        zi = self.cmb_active_zone.currentIndex()
        self.video.zones[zi] = [0.0, 0.0, 100.0, 100.0, self.video.cur_pan, self.video.cur_tilt]
        self.video.update()

    def _on_status(self, st: Dict[str, Any]) -> None:
        pan = float(st.get("pan", 178.0))
        tilt = float(st.get("tilt", 15.0))
        self.video.cur_pan = pan
        self.video.cur_tilt = tilt
        self._siren_on = bool(st.get("siren", 0))
        self._privacy_on = bool(st.get("privacy", 0))
        self.btn_siren.setText("Syrena: ON" if self._siren_on else "Syrena: OFF")
        self.btn_privacy.setText("Prywatność: ON" if self._privacy_on else "Prywatność: OFF")
        self.video.set_privacy(self._privacy_on)
        self.video.update()

        cur_mot = 1 if st.get("motion") else 0
        if cur_mot == 1 and self._last_motion == 0 and self.chk_pc_beep.isChecked():
            QApplication.beep()
            self.video_pane.lbl_msg.setText("ALARM: Wykryto ruch w strefie!")
        self._last_motion = cur_mot

        mot = "RUCH!" if cur_mot else f"OK ({st.get('motion_count', 0)})"
        self.video_pane.lbl_telem.setText(
            f"PAN {round(pan)}° / TILT {round(tilt)}° | RAM {st.get('mem_free_kb', '-')} KB | "
            f"SD {st.get('sd_free_mb', '-')} MB | IVS {mot} | R2 {st.get('r2_status', 'OFF')} | "
            f"Tunel {st.get('tunnel_status', 'OFF')}"
        )

    def _on_config(self, cfg: Dict[str, Any]) -> None:
        self.cmb_fps.setCurrentText(str(cfg.get("fps", "25")))
        self.spn_bitrate.setValue(int(cfg.get("bitrate", 2048)))
        self.cmb_night.setCurrentIndex(max(0, min(2, int(cfg.get("night_mode", 2)))))
        self.cmb_ir.setCurrentIndex(max(0, min(2, int(cfg.get("ir_led_mode", 2)))))
        self.chk_hflip.setChecked(str(cfg.get("hflip", "0")) == "1")
        self.chk_vflip.setChecked(str(cfg.get("vflip", "0")) == "1")
        self.chk_mic.setChecked(str(cfg.get("mic_enable", "1")) == "1")
        self.spn_mic_vol.setValue(int(cfg.get("mic_vol", 75)))
        self.spn_spk_vol.setValue(int(cfg.get("spk_vol", 85)))
        self.cmb_siren_type.setCurrentIndex(max(0, min(4, int(cfg.get("siren_type", 0)))))

        self.chk_motion.setChecked(str(cfg.get("motion_enable", "0")) == "1")
        self.chk_track.setChecked(str(cfg.get("target_track", "0")) == "1")
        self.chk_patrol.setChecked(str(cfg.get("patrol_enable", "0")) == "1")
        self.chk_motion_siren.setChecked(str(cfg.get("motion_siren", "0")) == "1")
        self.spn_sense.setValue(max(0, min(4, int(cfg.get("motion_sense", 4)))))
        self.cmb_zone_cnt.setCurrentText(str(cfg.get("motion_zone_cnt", "1")))

        for idx, key in enumerate(("motion_zone", "motion_zone2", "motion_zone3")):
            if key in cfg and cfg[key]:
                self.video.zones[idx] = parse_zone_tuple(cfg[key], self.video.cur_pan, self.video.cur_tilt)
        self._on_zone_ui_changed()

        sd_m = int(cfg.get("sd_rec_mode", 1 if str(cfg.get("sd_rec_enable", "1")) == "1" else 0))
        self.cmb_sd_mode.setCurrentIndex(max(0, min(2, sd_m)))
        self.spn_sd_seg.setValue(max(10, min(600, int(cfg.get("sd_seg_sec", 60)))))
        self.spn_sd_post.setValue(max(5, min(300, int(cfg.get("sd_post_motion_sec", 20)))))
        self.chk_sd_sched.setChecked(str(cfg.get("sd_sched_enable", "0")) == "1")
        self.ed_sd_start.setText(str(cfg.get("sd_sched_start", "00:00")))
        self.ed_sd_end.setText(str(cfg.get("sd_sched_end", "23:59")))
        self.ed_sd_days.setText(str(cfg.get("sd_sched_days", "1111111")))

        r2_m = int(cfg.get("r2_mode", 1 if str(cfg.get("r2_enable", "0")) == "1" else 0))
        self.cmb_r2_mode.setCurrentIndex(max(0, min(3, r2_m)))
        self.spn_r2_snap.setValue(max(10, min(3600, int(cfg.get("r2_snap_interval_sec", 60)))))
        self.chk_r2_sched.setChecked(str(cfg.get("r2_sched_enable", "0")) == "1")
        self.ed_r2_start.setText(str(cfg.get("r2_sched_start", "00:00")))
        self.ed_r2_end.setText(str(cfg.get("r2_sched_end", "23:59")))
        self.ed_r2_days.setText(str(cfg.get("r2_sched_days", "1111111")))
        self.chk_r2_del.setChecked(str(cfg.get("r2_delete_after_upload", "0")) == "1")
        self.ed_r2_ep.setText(str(cfg.get("r2_endpoint", "")))
        self.ed_r2_bucket.setText(str(cfg.get("r2_bucket", "")))
        self.ed_r2_prefix.setText(str(cfg.get("r2_prefix", "")))
        self.ed_r2_ak.setText(str(cfg.get("r2_access_key", "")))
        self.ed_r2_sk.setText("")
        self.chk_tunnel.setChecked(str(cfg.get("tunnel_enable", "0")) == "1")
        self.ed_tunnel_url.setText(str(cfg.get("tunnel_url", "")))
        self.ed_tunnel_token.setText("")

    def _send_ptz(self, *, center: bool = False, motor: int = 0, direction: int = 1) -> None:
        if not self._sync_host():
            return
        self._run_bg(lambda: self.client.ptz(center=center, motor=motor, direction=direction))
        for delay in (200, 500, 900, 1400):
            QTimer.singleShot(delay, self._poll_status)

    def _toggle_privacy(self) -> None:
        if not self._sync_host():
            return
        nxt = not self._privacy_on
        self.video.set_privacy(nxt)
        self._run_bg(lambda: self._apply_set({"privacy_mode": 1 if nxt else 0}))
        if not nxt and self._connected:
            QTimer.singleShot(600, self.connect_openfw)

    def _toggle_siren(self) -> None:
        if not self._sync_host():
            return
        nxt = not self._siren_on
        self._run_bg(lambda: self._sig_status.emit(self.client.set_siren(nxt)))

    def _apply_set(self, params: Dict[str, Any]) -> None:
        try:
            res = self.client.set_config(params)
            self._sig_msg.emit("Zapisano" if res.get("ok") else "Błąd zapisu")
            self._sig_status.emit(self.client.get_status())
        except Exception as exc:
            self._sig_msg.emit(f"Błąd: {exc}")

    def _save_cam_cfg(self) -> None:
        if not self._sync_host():
            return
        params = {
            "fps": self.cmb_fps.currentText(),
            "bitrate": self.spn_bitrate.value(),
            "night_mode": self.cmb_night.currentIndex(),
            "ir_led_mode": self.cmb_ir.currentIndex(),
            "hflip": 1 if self.chk_hflip.isChecked() else 0,
            "vflip": 1 if self.chk_vflip.isChecked() else 0,
            "mic_enable": 1 if self.chk_mic.isChecked() else 0,
            "mic_vol": self.spn_mic_vol.value(),
            "spk_vol": self.spn_spk_vol.value(),
            "siren_type": self.cmb_siren_type.currentIndex(),
        }
        self._run_bg(lambda: self._apply_set(params))

    def _save_ivs_cfg(self) -> None:
        if not self._sync_host():
            return

        def fmt(z: List[float]) -> str:
            return f"{int(round(z[0]))},{int(round(z[1]))},{int(round(z[2]))},{int(round(z[3]))},{z[4]:.1f},{z[5]:.1f}"

        params = {
            "motion_enable": 1 if self.chk_motion.isChecked() else 0,
            "target_track": 1 if self.chk_track.isChecked() else 0,
            "patrol_enable": 1 if self.chk_patrol.isChecked() else 0,
            "motion_siren": 1 if self.chk_motion_siren.isChecked() else 0,
            "motion_sense": self.spn_sense.value(),
            "motion_zone_cnt": self.cmb_zone_cnt.currentText(),
            "motion_zone": fmt(self.video.zones[0]),
            "motion_zone2": fmt(self.video.zones[1]),
            "motion_zone3": fmt(self.video.zones[2]),
        }
        self._run_bg(lambda: self._apply_set(params))

    def _refresh_recs(self) -> None:
        if not self._sync_host():
            return
        self._run_bg(lambda: self._sig_recs.emit(self.client.list_recordings()))

    def _on_recs(self, recs: List[Dict[str, Any]]) -> None:
        self.tbl_recs.setRowCount(len(recs))
        for r, item in enumerate(recs):
            self.tbl_recs.setItem(r, 0, QTableWidgetItem(str(item.get("name", ""))))
            self.tbl_recs.setItem(r, 1, QTableWidgetItem(str(item.get("size_kb", 0))))

    def _download_selected_rec(self) -> None:
        row = self.tbl_recs.currentRow()
        if row < 0:
            return
        name = self.tbl_recs.item(row, 0).text()
        dest, _ = QFileDialog.getSaveFileName(self, "Zapisz nagranie", name)
        if not dest:
            return
        self._run_bg(lambda: self._do_dl(name, Path(dest)))

    def _do_dl(self, name: str, dest: Path) -> None:
        try:
            nbytes = self.client.download_recording(name, dest)
            self._sig_msg.emit(f"Pobrano {name} ({nbytes // 1024} KB)")
        except Exception as exc:
            self._sig_msg.emit(f"Błąd pobierania: {exc}")

    def _delete_selected_rec(self) -> None:
        row = self.tbl_recs.currentRow()
        if row < 0:
            return
        name = self.tbl_recs.item(row, 0).text()

        def _do_del() -> None:
            try:
                self.client.delete_recording(name)
                self._sig_recs.emit(self.client.list_recordings())
            except Exception as exc:
                self._sig_msg.emit(f"Błąd usuwania: {exc}")

        self._run_bg(_do_del)

    def _format_sd_card(self) -> None:
        if not self._sync_host():
            return
        ans = QMessageBox.warning(
            self,
            "Formatowanie karty SD",
            "Czy na pewno sformatować kartę microSD (FAT32)?\n"
            "Wszystkie nagrania na karcie zostaną bezpowrotnie usunięte.\n"
            "(Konfiguracja OpenFW we flashu zostanie zachowana).",
            QMessageBox.Yes | QMessageBox.No,
            QMessageBox.No,
        )
        if ans != QMessageBox.Yes:
            return
        self._sig_msg.emit("Formatowanie karty microSD w toku...")

        def _do_fmt() -> None:
            try:
                res = self.client.format_sd_card()
                if res.get("ok"):
                    self._sig_msg.emit(f"Karta SD sformatowana ({res.get('dev', 'OK')}).")
                    self._sig_recs.emit(self.client.list_recordings())
                else:
                    self._sig_msg.emit(f"Błąd formatowania SD: {res.get('error', res)}")
            except Exception as exc:
                self._sig_msg.emit(f"Błąd formatowania SD: {exc}")

        self._run_bg(_do_fmt)

    def _save_sd_r2_cfg(self) -> None:
        if not self._sync_host():
            return
        sd_m = self.cmb_sd_mode.currentIndex()
        r2_m = self.cmb_r2_mode.currentIndex()
        params: Dict[str, Any] = {
            "sd_rec_mode": sd_m,
            "sd_rec_enable": 1 if sd_m > 0 else 0,
            "sd_seg_sec": self.spn_sd_seg.value(),
            "sd_post_motion_sec": self.spn_sd_post.value(),
            "sd_sched_enable": 1 if self.chk_sd_sched.isChecked() else 0,
            "sd_sched_start": self.ed_sd_start.text().strip() or "00:00",
            "sd_sched_end": self.ed_sd_end.text().strip() or "23:59",
            "sd_sched_days": self.ed_sd_days.text().strip() or "1111111",
            "r2_mode": r2_m,
            "r2_enable": 1 if r2_m > 0 else 0,
            "r2_snap_interval_sec": self.spn_r2_snap.value(),
            "r2_sched_enable": 1 if self.chk_r2_sched.isChecked() else 0,
            "r2_sched_start": self.ed_r2_start.text().strip() or "00:00",
            "r2_sched_end": self.ed_r2_end.text().strip() or "23:59",
            "r2_sched_days": self.ed_r2_days.text().strip() or "1111111",
            "r2_delete_after_upload": 1 if self.chk_r2_del.isChecked() else 0,
            "r2_endpoint": self.ed_r2_ep.text().strip(),
            "r2_bucket": self.ed_r2_bucket.text().strip(),
            "r2_prefix": self.ed_r2_prefix.text().strip(),
            "r2_access_key": self.ed_r2_ak.text().strip(),
            "tunnel_enable": 1 if self.chk_tunnel.isChecked() else 0,
            "tunnel_url": self.ed_tunnel_url.text().strip(),
        }
        sk = self.ed_r2_sk.text().strip()
        if sk:
            params["r2_secret_key"] = sk
        tt = self.ed_tunnel_token.text().strip()
        if tt:
            params["tunnel_token"] = tt
        self._run_bg(lambda: self._apply_set(params))

    def _sync_camera_time(self) -> None:
        if not self._sync_host():
            return
        self._run_bg(lambda: self._run_msg_call("Synchronizacja czasu", self.client.sync_time))

    def _test_r2_conn(self) -> None:
        if not self._sync_host():
            return
        self._sig_msg.emit("Testowanie połączenia R2...")

        def _do_test() -> None:
            try:
                res = self.client.test_r2()
                if res.get("ok"):
                    self._sig_msg.emit("Test R2: OK")
                else:
                    self._sig_msg.emit(f"Test R2 błąd: {res.get('error', res)}")
            except Exception as exc:
                self._sig_msg.emit(f"Test R2 błąd: {exc}")

        self._run_bg(_do_test)

    def _run_msg_call(self, label: str, fn: Any) -> None:
        try:
            res = fn()
            self._sig_msg.emit(f"{label}: {'OK' if res.get('ok') else res}")
        except Exception as exc:
            self._sig_msg.emit(f"{label} błąd: {exc}")

    def _open_net_wizard(self) -> None:
        if not self._sync_host():
            return
        dlg = QDialog(self)
        dlg.setWindowTitle("Kreator nowej sieci Wi-Fi i IP")
        dlg.resize(440, 480)
        lay = QVBoxLayout(dlg)

        lbl_cur = QLabel("Pobieranie aktualnej konfiguracji...")
        lbl_cur.setWordWrap(True)
        lay.addWidget(lbl_cur)

        scan_row = QHBoxLayout()
        btn_scan = QPushButton("Skanuj sieci Wi-Fi")
        lbl_scan = QLabel("")
        scan_row.addWidget(btn_scan)
        scan_row.addWidget(lbl_scan, 1)
        lay.addLayout(scan_row)

        tbl_wifi = QTableWidget(0, 3)
        tbl_wifi.setHorizontalHeaderLabels(["SSID", "Sygnał (dBm)", "Zabezp."])
        tbl_wifi.horizontalHeader().setSectionResizeMode(0, QHeaderView.Stretch)
        tbl_wifi.setSelectionBehavior(QTableWidget.SelectRows)
        tbl_wifi.setSelectionMode(QTableWidget.SingleSelection)
        tbl_wifi.setMaximumHeight(150)
        lay.addWidget(tbl_wifi)

        form = QFormLayout()
        ed_ssid = QLineEdit()
        ed_psk = QLineEdit()
        ed_psk.setEchoMode(QLineEdit.Password)
        ed_psk.setPlaceholderText("(puste = bez zmian / sieć otwarta)")
        cmb_mode = QComboBox()
        cmb_mode.addItems(["Automatyczne IP (DHCP — zalecane)", "Statyczne IP"])
        ed_ip = QLineEdit()
        ed_mask = QLineEdit("255.255.255.0")
        ed_gw = QLineEdit()

        form.addRow("Nazwa sieci (SSID):", ed_ssid)
        form.addRow("Hasło Wi-Fi:", ed_psk)
        form.addRow("Tryb IP:", cmb_mode)
        form.addRow("IP kamery:", ed_ip)
        form.addRow("Maska:", ed_mask)
        form.addRow("Brama (router):", ed_gw)
        lay.addLayout(form)

        def _toggle_static() -> None:
            is_st = cmb_mode.currentIndex() == 1
            for w in (ed_ip, ed_mask, ed_gw):
                w.setEnabled(is_st)

        cmb_mode.currentIndexChanged.connect(_toggle_static)
        _toggle_static()

        def _on_row_clicked(row: int, _col: int) -> None:
            it = tbl_wifi.item(row, 0)
            if it:
                ed_ssid.setText(it.text())

        tbl_wifi.cellClicked.connect(_on_row_clicked)

        try:
            cur = self.client.get_net_config()
            lbl_cur.setText(
                f"Aktualne IP: {cur.get('live_ip', '-')} | SSID: {cur.get('ssid', '-')} | "
                f"Tryb: {'Statyczne' if cur.get('mode') == 'static' else 'DHCP'}"
            )
            ed_ssid.setText(str(cur.get("ssid", "")))
            cmb_mode.setCurrentIndex(1 if cur.get("mode") == "static" else 0)
            ed_ip.setText(str(cur.get("cam_ip") or cur.get("live_ip") or ""))
            ed_mask.setText(str(cur.get("netmask") or "255.255.255.0"))
            ed_gw.setText(str(cur.get("gw_ip") or ""))
            _toggle_static()
        except Exception as exc:
            lbl_cur.setText(f"Błąd odczytu konfiguracji: {exc}")

        def _do_scan() -> None:
            lbl_scan.setText("Skanowanie...")
            QApplication.processEvents()
            try:
                nets = sorted(self.client.scan_wifi(), key=lambda x: int(x.get("rssi", -99)), reverse=True)
                tbl_wifi.setRowCount(len(nets))
                for r, n in enumerate(nets):
                    tbl_wifi.setItem(r, 0, QTableWidgetItem(str(n.get("ssid", ""))))
                    tbl_wifi.setItem(r, 1, QTableWidgetItem(str(n.get("rssi", ""))))
                    tbl_wifi.setItem(r, 2, QTableWidgetItem("WPA" if n.get("enc") else "OPEN"))
                lbl_scan.setText(f"Znaleziono: {len(nets)}")
            except Exception as exc:
                lbl_scan.setText(f"Błąd: {exc}")

        btn_scan.clicked.connect(_do_scan)

        btns = QHBoxLayout()
        btn_cancel = QPushButton("Anuluj")
        btn_cancel.setProperty("secondary", True)
        btn_cancel.clicked.connect(dlg.reject)
        btn_apply = QPushButton("Zapisz i połącz (Restart)")
        btn_apply.setProperty("danger", True)
        btns.addWidget(btn_cancel)
        btns.addWidget(btn_apply)
        lay.addLayout(btns)

        def _do_save() -> None:
            ssid = ed_ssid.text().strip()
            if not ssid:
                QMessageBox.warning(dlg, "Kreator Wi-Fi", "Podaj nazwę sieci (SSID).")
                return
            is_st = cmb_mode.currentIndex() == 1
            mode_str = "static" if is_st else "dhcp"
            ans = QMessageBox.warning(
                dlg,
                "Zapis i restart kamery",
                f"Zapisać nową sieć \"{ssid}\" ({ed_ip.text().strip() if is_st else 'DHCP'}) "
                "i zrestartować kamerę?",
                QMessageBox.Yes | QMessageBox.No,
                QMessageBox.No,
            )
            if ans != QMessageBox.Yes:
                return
            try:
                res = self.client.save_net_setup({
                    "ssid": ssid,
                    "psk": ed_psk.text(),
                    "mode": mode_str,
                    "cam_ip": ed_ip.text().strip(),
                    "netmask": ed_mask.text().strip() or "255.255.255.0",
                    "gw_ip": ed_gw.text().strip(),
                    "reboot": "1",
                })
                if res.get("ok"):
                    QMessageBox.information(dlg, "Kreator Wi-Fi", f"Zapisano! Kamera restartuje się i połączy z \"{ssid}\".")
                    dlg.accept()
                else:
                    QMessageBox.critical(dlg, "Błąd", f"Błąd zapisu: {res.get('error', res)}")
            except Exception as exc:
                QMessageBox.critical(dlg, "Błąd", f"Błąd połączenia: {exc}")

        btn_apply.clicked.connect(_do_save)
        dlg.exec()

    def _flash_mtd7_wifi(self) -> None:
        if not self._sync_host():
            return
        path, _ = QFileDialog.getOpenFileName(
            self, "Wybierz obraz OpenFW mtd7 (SquashFS)", "", "SquashFS (*.squashfs *.bin);;Wszystkie (*.*)"
        )
        if not path:
            return
        ans = QMessageBox.question(
            self,
            "Wgrywanie OpenFW do SPI (mtd7)",
            f"Wgrać {Path(path).name} do pamięci SPI kamery ({self.client.host})?\n"
            "Nie wyłączaj zasilania podczas zapisu (~30s). Kamera zrestartuje się automatycznie.",
            QMessageBox.Yes | QMessageBox.No,
        )
        if ans != QMessageBox.Yes:
            return
        self.video_pane.lbl_msg.setText("Wysyłanie i wgrywanie mtd7 do SPI...")

        def _do_flash() -> None:
            try:
                res = self.client.flash_mtd7(Path(path))
                if res.get("ok"):
                    self._sig_msg.emit("Wgrano mtd7! Kamera restartuje się...")
                else:
                    self._sig_msg.emit(f"Błąd SPI: {res.get('error', 'unknown')}")
            except Exception as exc:
                self._sig_msg.emit(f"Błąd wgrywania SPI: {exc}")

        self._run_bg(_do_flash)
