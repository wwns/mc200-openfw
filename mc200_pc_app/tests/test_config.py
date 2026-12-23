"""Offline unit tests for separate camera and RTSP password persistence in config.py."""

import tempfile
import unittest
from pathlib import Path

from app.config import CameraProfile, load_profiles, save_profile


class TestConfigProfiles(unittest.TestCase):
    def test_strips_passwords_unless_explicitly_saved(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            p_path = Path(tmpdir) / "profiles.json"
            prof = CameraProfile(
                name="default",
                host="192.168.1.100",
                username="admin",
                password="cam_secret_password",
                save_password=False,
                rtsp_username="mc200rtsp",
                rtsp_password="rtsp_secret_password",
                save_rtsp_password=True,
            )
            save_profile(prof, path=p_path)
            loaded = load_profiles(path=p_path)["default"]
            self.assertIsNone(loaded.password)
            self.assertFalse(loaded.save_password)
            self.assertEqual(loaded.rtsp_password, "rtsp_secret_password")
            self.assertTrue(loaded.save_rtsp_password)


if __name__ == "__main__":
    unittest.main()
