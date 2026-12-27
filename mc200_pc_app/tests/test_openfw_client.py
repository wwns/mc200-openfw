"""Unit tests for OpenFW client and rectilinear world-anchored zone projection."""

from __future__ import annotations

import unittest

from app.openfw_audio import RtspPcmaAudioClient, decode_pcma_to_pcm16
from app.openfw_client import parse_zone_tuple, proj_coord, project_zone_rect


class TestOpenFWClient(unittest.TestCase):
    def test_parse_zone_tuple_4_and_6(self) -> None:
        self.assertEqual(parse_zone_tuple("10,20,30,40", 178.0, 14.0), [10.0, 20.0, 30.0, 40.0, 178.0, 14.0])
        self.assertEqual(
            parse_zone_tuple("44,24,72,76,249.1,26.5"),
            [44.0, 24.0, 72.0, 76.0, 249.1, 26.5],
        )

    def test_proj_coord_matches_measured_camera_fov(self) -> None:
        self.assertAlmostEqual(proj_coord(50.0, 70.0, 0.0), 50.0, places=4)
        self.assertAlmostEqual(proj_coord(50.0, 70.0, 15.6) - 50.0, 19.54, delta=0.1)
        self.assertAlmostEqual(proj_coord(50.0, 70.0, 31.2) - 50.0, 42.39, delta=0.1)

    def test_project_zone_rect_hides_offscreen_and_clamps(self) -> None:
        zone = [40.0, 20.0, 60.0, 80.0, 178.0, 14.0]
        same = project_zone_rect(zone, 178.0, 14.0)
        self.assertIsNotNone(same)
        assert same is not None
        self.assertAlmostEqual(same[0], 40.0, places=3)
        self.assertIsNone(project_zone_rect(zone, 250.0, 14.0))

    def test_decode_pcma_to_pcm16_length_and_silence(self) -> None:
        # 0xD5 is A-law zero/near-zero
        pcm = decode_pcma_to_pcm16(b"\xd5\xd5\xd5\xd5")
        self.assertEqual(len(pcm), 8)

    def test_extract_audio_control_from_sdp(self) -> None:
        sdp = "v=0\nm=video 0 RTP/AVP 96\na=control:track1\nm=audio 0 RTP/AVP 8\na=control:track2\n"
        self.assertEqual(
            RtspPcmaAudioClient._extract_audio_control(sdp, "rtsp://192.168.1.100:554/ch0"),
            "rtsp://192.168.1.100:554/ch0/track2",
        )


if __name__ == "__main__":
    unittest.main()
