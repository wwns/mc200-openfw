"""FastAPI local web server (127.0.0.1) for Mercusys MC200 configuration and API testing."""

from __future__ import annotations

import asyncio
import os
import re
import shutil
from pathlib import Path
from typing import Any, AsyncIterator, Dict, Optional
from urllib.parse import quote

from fastapi import FastAPI, HTTPException, Query
from fastapi.responses import FileResponse, StreamingResponse
from pydantic import BaseModel

from .camera_client import CameraClient, CameraSafetyError
from .config import CameraProfile, load_profiles, save_profile

STATIC_DIR = Path(__file__).resolve().parent / "static"

app = FastAPI(title="Mercusys MC200 Local Control & API Tester", version="0.1.0")
client = CameraClient()


class ConnectRequest(BaseModel):
    profile_name: str = "default"
    host: str = "192.168.191.1"
    port: int = 443
    username: str = "admin"
    password: Optional[str] = None
    save_profile: bool = False
    save_password: bool = False
    force_low_attempts: bool = False


class RawQueryRequest(BaseModel):
    payload: Dict[str, Any]
    confirm_write: bool = False


class WifiJoinRequest(BaseModel):
    ssid: str
    password: str
    auth: int = 4
    encryption: int = 3
    confirm_write: bool = False


class FeatureSetRequest(BaseModel):
    feature_id: str
    value: Any
    confirm_write: bool = False


class PtzActionRequest(BaseModel):
    action_id: str
    confirm_write: bool = False


class RtspAccountRequest(BaseModel):
    username: str
    password: str
    confirm_write: bool = False


@app.get("/")
async def index() -> FileResponse:
    return FileResponse(STATIC_DIR / "index.html")


@app.get("/api/status")
async def get_status() -> Dict[str, Any]:
    profiles = load_profiles()
    safe_profiles = {
        name: {**p.model_dump(exclude={"password", "rtsp_password"}), "has_password": bool(p.password)}
        for name, p in profiles.items()
    }
    return {
        "session": client.status_snapshot(),
        "profiles": safe_profiles,
    }


@app.post("/api/connect")
async def connect_camera(req: ConnectRequest) -> Dict[str, Any]:
    profiles = load_profiles()
    existing = profiles.get(req.profile_name)
    password = req.password or (existing.password if existing else None)
    profile = CameraProfile(
        name=req.profile_name,
        host=req.host,
        port=req.port,
        username=req.username,
        password=password,
    )
    if req.save_profile:
        save_profile(profile, save_password=req.save_password)
    try:
        info = await client.connect(profile, force_low_attempts=req.force_low_attempts)
        return {"ok": True, "device": info, "session": client.status_snapshot()}
    except CameraSafetyError as exc:
        raise HTTPException(status_code=403, detail=str(exc)) from exc
    except Exception as exc:
        raise HTTPException(status_code=502, detail=str(exc)) from exc


@app.post("/api/disconnect")
async def disconnect_camera() -> Dict[str, Any]:
    await client.disconnect()
    return {"ok": True, "session": client.status_snapshot()}


@app.post("/api/guard/unlock")
async def unlock_guard() -> Dict[str, Any]:
    client.guard.reset_manual_lock()
    return {"ok": True, "session": client.status_snapshot()}


@app.get("/api/refresh")
async def refresh_device() -> Dict[str, Any]:
    try:
        info = await client.refresh_state()
        return {"ok": True, "device": info}
    except CameraSafetyError as exc:
        raise HTTPException(status_code=403, detail=str(exc)) from exc
    except Exception as exc:
        raise HTTPException(status_code=502, detail=str(exc)) from exc


@app.get("/api/wifi/scan")
async def scan_wifi() -> Dict[str, Any]:
    try:
        networks = await client.wifi_scan()
        return {"ok": True, "networks": networks}
    except CameraSafetyError as exc:
        raise HTTPException(status_code=403, detail=str(exc)) from exc
    except Exception as exc:
        raise HTTPException(status_code=502, detail=str(exc)) from exc


