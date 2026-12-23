"""Connection profile management with persistent user-data dir, Windows DPAPI protection, and import/export."""

from __future__ import annotations

import base64
import json
import os
import sys
from pathlib import Path
from typing import Dict, Optional

from pydantic import BaseModel, Field

APP_ROOT = Path(__file__).resolve().parent.parent


def get_data_dir() -> Path:
    """Return persistent writable directory (outside PyInstaller _MEIPASS temp dir!)."""
    if getattr(sys, "frozen", False):
        appdata = os.getenv("APPDATA")
        base = Path(appdata) if appdata else (Path.home() / ".config")
        d = base / "MercusysMC200"
        d.mkdir(parents=True, exist_ok=True)
        return d
    return APP_ROOT


DATA_DIR = get_data_dir()
DEFAULT_PROFILES_PATH = DATA_DIR / "profiles.json"


def protect_secret(plain: str) -> str:
    """Encrypt secret with Windows DPAPI (CryptProtectData) on win32, or reversible encoding elsewhere."""
    if not plain:
        return ""
    raw = plain.encode("utf-8")
    if sys.platform == "win32":
        try:
            import ctypes
            from ctypes import wintypes

            class DATA_BLOB(ctypes.Structure):
                _fields_ = [("cbData", wintypes.DWORD), ("pbData", ctypes.POINTER(ctypes.c_char))]

            in_buf = ctypes.create_string_buffer(raw, len(raw))
            blob_in = DATA_BLOB(len(raw), in_buf)
            blob_out = DATA_BLOB()
            if ctypes.windll.crypt32.CryptProtectData(
                ctypes.byref(blob_in), "MercusysMC200", None, None, None, 0x01, ctypes.byref(blob_out)
            ):
                try:
                    enc = ctypes.string_at(blob_out.pbData, blob_out.cbData)
                    return "dpapi:" + base64.b64encode(enc).decode("ascii")
                finally:
                    ctypes.windll.kernel32.LocalFree(blob_out.pbData)
        except Exception:
            pass
    return "enc:" + base64.b64encode(raw).decode("ascii")


def unprotect_secret(stored: Optional[str]) -> Optional[str]:
    """Decrypt a secret stored by protect_secret(); preserves plain strings for backward compatibility."""
    if not stored:
        return None
    if stored.startswith("dpapi:") and sys.platform == "win32":
        try:
            import ctypes
            from ctypes import wintypes

            class DATA_BLOB(ctypes.Structure):
                _fields_ = [("cbData", wintypes.DWORD), ("pbData", ctypes.POINTER(ctypes.c_char))]

            raw = base64.b64decode(stored[6:])
            in_buf = ctypes.create_string_buffer(raw, len(raw))
            blob_in = DATA_BLOB(len(raw), in_buf)
            blob_out = DATA_BLOB()
            if ctypes.windll.crypt32.CryptUnprotectData(
                ctypes.byref(blob_in), None, None, None, None, 0x01, ctypes.byref(blob_out)
            ):
                try:
                    dec = ctypes.string_at(blob_out.pbData, blob_out.cbData)
                    return dec.decode("utf-8")
                finally:
                    ctypes.windll.kernel32.LocalFree(blob_out.pbData)
        except Exception:
            return None
    if stored.startswith("enc:"):
        try:
            return base64.b64decode(stored[4:]).decode("utf-8")
        except Exception:
            return None
    return stored


class CameraProfile(BaseModel):
    """Saved connection profile with separate camera (HTTPS) and stream (RTSP) credentials."""

    name: str = "default"
    host: str = "192.168.191.1"
    port: int = 443
    username: str = "admin"
    use_https: bool = True
    password: Optional[str] = Field(default=None, exclude=False)
    save_password: bool = False

    rtsp_username: str = "mc200rtsp"
    rtsp_password: Optional[str] = Field(default=None, exclude=False)
    save_rtsp_password: bool = False

    language: str = "pl"  # "pl" | "en"
    theme: str = "auto"   # "auto" | "dark" | "light"
    auto_sync_time: bool = False


