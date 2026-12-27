"""Parallel /24 LAN camera scanner for Mercusys MC200 (OpenFW :80 and Stock :443/:554)."""

from __future__ import annotations

import concurrent.futures
import json
import socket
import urllib.request
from dataclasses import dataclass
from typing import List, Optional


@dataclass
class DiscoveredCamera:
    ip: str
    mode: str  # "openfw" or "stock"
    label: str


def detect_local_ipv4() -> str:
    """Detect primary local IPv4 address without sending external traffic."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        sock.connect(("192.168.1.1", 80))
        return sock.getsockname()[0]
    except Exception:
        return "192.168.1.100"
    finally:
        sock.close()


def _probe_host(ip: str, timeout: float = 0.35) -> Optional[DiscoveredCamera]:
    # 1. Check OpenFW :80 /api/status
    s80 = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s80.settimeout(timeout)
    try:
        if s80.connect_ex((ip, 80)) == 0:
            s80.close()
            try:
                req = urllib.request.Request(f"http://{ip}/api/status", headers={"Cache-Control": "no-store"})
                with urllib.request.urlopen(req, timeout=0.6) as resp:
                    data = json.loads(resp.read().decode("utf-8", errors="replace"))
                    if isinstance(data, dict) and "pan" in data and "uptime" in data:
                        return DiscoveredCamera(ip=ip, mode="openfw", label=f"{ip} [OpenFW :80]")
            except Exception:
                pass
    except Exception:
        pass
    finally:
        try:
            s80.close()
        except Exception:
            pass

    # 2. Check Stock MC200 (:443 + :554 or :2020)
    s443 = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s443.settimeout(timeout)
    try:
        if s443.connect_ex((ip, 443)) == 0:
            s443.close()
            s2020 = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            s2020.settimeout(timeout)
            has_onvif = s2020.connect_ex((ip, 2020)) == 0
            s2020.close()
            if has_onvif:
                return DiscoveredCamera(ip=ip, mode="stock", label=f"{ip} [Stock :443/ONVIF]")
    except Exception:
        pass
    finally:
        try:
            s443.close()
        except Exception:
            pass
    return None


def scan_lan_cameras(base_ip: Optional[str] = None, max_workers: int = 48) -> List[DiscoveredCamera]:
    """Scan the /24 subnet of base_ip (or local IPv4) for MC200 OpenFW and Stock cameras."""
    ref = (base_ip or "").strip() or detect_local_ipv4()
    parts = ref.split(".")
    if len(parts) != 4:
        ref = detect_local_ipv4()
        parts = ref.split(".")
    prefix = ".".join(parts[:3])
    targets = [f"{prefix}.{i}" for i in range(1, 255)]
    found: List[DiscoveredCamera] = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=max_workers) as pool:
        for res in pool.map(_probe_host, targets):
            if res is not None:
                found.append(res)
    found.sort(key=lambda c: tuple(int(p) for p in c.ip.split(".")))
    return found