@app.post("/api/wifi/join")
async def join_wifi(req: WifiJoinRequest) -> Dict[str, Any]:
    try:
        resp = await client.wifi_join(
            ssid=req.ssid,
            password=req.password,
            auth=req.auth,
            encryption=req.encryption,
            confirm_write=req.confirm_write,
        )
        return {"ok": True, "response": resp}
    except CameraSafetyError as exc:
        raise HTTPException(status_code=403, detail=str(exc)) from exc
    except Exception as exc:
        raise HTTPException(status_code=502, detail=str(exc)) from exc


@app.post("/api/raw")
async def send_raw_query(req: RawQueryRequest) -> Dict[str, Any]:
    try:
        result = await client.raw_query(req.payload, confirm_write=req.confirm_write)
        return {"ok": True, **result}
    except CameraSafetyError as exc:
        raise HTTPException(status_code=403, detail=str(exc)) from exc
    except Exception as exc:
        raise HTTPException(status_code=502, detail=str(exc)) from exc


@app.post("/api/feature")
async def set_feature(req: FeatureSetRequest) -> Dict[str, Any]:
    try:
        device = await client.set_feature(
            feature_id=req.feature_id,
            value=req.value,
            confirm_write=req.confirm_write,
        )
        return {"ok": True, "device": device}
    except CameraSafetyError as exc:
        raise HTTPException(status_code=403, detail=str(exc)) from exc
    except Exception as exc:
        raise HTTPException(status_code=502, detail=str(exc)) from exc


@app.post("/api/ptz")
async def trigger_ptz(req: PtzActionRequest) -> Dict[str, Any]:
    try:
        result = await client.ptz_action(action_id=req.action_id, confirm_write=req.confirm_write)
        return result
    except CameraSafetyError as exc:
        raise HTTPException(status_code=403, detail=str(exc)) from exc
    except Exception as exc:
        raise HTTPException(status_code=502, detail=str(exc)) from exc


@app.post("/api/rtsp-account")
async def set_rtsp_account(req: RtspAccountRequest) -> Dict[str, Any]:
    try:
        resp = await client.set_third_account(
            username=req.username,
            password=req.password,
            confirm_write=req.confirm_write,
        )
        return {"ok": True, "response": resp}
    except CameraSafetyError as exc:
        raise HTTPException(status_code=403, detail=str(exc)) from exc
    except Exception as exc:
        raise HTTPException(status_code=502, detail=str(exc)) from exc


@app.get("/api/logs")
async def get_logs(limit: int = 50) -> Dict[str, Any]:
    return {"logs": client.logger.recent(limit=limit)}


def _find_ffmpeg() -> Optional[str]:
    """Find ffmpeg in PATH or common Windows winget/install locations."""
    found = shutil.which("ffmpeg")
    if found:
        return found
    local_app = os.environ.get("LOCALAPPDATA")
    candidates = [Path(r"C:\ffmpeg\bin\ffmpeg.exe")]
    if local_app:
        candidates.append(Path(local_app) / "Microsoft" / "WinGet" / "Links" / "ffmpeg.exe")
        pkg_root = Path(local_app) / "Microsoft" / "WinGet" / "Packages"
        if pkg_root.exists():
            candidates.extend(pkg_root.glob("Gyan.FFmpeg*/*/bin/ffmpeg.exe"))
    for path in candidates:
        if path.is_file():
            return str(path)
    return None