def load_profiles(path: Path = DEFAULT_PROFILES_PATH) -> Dict[str, CameraProfile]:
    """Load saved profiles from JSON file, falling back to env defaults."""
    profiles: Dict[str, CameraProfile] = {}
    if path.exists():
        raw = json.loads(path.read_text(encoding="utf-8"))
        for name, item in raw.items():
            prof = CameraProfile(**item)
            prof.password = unprotect_secret(prof.password)
            prof.rtsp_password = unprotect_secret(prof.rtsp_password)
            profiles[name] = prof
    if "default" not in profiles:
        profiles["default"] = CameraProfile(
            name="default",
            host=os.getenv("MC200_HOST", "192.168.191.1"),
            port=int(os.getenv("MC200_PORT", "443")),
            username=os.getenv("MC200_USER", "admin"),
            password=os.getenv("MC200_PASSWORD"),
            rtsp_username=os.getenv("MC200_RTSP_USER", "mc200rtsp"),
            rtsp_password=os.getenv("MC200_RTSP_PASSWORD"),
        )
    return profiles


def save_profile(
    profile: CameraProfile,
    save_password: Optional[bool] = None,
    save_rtsp_password: Optional[bool] = None,
    path: Path = DEFAULT_PROFILES_PATH,
) -> None:
    """Persist a profile to disk; protects passwords with DPAPI unless stripped."""
    profiles = load_profiles(path) if path.exists() else {}
    data_to_store = profile.model_copy()

    keep_cam_pw = profile.save_password if save_password is None else save_password
    keep_rtsp_pw = profile.save_rtsp_password if save_rtsp_password is None else save_rtsp_password
    data_to_store.save_password = keep_cam_pw
    data_to_store.save_rtsp_password = keep_rtsp_pw

    if not keep_cam_pw:
        data_to_store.password = None
    elif data_to_store.password:
        data_to_store.password = protect_secret(data_to_store.password)

    if not keep_rtsp_pw:
        data_to_store.rtsp_password = None
    elif data_to_store.rtsp_password:
        data_to_store.rtsp_password = protect_secret(data_to_store.rtsp_password)

    # Re-protect other loaded profiles before writing back
    serialized: Dict[str, dict] = {}
    for k, v in profiles.items():
        if k == profile.name:
            serialized[k] = data_to_store.model_dump()
        else:
            cp = v.model_copy()
            cp.password = protect_secret(cp.password) if (cp.save_password and cp.password) else None
            cp.rtsp_password = protect_secret(cp.rtsp_password) if (cp.save_rtsp_password and cp.rtsp_password) else None
            serialized[k] = cp.model_dump()
    if profile.name not in serialized:
        serialized[profile.name] = data_to_store.model_dump()

    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(serialized, indent=2, ensure_ascii=False), encoding="utf-8")


def export_profiles_file(dest: Path, source: Path = DEFAULT_PROFILES_PATH) -> None:
    """Export all profiles to a portable JSON file (with reversible encoding so it works across PCs)."""
    profiles = load_profiles(source)
    serialized: Dict[str, dict] = {}
    for k, v in profiles.items():
        cp = v.model_copy()
        cp.password = ("enc:" + base64.b64encode(cp.password.encode("utf-8")).decode("ascii")) if (cp.save_password and cp.password) else None
        cp.rtsp_password = ("enc:" + base64.b64encode(cp.rtsp_password.encode("utf-8")).decode("ascii")) if (cp.save_rtsp_password and cp.rtsp_password) else None
        serialized[k] = cp.model_dump()
    dest.write_text(json.dumps(serialized, indent=2, ensure_ascii=False), encoding="utf-8")


def import_profiles_file(src: Path, dest: Path = DEFAULT_PROFILES_PATH) -> Dict[str, CameraProfile]:
    """Import profiles from a portable JSON file and store them protected in dest."""
    imported = load_profiles(src)
    for prof in imported.values():
        save_profile(prof, path=dest)
    return load_profiles(dest)
