"""HTTP, MJPEG, and rectilinear zone projection client for Mercusys MC200 OpenFW."""

from __future__ import annotations

import json
import math
import threading
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Tuple


PAN_FOCAL_PCT = 70.0
TILT_FOCAL_PCT = 124.4


def proj_coord(pct: float, focal_pct: float, delta_deg: float) -> float:
    """Project a 0..100 screen percentage coordinate across delta_deg via tan(theta)."""
    angle = math.atan((pct - 50.0) / focal_pct) + math.radians(delta_deg)
    if angle <= -1.35:
        return -500.0
    if angle >= 1.35:
        return 600.0
    return 50.0 + focal_pct * math.tan(angle)


def parse_zone_tuple(raw: str, default_pan: float = 178.0, default_tilt: float = 14.0) -> List[float]:
    """Parse a 4-tuple or 6-tuple zone string into [x1, y1, x2, y2, pan, tilt]."""
    parts = [p.strip() for p in str(raw or "").split(",") if p.strip()]
    if len(parts) < 4:
        return [0.0, 0.0, 100.0, 100.0, float(default_pan), float(default_tilt)]
    nums = [float(x) for x in parts[:6]]
    if len(nums) == 4:
        nums.extend([float(default_pan), float(default_tilt)])
    elif len(nums) == 5:
        nums.append(float(default_tilt))
    return nums


def project_zone_rect(
    zone: List[float], cur_pan: float, cur_tilt: float
) -> Optional[Tuple[float, float, float, float]]:
    """Project a world-anchored 6-tuple zone onto current screen percentages (x1, y1, x2, y2), or None if off-screen."""
    zp = zone[4] if len(zone) > 4 else cur_pan
    zt = zone[5] if len(zone) > 5 else cur_tilt
    dp = cur_pan - zp
    dt = cur_tilt - zt
    dx1 = proj_coord(zone[0], PAN_FOCAL_PCT, dp)
    dy1 = proj_coord(zone[1], TILT_FOCAL_PCT, dt)
    dx2 = proj_coord(zone[2], PAN_FOCAL_PCT, dp)
    dy2 = proj_coord(zone[3], TILT_FOCAL_PCT, dt)
    if dx2 <= 1.0 or dx1 >= 99.0 or dy2 <= 1.0 or dy1 >= 99.0:
        return None
    cx1 = max(0.0, dx1)
    cy1 = max(0.0, dy1)
    cx2 = min(100.0, dx2)
    cy2 = min(100.0, dy2)
    if cx2 <= cx1 or cy2 <= cy1:
        return None
    return (cx1, cy1, cx2, cy2)


