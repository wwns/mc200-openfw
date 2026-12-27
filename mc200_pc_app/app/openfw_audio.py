"""Lightweight RTSP/RTP PCMA (G.711 A-law 8kHz mono) audio receiver and Windows waveOut player."""

from __future__ import annotations

import array
import ctypes
import re
import socket
import struct
import sys
import threading
import time
from typing import Callable, Optional


def _build_alaw_lut() -> bytes:
    """Build 256-entry G.711 A-law -> signed 16-bit PCM little-endian lookup table."""
    lut = array.array("h", [0] * 256)
    for a_val in range(256):
        v = a_val ^ 0x55
        t = (v & 0x0F) << 4
        seg = (v & 0x70) >> 4
        if seg == 0:
            t += 8
        elif seg == 1:
            t += 0x108
        else:
            t += 0x108
            t <<= seg - 1
        lut[a_val] = t if (v & 0x80) else -t
    return lut.tobytes()


_ALAW_LUT = _build_alaw_lut()


def decode_pcma_to_pcm16(payload: bytes) -> bytes:
    """Decode G.711 A-law bytes into 16-bit signed little-endian PCM."""
    out = bytearray(len(payload) * 2)
    lut = _ALAW_LUT
    for i, b in enumerate(payload):
        j = b * 2
        k = i * 2
        out[k] = lut[j]
        out[k + 1] = lut[j + 1]
    return bytes(out)


class _WaveOutPlayer:
    """Minimal Windows winmm.dll waveOut 8kHz 16-bit mono PCM streamer."""

    def __init__(self) -> None:
        self._handle = ctypes.c_void_p()
        self._winmm = getattr(ctypes, "windll", None).winmm if sys.platform == "win32" else None
        self._opened = False
        self._lock = threading.Lock()
        self._pending: list[tuple[ctypes.Array[ctypes.c_char], ctypes.Structure]] = []

    def open(self) -> bool:
        if self._winmm is None:
            return False
        with self._lock:
            if self._opened:
                return True

            class WAVEFORMATEX(ctypes.Structure):
                _fields_ = [
                    ("wFormatTag", ctypes.c_uint16),
                    ("nChannels", ctypes.c_uint16),
                    ("nSamplesPerSec", ctypes.c_uint32),
                    ("nAvgBytesPerSec", ctypes.c_uint32),
                    ("nBlockAlign", ctypes.c_uint16),
                    ("wBitsPerSample", ctypes.c_uint16),
                    ("cbSize", ctypes.c_uint16),
                ]

            fmt = WAVEFORMATEX(1, 1, 8000, 16000, 2, 16, 0)
            rc = self._winmm.waveOutOpen(ctypes.byref(self._handle), 0xFFFFFFFF, ctypes.byref(fmt), 0, 0, 0)
            self._opened = rc == 0
            return self._opened

    def set_volume(self, pct: int) -> None:
        if self._winmm is None or not self._opened:
            return
        v = max(0, min(100, int(pct)))
        w = int((v / 100.0) * 0xFFFF)
        self._winmm.waveOutSetVolume(self._handle, (w << 16) | w)

    def write(self, pcm16: bytes) -> None:
        if not pcm16 or self._winmm is None or not self._opened:
            return

        class WAVEHDR(ctypes.Structure):
            _fields_ = [
                ("lpData", ctypes.c_char_p),
                ("dwBufferLength", ctypes.c_uint32),
                ("dwBytesRecorded", ctypes.c_uint32),
                ("dwUser", ctypes.c_size_t),
                ("dwFlags", ctypes.c_uint32),
                ("dwLoops", ctypes.c_uint32),
                ("lpNext", ctypes.c_void_p),
                ("reserved", ctypes.c_size_t),
            ]

        buf = ctypes.create_string_buffer(pcm16, len(pcm16))
        hdr = WAVEHDR()
        hdr.lpData = ctypes.cast(buf, ctypes.c_char_p)
        hdr.dwBufferLength = len(pcm16)
        with self._lock:
            self._reclaim_done_locked()
            if self._winmm.waveOutPrepareHeader(self._handle, ctypes.byref(hdr), ctypes.sizeof(hdr)) != 0:
                return
            if self._winmm.waveOutWrite(self._handle, ctypes.byref(hdr), ctypes.sizeof(hdr)) != 0:
                self._winmm.waveOutUnprepareHeader(self._handle, ctypes.byref(hdr), ctypes.sizeof(hdr))
                return
            self._pending.append((buf, hdr))

    def _reclaim_done_locked(self) -> None:
        keep = []
        for buf, hdr in self._pending:
            if hdr.dwFlags & 0x00000001:  # WHDR_DONE
                self._winmm.waveOutUnprepareHeader(self._handle, ctypes.byref(hdr), ctypes.sizeof(hdr))
            else:
                keep.append((buf, hdr))
        self._pending = keep

    def close(self) -> None:
        if self._winmm is None:
            return
        with self._lock:
            if self._opened:
                self._winmm.waveOutReset(self._handle)
                self._reclaim_done_locked()
                self._winmm.waveOutClose(self._handle)
                self._opened = False
                self._pending.clear()