@app.get("/api/video/mjpeg")
async def video_mjpeg(
    stream: str = Query(default="stream2", pattern="^stream[12]$"),
    rtsp_user: Optional[str] = Query(default=None),
    rtsp_pass: Optional[str] = Query(default=None),
) -> StreamingResponse:
    """Proxy camera RTSP stream to browser-friendly MJPEG using ffmpeg."""
    ffmpeg_bin = _find_ffmpeg()
    if not ffmpeg_bin:
        raise HTTPException(
            status_code=503,
            detail="Brak ffmpeg w PATH. Zainstaluj na Windows: winget install Gyan.FFmpeg",
        )
    if client.profile is None:
        raise HTTPException(status_code=400, detail="Najpierw połącz się z kamerą.")

    user = rtsp_user or client.profile.username
    password = rtsp_pass or client.profile.password or ""
    auth = f"{quote(user, safe='')}:{quote(password, safe='')}@" if password else ""
    rtsp_url = f"rtsp://{auth}{client.profile.host}:554/{stream}"

    # Log only sanitized URL without credentials
    client.logger.log("video_stream_start", {"host": client.profile.host, "stream": stream})

    proc = await asyncio.create_subprocess_exec(
        ffmpeg_bin,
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
        "-rtsp_transport",
        "tcp",
        "-i",
        rtsp_url,
        "-f",
        "mpjpeg",
        "-q:v",
        "5",
        "-r",
        "25",
        "pipe:1",
        stdout=asyncio.subprocess.PIPE,
        stderr=asyncio.subprocess.PIPE,
    )

    boundary = b"--ffmpeg"
    assert proc.stdout is not None
    assert proc.stderr is not None

    # Wait for the first JPEG frame before sending 200 OK so errors surface immediately
    buf = b""
    first_frame: Optional[bytes] = None
    try:
        async with asyncio.timeout(8.0):
            while True:
                chunk = await proc.stdout.read(8192)
                if not chunk:
                    break
                buf += chunk
                soi = buf.find(b"\xff\xd8")
                eoi = buf.find(b"\xff\xd9", soi + 2) if soi != -1 else -1
                if soi != -1 and eoi != -1:
                    first_frame = buf[soi : eoi + 2]
                    buf = buf[eoi + 2 :]
                    break
    except TimeoutError:
        if proc.returncode is None:
            proc.kill()
            await proc.wait()
        raise HTTPException(status_code=504, detail="Timeout podczas oczekiwania na klatkę RTSP z kamery.")

    if first_frame is None:
        err_raw = (await proc.stderr.read()).decode("utf-8", errors="replace").strip()
        err_clean = re.sub(r"rtsp://[^@]+@", "rtsp://***MASKED***@", err_raw)
        if proc.returncode is None:
            proc.kill()
            await proc.wait()
        client.logger.log("video_stream_error", {"stream": stream, "error": err_clean or "no frames"})
        raise HTTPException(
            status_code=502,
            detail=f"FFmpeg nie otrzymał obrazu RTSP ({err_clean or 'brak klatek / zły login lub hasło RTSP'}).",
        )

    def _wrap_jpeg(jpg: bytes) -> bytes:
        return (
            boundary
            + b"\r\nContent-Type: image/jpeg\r\nContent-Length: "
            + str(len(jpg)).encode("ascii")
            + b"\r\n\r\n"
            + jpg
            + b"\r\n"
        )

    async def frame_generator() -> AsyncIterator[bytes]:
        nonlocal buf
        assert proc.stdout is not None
        try:
            yield _wrap_jpeg(first_frame)
            while True:
                chunk = await proc.stdout.read(8192)
                if not chunk:
                    break
                buf += chunk
                while True:
                    soi = buf.find(b"\xff\xd8")
                    eoi = buf.find(b"\xff\xd9", soi + 2) if soi != -1 else -1
                    if soi == -1 or eoi == -1:
                        break
                    jpg = buf[soi : eoi + 2]
                    buf = buf[eoi + 2 :]
                    yield _wrap_jpeg(jpg)
        finally:
            if proc.returncode is None:
                proc.kill()
                await proc.wait()

    return StreamingResponse(
        frame_generator(),
        media_type="multipart/x-mixed-replace; boundary=ffmpeg",
    )
