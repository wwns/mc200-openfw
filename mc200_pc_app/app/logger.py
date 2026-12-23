"""JSON frame logger with automatic masking of passwords, stok, and Wi-Fi keys."""

from __future__ import annotations

import json
import re
from collections import deque
from datetime import date, datetime, timezone
from enum import Enum
from pathlib import Path
from typing import Any, Deque, Dict, List

SENSITIVE_KEYS = {
    "password",
    "passwd",
    "pwd",
    "new_passwd",
    "old_passwd",
    "stok",
    "cnonce",
    "nonce",
    "device_confirm",
    "ciphertext",
    "key",
    "psk",
    "wep_key",
    "token",
    "secret",
}

STOK_URL_RE = re.compile(r"(stok=)[^/\s\"'&]+", re.IGNORECASE)


def mask_sensitive(obj: Any) -> Any:
    """Recursively mask sensitive fields and stok tokens in logs."""
    if isinstance(obj, dict):
        masked: Dict[str, Any] = {}
        for k, v in obj.items():
            if str(k).lower() in SENSITIVE_KEYS:
                masked[k] = "***MASKED***"
            else:
                masked[k] = mask_sensitive(v)
        return masked
    if isinstance(obj, (list, tuple, set)):
        return [mask_sensitive(item) for item in obj]
    if isinstance(obj, (datetime, date)):
        return obj.isoformat()
    if isinstance(obj, Enum):
        return mask_sensitive(obj.value)
    if isinstance(obj, bytes):
        return f"<bytes:{len(obj)}>"
    if isinstance(obj, str):
        return STOK_URL_RE.sub(r"\1***MASKED***", obj)
    if isinstance(obj, (int, float, bool)) or obj is None:
        return obj
    return str(obj)


class FrameLogger:
    """Writes masked JSONL entries to disk and keeps recent frames in memory."""

    def __init__(self, log_dir: Path, max_memory: int = 200) -> None:
        self.log_dir = log_dir
        self.log_dir.mkdir(parents=True, exist_ok=True)
        self._recent: Deque[Dict[str, Any]] = deque(maxlen=max_memory)

    def log(self, event: str, payload: Any) -> Dict[str, Any]:
        """Mask payload, append to in-memory buffer and daily JSONL log file."""
        entry = {
            "ts": datetime.now(timezone.utc).isoformat(),
            "event": event,
            "data": mask_sensitive(payload),
        }
        self._recent.appendleft(entry)
        day_str = datetime.now(timezone.utc).strftime("%Y%m%d")
        log_file = self.log_dir / f"session_{day_str}.jsonl"
        with log_file.open("a", encoding="utf-8") as fh:
            fh.write(json.dumps(entry, ensure_ascii=False, default=str) + "\n")
        return entry

    def recent(self, limit: int = 50) -> List[Dict[str, Any]]:
        """Return most recent masked log entries."""
        return list(self._recent)[:limit]