class RtspPcmaAudioClient:
    """Connects to rtsp://<host>:554/ch0 over interleaved TCP and plays the PCMA track."""

    def __init__(self, host: str, port: int = 554, path: str = "/ch0") -> None:
        self.host = host.strip()
        self.port = int(port)
        self.path = path
        self.muted = False
        self.volume = 85
        self._stop = threading.Event()
        self._thread: Optional[threading.Thread] = None
        self._player = _WaveOutPlayer()

    def set_volume(self, pct: int) -> None:
        self.volume = max(0, min(100, int(pct)))
        self._player.set_volume(0 if self.muted else self.volume)

    def set_muted(self, muted: bool) -> None:
        self.muted = bool(muted)
        self._player.set_volume(0 if self.muted else self.volume)

    def start(self, on_status: Optional[Callable[[str], None]] = None) -> None:
        self.stop()
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, args=(self._stop, on_status), daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self._stop.set()
        self._player.close()

    def _run(self, stop: threading.Event, on_status: Optional[Callable[[str], None]]) -> None:
        sock: Optional[socket.socket] = None
        try:
            url = f"rtsp://{self.host}:{self.port}{self.path}"
            sock = socket.create_connection((self.host, self.port), timeout=5.0)
            sock.settimeout(3.0)
            cseq = 1

            def req(method: str, target: str, extra: str = "") -> tuple[int, str, bytes]:
                nonlocal cseq
                msg = f"{method} {target} RTSP/1.0\r\nCSeq: {cseq}\r\nUser-Agent: OpenFW-PC/1.0\r\n{extra}\r\n"
                cseq += 1
                sock.sendall(msg.encode("ascii"))
                buf = bytearray()
                while b"\r\n\r\n" not in buf:
                    chunk = sock.recv(4096)
                    if not chunk:
                        raise ConnectionError("RTSP EOF")
                    buf.extend(chunk)
                hdr_end = buf.find(b"\r\n\r\n") + 4
                hdr = buf[:hdr_end].decode("latin1", errors="replace")
                rest = bytes(buf[hdr_end:])
                m_cl = re.search(r"Content-Length:\s*(\d+)", hdr, re.I)
                cl = int(m_cl.group(1)) if m_cl else 0
                while len(rest) < cl:
                    chunk = sock.recv(4096)
                    if not chunk:
                        break
                    rest += chunk
                code_m = re.match(r"RTSP/\d\.\d\s+(\d+)", hdr)
                return (int(code_m.group(1)) if code_m else 0), hdr, rest[:cl]

            code, _, sdp_bytes = req("DESCRIBE", url, "Accept: application/sdp\r\n")
            if code != 200:
                raise RuntimeError(f"DESCRIBE {code}")
            sdp = sdp_bytes.decode("latin1", errors="replace")
            audio_ctrl = self._extract_audio_control(sdp, url)
            if not audio_ctrl:
                raise RuntimeError("Brak ścieżki audio PCMA w SDP")

            code, hdr, _ = req("SETUP", audio_ctrl, "Transport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n")
            if code != 200:
                raise RuntimeError(f"SETUP {code}")
            sess_m = re.search(r"Session:\s*([^;\r\n]+)", hdr, re.I)
            sess_hdr = f"Session: {sess_m.group(1).strip()}\r\n" if sess_m else ""

            code, _, _ = req("PLAY", url, sess_hdr + "Range: npt=0.000-\r\n")
            if code != 200:
                raise RuntimeError(f"PLAY {code}")

            self._player.open()
            self._player.set_volume(0 if self.muted else self.volume)
            if on_status:
                on_status("Audio RTSP: aktywne (PCMA 8 kHz)")

            buf = bytearray()
            last_ka = time.monotonic()
            while not stop.is_set():
                try:
                    chunk = sock.recv(4096)
                except socket.timeout:
                    if time.monotonic() - last_ka > 20.0:
                        sock.sendall(f"GET_PARAMETER {url} RTSP/1.0\r\nCSeq: {cseq}\r\n{sess_hdr}\r\n".encode("ascii"))
                        cseq += 1
                        last_ka = time.monotonic()
                    continue
                if not chunk:
                    break
                buf.extend(chunk)
                while len(buf) >= 4:
                    if buf[0] != 0x24:  # '$' interleaved frame
                        idx = buf.find(b"$")
                        if idx < 0:
                            buf.clear()
                            break
                        del buf[:idx]
                        if len(buf) < 4:
                            break
                    ch = buf[1]
                    plen = struct.unpack(">H", buf[2:4])[0]
                    if len(buf) < 4 + plen:
                        break
                    pkt = bytes(buf[4 : 4 + plen])
                    del buf[: 4 + plen]
                    if ch == 0 and len(pkt) > 12 and not self.muted:
                        cc = pkt[0] & 0x0F
                        ext = 4 + (struct.unpack(">H", pkt[14 + cc * 4 : 16 + cc * 4])[0] * 4 if (pkt[0] & 0x10 and len(pkt) >= 16 + cc * 4) else 0) if (pkt[0] & 0x10) else 0
                        hdr_len = 12 + cc * 4 + ext
                        if hdr_len < len(pkt):
                            self._player.write(decode_pcma_to_pcm16(pkt[hdr_len:]))
        except Exception as exc:
            if on_status and not stop.is_set():
                on_status(f"Audio RTSP: {exc}")
        finally:
            self._player.close()
            if sock is not None:
                try:
                    sock.close()
                except Exception:
                    pass

    @staticmethod
    def _extract_audio_control(sdp: str, base_url: str) -> Optional[str]:
        in_audio = False
        for line in sdp.splitlines():
            s = line.strip()
            if s.startswith("m="):
                in_audio = s.lower().startswith("m=audio")
            elif in_audio and s.startswith("a=control:"):
                ctrl = s.split(":", 1)[1].strip()
                if ctrl.startswith("rtsp://"):
                    return ctrl
                return base_url.rstrip("/") + "/" + ctrl.lstrip("/")
        return None
