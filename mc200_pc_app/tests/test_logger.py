"""Offline unit tests for sensitive field masking in FrameLogger."""

import tempfile
import unittest
from datetime import datetime, timezone
from enum import Enum
from pathlib import Path

from app.logger import FrameLogger, mask_sensitive


class _DummyEnum(Enum):
    ON = "on"


class TestFrameLogger(unittest.TestCase):
    def test_masks_nested_secrets_and_stok_urls(self) -> None:
        sample = {
            "url": "https://192.168.191.1/stok=SECRET_TOKEN_123/ds",
            "params": {
                "password": "my_secret_password",
                "cnonce": "0123456789ABCDEF",
                "device_confirm": "ABCDEF",
                "nested": [{"psk": "wifi_pass_123", "ssid": "HomeNet"}],
            },
        }
        masked = mask_sensitive(sample)
        self.assertEqual(masked["url"], "https://192.168.191.1/stok=***MASKED***/ds")
        self.assertEqual(masked["params"]["password"], "***MASKED***")
        self.assertEqual(masked["params"]["cnonce"], "***MASKED***")
        self.assertEqual(masked["params"]["device_confirm"], "***MASKED***")
        self.assertEqual(masked["params"]["nested"][0]["psk"], "***MASKED***")
        self.assertEqual(masked["params"]["nested"][0]["ssid"], "HomeNet")

    def test_writes_jsonl_to_disk(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            logger = FrameLogger(Path(tmpdir))
            entry = logger.log("test_event", {"password": "secret", "ok": True})
            self.assertEqual(entry["data"]["password"], "***MASKED***")
            files = list(Path(tmpdir).glob("session_*.jsonl"))
            self.assertEqual(len(files), 1)
            content = files[0].read_text(encoding="utf-8")
            self.assertNotIn("secret", content)
            self.assertIn("***MASKED***", content)

    def test_serializes_datetime_enum_and_bytes(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            logger = FrameLogger(Path(tmpdir))
            now = datetime(2026, 12, 18, 15, 0, 0, tzinfo=timezone.utc)
            entry = logger.log("device_summary", {"device_time": now, "state": _DummyEnum.ON, "raw": b"\x01\x02"})
            self.assertEqual(entry["data"]["device_time"], "2026-12-18T15:00:00+00:00")
            self.assertEqual(entry["data"]["state"], "on")
            self.assertEqual(entry["data"]["raw"], "<bytes:2>")


if __name__ == "__main__":
    unittest.main()
