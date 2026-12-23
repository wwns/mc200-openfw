"""Offline unit tests for max_time=10 session guard and request classification."""

import unittest

from app.safety import SessionGuard, classify_request


class TestSessionGuard(unittest.TestCase):
    def test_circuit_breaker_trips_on_first_auth_failure(self) -> None:
        guard = SessionGuard(max_time=10)
        ok, _ = guard.can_attempt_login()
        self.assertTrue(ok)

        guard.record_auth_failure("error -40401", remaining=9)
        ok_after, reason = guard.can_attempt_login()
        self.assertFalse(ok_after)
        self.assertIn("Blokada", reason)
        self.assertEqual(guard.remaining_time, 9)

    def test_low_attempts_threshold_requires_force(self) -> None:
        guard = SessionGuard(max_time=10, low_attempts_threshold=3)
        guard.record_handshake_counts(remaining=3, max_time=10)

        ok, _ = guard.can_attempt_login(force_low_attempts=False)
        self.assertFalse(ok)

        ok_forced, _ = guard.can_attempt_login(force_low_attempts=True)
        self.assertTrue(ok_forced)

    def test_single_reauth_only_after_valid_session(self) -> None:
        guard = SessionGuard()
        self.assertFalse(guard.can_single_reauth())

        guard.record_auth_success()
        self.assertTrue(guard.can_single_reauth())
        self.assertFalse(guard.can_single_reauth())


class TestRequestClassification(unittest.TestCase):
    def test_read_only_multiple_request(self) -> None:
        payload = {
            "method": "multipleRequest",
            "params": {
                "requests": [
                    {"method": "getDeviceInfo", "params": {}},
                    {"method": "getAppComponentList", "params": {}},
                ]
            },
        }
        risk, methods = classify_request(payload)
        self.assertEqual(risk, "read")
        self.assertEqual(methods, ["getDeviceInfo", "getAppComponentList"])

    def test_write_request_detected(self) -> None:
        payload = {
            "method": "multipleRequest",
            "params": {
                "requests": [
                    {"method": "getDeviceInfo", "params": {}},
                    {"method": "setLedStatus", "params": {"led": {"config": {"enabled": "off"}}}},
                ]
            },
        }
        risk, _ = classify_request(payload)
        self.assertEqual(risk, "write")

    def test_firmware_upgrade_is_blocked(self) -> None:
        payload = {"method": "startFirmwareUpgrade", "params": {}}
        risk, _ = classify_request(payload)
        self.assertEqual(risk, "blocked")

    def test_unknown_method_defaults_to_write(self) -> None:
        payload = {"method": "customUnknownOp", "params": {}}
        risk, _ = classify_request(payload)
        self.assertEqual(risk, "write")


if __name__ == "__main__":
    unittest.main()