class OpenFWClient:
    """Lightweight HTTP client for OpenFW embedded web server (:80)."""

    def __init__(self, host: str = "", port: int = 80, timeout: float = 4.0) -> None:
        self.host = host.strip()
        self.port = int(port)
        self.timeout = float(timeout)

    def base_url(self) -> str:
        if not self.host:
            raise ValueError("Brak adresu IP kamery.")
        return f"http://{self.host}:{self.port}" if self.port != 80 else f"http://{self.host}"

    def _get_json(self, path: str, params: Optional[Dict[str, Any]] = None) -> Any:
        url = self.base_url() + path
        if params:
            url += "?" + urllib.parse.urlencode(params)
        req = urllib.request.Request(url, headers={"Cache-Control": "no-store"})
        with urllib.request.urlopen(req, timeout=self.timeout) as resp:
            return json.loads(resp.read().decode("utf-8", errors="replace"))

    def get_status(self) -> Dict[str, Any]:
        return self._get_json("/api/status")

    def get_config(self) -> Dict[str, Any]:
        return self._get_json("/api/config")

    def set_config(self, params: Dict[str, Any]) -> Dict[str, Any]:
        return self._get_json("/api/set", params)

    def sync_time(self, ts_utc: Optional[int] = None, tz_offset_min: int = 60) -> Dict[str, Any]:
        import time as _time
        ts = int(ts_utc if ts_utc is not None else _time.time())
        return self._get_json("/api/time", {"ts": ts, "tz": int(tz_offset_min)})

    def flash_mtd7(self, img_path: Path) -> Dict[str, Any]:
        """Validate SquashFS image locally and stream POST /api/flash_mtd7 over Wi-Fi."""
        import http.client

        data = img_path.read_bytes()
        if len(data) < 4096 or len(data) > 3801088:
            raise ValueError(f"Nieprawidłowy rozmiar obrazu ({len(data)} B, max 3801088 B).")
        if data[:4] != b"hsqs":
            raise ValueError("Plik nie jest obrazem SquashFS (brak sygnatury 'hsqs').")
        conn = http.client.HTTPConnection(self.host, self.port, timeout=120.0)
        try:
            conn.request(
                "POST",
                "/api/flash_mtd7",
                body=data,
                headers={
                    "Content-Type": "application/octet-stream",
                    "Content-Length": str(len(data)),
                },
            )
            resp = conn.getresponse()
            raw = resp.read().decode("utf-8", errors="replace")
            return json.loads(raw)
        finally:
            conn.close()

    def ptz(
        self,
        *,
        center: bool = False,
        stop: bool = False,
        motor: int = 0,
        direction: int = 1,
    ) -> Dict[str, Any]:
        if stop:
            return self._get_json("/api/ptz", {"stop": 1})
        if center:
            return self._get_json("/api/ptz", {"center": 1})
        return self._get_json("/api/ptz", {"motor": int(motor), "dir": 1 if direction >= 1 else -1})

    def set_siren(self, on: bool) -> Dict[str, Any]:
        return self._get_json("/api/siren", {"on": 1 if on else 0})

    def list_recordings(self) -> List[Dict[str, Any]]:
        data = self._get_json("/api/rec")
        return data if isinstance(data, list) else []

    def delete_recording(self, name: str) -> Dict[str, Any]:
        return self._get_json("/api/rec_del", {"name": name})

    def test_r2(self) -> Dict[str, Any]:
        return self._get_json("/api/r2_test")

    def get_net_config(self) -> Dict[str, Any]:
        return self._get_json("/api/net_config")

    def scan_wifi(self) -> List[Dict[str, Any]]:
        data = self._get_json("/api/wifi_scan")
        return data if isinstance(data, list) else []

    def save_net_setup(self, payload: Dict[str, Any]) -> Dict[str, Any]:
        body = json.dumps(payload).encode("utf-8")
        req = urllib.request.Request(
            self.base_url() + "/api/net_setup",
            data=body,
            method="POST",
            headers={"Content-Type": "application/json", "Cache-Control": "no-store"},
        )
        with urllib.request.urlopen(req, timeout=15.0) as resp:
            return json.loads(resp.read().decode("utf-8", errors="replace"))

    def format_sd_card(self) -> Dict[str, Any]:
        req = urllib.request.Request(
            self.base_url() + "/api/sd_format",
            data=b"",
            method="POST",
            headers={"Cache-Control": "no-store"},
        )
        with urllib.request.urlopen(req, timeout=60.0) as resp:
            return json.loads(resp.read().decode("utf-8", errors="replace"))

    def download_recording(self, name: str, dest: Path) -> int:
        url = self.base_url() + "/rec/" + urllib.parse.quote(name, safe="")
        req = urllib.request.Request(url)
        total = 0
        with urllib.request.urlopen(req, timeout=60.0) as resp, dest.open("wb") as out:
            while True:
                chunk = resp.read(65536)
                if not chunk:
                    break
                out.write(chunk)
                total += len(chunk)
        return total

    def fetch_snapshot(self) -> bytes:
        url = self.base_url() + "/snap.jpg"
        req = urllib.request.Request(url, headers={"Cache-Control": "no-store"})
        with urllib.request.urlopen(req, timeout=self.timeout) as resp:
            return resp.read()

    def stream_mjpeg(
        self,
        stop_event: threading.Event,
        on_frame: Callable[[bytes], None],
        on_error: Optional[Callable[[str], None]] = None,
    ) -> None:
        """Read multipart /stream.mjpg frames until stop_event is set."""
        url = self.base_url() + "/stream.mjpg"
        req = urllib.request.Request(url, headers={"Cache-Control": "no-store"})
        try:
            with urllib.request.urlopen(req, timeout=8.0) as resp:
                buf = bytearray()
                while not stop_event.is_set():
                    chunk = resp.read(8192)
                    if not chunk:
                        break
                    buf.extend(chunk)
                    while not stop_event.is_set():
                        soi = buf.find(b"\xff\xd8")
                        if soi < 0:
                            if len(buf) > 65536:
                                del buf[:-2]
                            break
                        eoi = buf.find(b"\xff\xd9", soi + 2)
                        if eoi < 0:
                            if soi > 0:
                                del buf[:soi]
                            break
                        frame = bytes(buf[soi : eoi + 2])
                        del buf[: eoi + 2]
                        on_frame(frame)
        except urllib.error.HTTPError as exc:
            if on_error and not stop_event.is_set():
                on_error("Tryb Prywatny (403)" if exc.code == 403 else f"HTTP {exc.code}")
        except Exception as exc:
            if on_error and not stop_event.is_set():
                on_error(str(exc))
