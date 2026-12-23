"""Singleton SmartCamDevice wrapper with stok session reuse and max_time=10 protection."""

from __future__ import annotations

import asyncio
import base64
import hashlib
import os
import ssl
import urllib.request
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Dict, List, Optional

from .config import CameraProfile, get_data_dir
from .logger import FrameLogger, mask_sensitive
from .safety import SessionGuard, classify_request


# Standard 1024-bit RSA public key used by TP-Link/Mercusys cameras for third_account ciphertext
TP_LINK_THIRD_ACCOUNT_PUBKEY = (
    b"-----BEGIN RSA PUBLIC KEY-----\n"
    b"MIGfMA0GCSqGSIb3DQEBAQUAA4GNADCBiQKBgQC4D6i0oD/Ga5qb//RfSe8MrPVI\n"
    b"rMIGecCxkcGWGj9kxxk74qQNq8XUuXoy2PczQ30BpiRHrlkbtBEPeWLpq85tfubT\n"
    b"UjhBz1NPNvWrC88uaYVGvzNpgzZOqDC35961uPTuvdUa8vztcUQjEZy16WbmetRj\n"
    b"URFIiWJgFCmemyYVbQIDAQAB\n"
    b"-----END RSA PUBLIC KEY-----"
)


class CameraSafetyError(RuntimeError):
    """Raised when a safety guard blocks a request or login attempt."""


class CameraClient:
    """Manages a single python-kasa SmartCamDevice session."""

    def __init__(self, log_dir: Optional[Path] = None) -> None:
        self.guard = SessionGuard()
        self.logger = FrameLogger(log_dir or (get_data_dir() / "logs"))
        self.device: Any = None
        self.profile: Optional[CameraProfile] = None
        self._lock = asyncio.Lock()

    @property
    def is_connected(self) -> bool:
        return self.device is not None and self.guard.ever_authenticated

    def status_snapshot(self) -> Dict[str, Any]:
        """Return current connection and safety guard state."""
        return {
            "connected": self.is_connected,
            "host": self.profile.host if self.profile else None,
            "port": self.profile.port if self.profile else None,
            "username": self.profile.username if self.profile else None,
            "guard": {
                "max_time": self.guard.max_time,
                "remaining_time": self.guard.remaining_time,
                "auth_locked": self.guard.auth_locked,
                "lock_reason": self.guard.lock_reason,
                "ever_authenticated": self.guard.ever_authenticated,
                "reauth_used": self.guard.reauth_used,
            },
        }

    def _build_kasa_device(self, profile: CameraProfile) -> Any:
        """Construct SmartCamDevice using python-kasa without hardcoded credentials."""
        from kasa import Credentials, DeviceConfig
        from kasa.device_factory import connect
        from kasa.deviceconfig import DeviceConnectionParameters, DeviceEncryptionType, DeviceFamily

        # Build config compatible with MER.IPCAMERA (encrypt_type=3 AES over HTTPS)
        config = DeviceConfig(
            host=profile.host,
            port_override=profile.port,
            credentials=Credentials(profile.username, profile.password or ""),
            connection_type=DeviceConnectionParameters(
                device_family=DeviceFamily.SmartIpCamera,
                encryption_type=DeviceEncryptionType.Aes,
                https=profile.use_https,
            ),
        )
        return connect(config=config)

    async def connect(self, profile: CameraProfile, force_low_attempts: bool = False) -> Dict[str, Any]:
        """Authenticate once and reuse the resulting stok session."""
        async with self._lock:
            allowed, reason = self.guard.can_attempt_login(force_low_attempts=force_low_attempts)
            if not allowed:
                raise CameraSafetyError(reason)

            if not profile.password:
                raise CameraSafetyError("Brak hasła w profilu połączenia.")

            if self.device is not None:
                await self._safe_disconnect()

            self.logger.log("connect_attempt", {"host": profile.host, "port": profile.port, "username": profile.username})
            try:
                dev = await self._build_kasa_device(profile)
                self.device = dev
                self.profile = profile
                self.guard.record_auth_success()
                info = self._extract_device_summary(dev)
                self.logger.log("connect_success", info)
                return info
            except Exception as exc:
                err_text = str(exc)
                is_auth_err = (
                    "Authentication" in type(exc).__name__
                    or "-40401" in err_text
                    or "-40413" in err_text
                    or "credentials" in err_text.lower()
                )
                if is_auth_err:
                    self.guard.record_auth_failure(err_text)
                self.logger.log("connect_error", {"error": err_text, "auth_error": is_auth_err})
                self.device = None
                raise

    async def _safe_disconnect(self) -> None:
        if self.device is not None:
            try:
                await self.device.disconnect()
            except Exception:
                pass
            self.device = None

    async def disconnect(self) -> None:
        """Close the active SmartCamDevice session."""
        async with self._lock:
            await self._safe_disconnect()
            self.logger.log("disconnect", {"host": self.profile.host if self.profile else None})

    async def refresh_state(self) -> Dict[str, Any]:
        """Call dev.update() reusing the existing stok session (no re-login)."""
        async with self._lock:
            if self.device is None:
                raise CameraSafetyError("Kamera nie jest połączona.")
            await self.device.update()
            summary = self._extract_device_summary(self.device)
            self.logger.log("update_read", summary)
            return summary

    async def wifi_scan(self) -> List[Dict[str, Any]]:
        """Scan 2.4 GHz Wi-Fi networks using existing session."""
        async with self._lock:
            if self.device is None:
                raise CameraSafetyError("Kamera nie jest połączona.")
            wifi_mod = self.device.modules.get("wifi")
            if wifi_mod is None:
                # Fallback to raw scanApList if module is not exposed
                resp = await self.device.protocol.query({"scanApList": {"get_ap_list": {}}})
                self.logger.log("wifi_scan_raw", resp)
                return resp.get("scanApList", {}).get("get_ap_list", {}).get("ap_list", [])

            networks = await wifi_mod.scan()
            serialized = [
                {
                    "ssid": str(getattr(n, "ssid", "") or ""),
                    "bssid": str(getattr(n, "bssid", "") or ""),
                    "rssi": mask_sensitive(getattr(n, "rssi", None)),
                    "auth": mask_sensitive(getattr(n, "auth", None)),
                    "encryption": mask_sensitive(getattr(n, "encryption", None)),
                    "key_type": mask_sensitive(getattr(n, "key_type", None)),
                    "cipher_type": mask_sensitive(getattr(n, "cipher_type", None)),
                }
                for n in networks
            ]
            self.logger.log("wifi_scan", {"count": len(serialized), "networks": serialized})
            return serialized

    async def wifi_join(
        self,
        ssid: str,
        password: str,
        auth: int = 4,
        encryption: int = 3,
        confirm_write: bool = False,
    ) -> Dict[str, Any]:
        """Join Wi-Fi network (write operation; requires explicit confirm_write=True)."""
        if not confirm_write:
            raise CameraSafetyError(
                "Operacja zapisu Wi-Fi (connectAp) wymaga jawnego potwierdzenia (confirm_write=True)."
            )
        async with self._lock:
            if self.device is None:
                raise CameraSafetyError("Kamera nie jest połączona.")
            # python-kasa SmartProtocol.query expects {method_name: params_dict}, not {"method": ..., "params": ...}
            kasa_payload = {
                "multipleRequest": {
                    "requests": [
                        {
                            "method": "connectAp",
                            "params": {
                                "onboarding": {
                                    "connect": {
                                        "ssid": ssid,
                                        "password": password,
                                        "auth": auth,
                                        "encryption": encryption,
                                    }
                                }
                            },
                        }
                    ]
                }
            }
            self.logger.log("wifi_join_request", kasa_payload)
            resp = await self.device.protocol.query(kasa_payload)
            self.logger.log("wifi_join_response", resp)
            return mask_sensitive(resp)

    async def raw_query(self, payload: Dict[str, Any], confirm_write: bool = False) -> Dict[str, Any]:
        """Execute a raw JSON request / multipleRequest via existing stok session."""
        risk, methods = classify_request(payload)
        if risk == "blocked":
            raise CameraSafetyError(
                f"Metoda zablokowana ze względów bezpieczeństwa: {', '.join(methods)}"
            )
        if risk == "write" and not confirm_write:
            raise CameraSafetyError(
                f"Żądanie zawiera operacje zapisu ({', '.join(methods)}). "
                "Zaznacz jawne potwierdzenie zapisu przed wysłaniem."
            )

        # Convert {"method": M, "params": P} to python-kasa's {M: P} format
        if "method" in payload and isinstance(payload.get("method"), str):
            kasa_payload = {payload["method"]: payload.get("params", {})}
        else:
            kasa_payload = payload

        async with self._lock:
            if self.device is None:
                raise CameraSafetyError("Kamera nie jest połączona.")
            self.logger.log("raw_request", {"risk": risk, "methods": methods, "payload": kasa_payload})
            resp = await self.device.protocol.query(kasa_payload)
            self.logger.log("raw_response", resp)
            return {
                "risk": risk,
                "methods": methods,
                "response": mask_sensitive(resp),
            }

    async def set_feature(self, feature_id: str, value: Any, confirm_write: bool = False) -> Dict[str, Any]:
        """Toggle a python-kasa feature (e.g. led, motion_detection, lens_mask) with write confirmation."""
        if not confirm_write:
            raise CameraSafetyError(
                f"Zmiana funkcji '{feature_id}' wymaga jawnego potwierdzenia (confirm_write=True)."
            )
        async with self._lock:
            if self.device is None:
                raise CameraSafetyError("Kamera nie jest połączona.")
            feat = self.device.features.get(feature_id)
            if feat is None:
                raise CameraSafetyError(f"Nieznana funkcja: {feature_id}")
            self.logger.log("set_feature_request", {"feature_id": feature_id, "value": value})
            if isinstance(value, bool) and hasattr(feat, "turn_on") and hasattr(feat, "turn_off"):
                await (feat.turn_on() if value else feat.turn_off())
            else:
                await feat.set_value(value)
            await self.device.update()
            summary = self._extract_device_summary(self.device)
            self.logger.log("set_feature_success", {"feature_id": feature_id})
            return summary

    async def ptz_action(self, action_id: str, confirm_write: bool = False) -> Dict[str, Any]:
        """Trigger a Pan/Tilt action (pan_left, pan_right, tilt_up, tilt_down) with write confirmation."""
        allowed_actions = {"pan_left", "pan_right", "tilt_up", "tilt_down"}
        if action_id not in allowed_actions:
            raise CameraSafetyError(f"Nieobsługiwana akcja PTZ: {action_id}")
        if not confirm_write:
            raise CameraSafetyError(
                f"Sterowanie PTZ ('{action_id}') wymaga jawnego potwierdzenia (confirm_write=True)."
            )
        async with self._lock:
            if self.device is None:
                raise CameraSafetyError("Kamera nie jest połączona.")
            feat = self.device.features.get(action_id)
            if feat is None:
                raise CameraSafetyError(f"Funkcja PTZ niedostępna: {action_id}")
            self.logger.log("ptz_action_request", {"action": action_id})
            await feat.set_value(True)
            return {"action": action_id, "ok": True}

    async def center_ptz(self, confirm_write: bool = False) -> Dict[str, Any]:
        """Center/calibrate PTZ head via manualCalibrate (from dsd_convert.json)."""
        payload = {"multipleRequest": {"requests": [{"method": "manualCalibrate", "params": {"motor": {"manual_cali": ""}}}]}}
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def set_third_account(self, username: str, password: str, confirm_write: bool = False) -> Dict[str, Any]:
        """Configure RTSP/ONVIF third_account using MD5 + RSA PKCS1v15 ciphertext."""
        if not confirm_write:
            raise CameraSafetyError(
                "Ustawienie konta RTSP (changeThirdAccount) wymaga jawnego potwierdzenia (confirm_write=True)."
            )
        if len(username) < 6 or len(password) < 6:
            raise CameraSafetyError("Login i hasło RTSP powinny mieć co najmniej 6 znaków.")

        from cryptography.hazmat.primitives.asymmetric import padding
        from cryptography.hazmat.primitives.serialization import load_pem_public_key

        pw_bytes = password.encode("utf-8")
        passwd_md5 = hashlib.md5(pw_bytes).hexdigest().upper()
        pub_key = load_pem_public_key(TP_LINK_THIRD_ACCOUNT_PUBKEY)
        ciphertext = base64.b64encode(pub_key.encrypt(pw_bytes, padding.PKCS1v15())).decode("ascii")

        kasa_payload = {
            "multipleRequest": {
                "requests": [
                    {
                        "method": "changeThirdAccount",
                        "params": {
                            "user_management": {
                                "change_third_account": {
                                    "secname": "third_account",
                                    "username": username,
                                    "passwd": passwd_md5,
                                    "old_passwd": "",
                                    "ciphertext": ciphertext,
                                }
                            }
                        },
                    }
                ]
            }
        }
        async with self._lock:
            if self.device is None:
                raise CameraSafetyError("Kamera nie jest połączona.")
            self.logger.log("set_third_account_request", {"username": username})
            resp = await self.device.protocol.query(kasa_payload)
            self.logger.log("set_third_account_response", resp)
            return mask_sensitive(resp)

    async def get_video_info(self) -> Dict[str, Any]:
        """Read current video config, capabilities, rotation, day/night mode, and light frequency."""
        payload = {
            "multipleRequest": {
                "requests": [
                    {"method": "getVideoConf", "params": {"video": {"name": ["main", "minor"]}}},
                    {"method": "getVideoCapability", "params": {"video_capability": {"name": ["main", "minor"]}}},
                    {"method": "getRotationStatus", "params": {"image": {"name": ["switch"]}}},
                    {"method": "getDayNightModeConfig", "params": {"image": {"name": ["common"]}}},
                    {"method": "getLightFrequencyInfo", "params": {"image": {"name": ["common"]}}},
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=False)

    async def set_video_fps(self, fps: int, confirm_write: bool = False) -> Dict[str, Any]:
        """Set frame rate (15/20/25 -> 65536 + fps) on main and minor streams."""
        if fps not in (15, 20, 25):
            raise CameraSafetyError("Dozwolone wartości FPS dla MC200: 15, 20, 25.")
        val = str(65536 + fps)
        payload = {
            "multipleRequest": {
                "requests": [
                    {"method": "setFrameRate", "params": {"video": {"main": {"frame_rate": val}, "minor": {"frame_rate": val}}}}
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def set_video_bitrate(self, bitrate: int, stream: str = "main", confirm_write: bool = False) -> Dict[str, Any]:
        """Set max bitrate (kbps) on main or minor stream."""
        payload = {
            "multipleRequest": {
                "requests": [
                    {"method": "setVideoMaxBitrate", "params": {"video": {stream: {"bitrate": str(bitrate)}}}}
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def set_video_encode(self, encode_type: str, stream: str = "main", confirm_write: bool = False) -> Dict[str, Any]:
        """Set H264 on main or minor stream."""
        if encode_type not in ("H264",):
            raise CameraSafetyError("Obsługiwany kodek dla MC200: H264.")
        payload = {
            "multipleRequest": {
                "requests": [
                    {"method": "setVideoEncodeType", "params": {"video": {stream: {"encode_type": encode_type}}}}
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def set_rotation(self, flip: bool, confirm_write: bool = False) -> Dict[str, Any]:
        """Enable or disable 180-degree image flip."""
        payload = {
            "multipleRequest": {
                "requests": [
                    {"method": "setRotationStatus", "params": {"image": {"switch": {"flip_type": "center" if flip else "off"}}}}
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def set_light_frequency(self, freq: str, confirm_write: bool = False) -> Dict[str, Any]:
        """Set power line frequency ('50' or '60' Hz)."""
        if freq not in ("50", "60"):
            raise CameraSafetyError("Dozwolona częstotliwość: '50' lub '60' Hz.")
        payload = {
            "multipleRequest": {
                "requests": [
                    {"method": "setLightFrequencyInfo", "params": {"image": {"common": {"light_freq_mode": freq}}}}
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def get_last_alarm(self) -> Dict[str, Any]:
        """Read last camera alarm/event (motion, person, baby cry)."""
        return await self.raw_query({"getLastAlarmInfo": {"system": {"name": ["last_alarm_info"]}}}, confirm_write=False)

    async def get_sd_and_record(self) -> Dict[str, Any]:
        """Read microSD card status (verified table: hd_info) and recording plan."""
        payload = {
            "multipleRequest": {
                "requests": [
                    {"method": "getSdCardStatus", "params": {"harddisk_manage": {"table": ["hd_info"]}}},
                    {"method": "getRecordPlan", "params": {"record_plan": {"name": ["chn1_channel"]}}},
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=False)

    async def format_sd_card(self, confirm_write: bool = False) -> Dict[str, Any]:
        """Format microSD card (verified: formatSdCard with format_hd='1')."""
        payload = {"formatSdCard": {"harddisk_manage": {"format_hd": "1"}}}
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def set_target_track(
        self,
        enabled: bool,
        track_mode: str = "pantilt",
        back_time: int = 30,
        confirm_write: bool = False,
    ) -> Dict[str, Any]:
        """Enable or disable automatic TargetTrack motion following (full target_track_info payload)."""
        payload = {
            "multipleRequest": {
                "requests": [
                    {
                        "method": "setTargetTrackConfig",
                        "params": {
                            "target_track": {
                                "target_track_info": {
                                    "enabled": "on" if enabled else "off",
                                    "track_mode": track_mode,
                                    "back_time": str(max(0, int(back_time))),
                                    "track_time": "0",
                                }
                            }
                        },
                    }
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def set_image_params(
        self,
        luma: int,
        contrast: int,
        saturation: int,
        sharpness: int,
        confirm_write: bool = False,
    ) -> Dict[str, Any]:
        """Set ISP image sliders (0..100) via live-verified setImageCommonConfig (image.common)."""
        clamp = lambda v: str(max(0, min(100, int(v))))
        payload = {
            "multipleRequest": {
                "requests": [
                    {
                        "method": "setImageCommonConfig",
                        "params": {
                            "image": {
                                "common": {
                                    "luma": clamp(luma),
                                    "contrast": clamp(contrast),
                                    "saturation": clamp(saturation),
                                    "sharpness": clamp(sharpness),
                                }
                            }
                        },
                    }
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def get_alert_and_detection(self) -> Dict[str, Any]:
        """Read alert config, alert schedule, and motion detection config."""
        payload = {
            "multipleRequest": {
                "requests": [
                    {"method": "getAlertConfig", "params": {"msg_alarm": {"name": ["chn1_msg_alarm_info"]}}},
                    {"method": "getAlertPlan", "params": {"msg_alarm_plan": {"name": ["chn1_msg_alarm_plan"]}}},
                    {"method": "getDetectionConfig", "params": {"motion_detection": {"name": ["motion_det"]}}},
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=False)

    async def set_alert_config(
        self,
        enabled: bool,
        sound_enabled: bool = True,
        light_enabled: bool = True,
        alarm_volume: str = "high",
        confirm_write: bool = False,
    ) -> Dict[str, Any]:
        """Enable/disable camera alert action (verified: setAlertConfig)."""
        payload = {
            "multipleRequest": {
                "requests": [
                    {
                        "method": "setAlertConfig",
                        "params": {
                            "msg_alarm": {
                                "chn1_msg_alarm_info": {
                                    "enabled": "on" if enabled else "off",
                                    "sound_alarm_enabled": "on" if sound_enabled else "off",
                                    "light_alarm_enabled": "on" if light_enabled else "off",
                                    "alarm_volume": alarm_volume,
                                }
                            }
                        },
                    }
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def set_alert_plan(
        self,
        enabled: bool,
        plan: str = "0000-2359,127",
        confirm_write: bool = False,
    ) -> Dict[str, Any]:
        """Enable/disable camera alert schedule (verified: setAlertPlan)."""
        payload = {
            "multipleRequest": {
                "requests": [
                    {
                        "method": "setAlertPlan",
                        "params": {
                            "msg_alarm_plan": {
                                "chn1_msg_alarm_plan": {
                                    "enabled": "on" if enabled else "off",
                                    "alarm_plan_1": plan if enabled else "0000-0000,127",
                                }
                            }
                        },
                    }
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def set_detection_config(
        self,
        enabled: bool,
        people_enabled: bool = True,
        sensitivity: str = "high",
        digital_sensitivity: int = 60,
        confirm_write: bool = False,
    ) -> Dict[str, Any]:
        """Configure motion detection and people_enabled (verified: setDetectionConfig)."""
        payload = {
            "multipleRequest": {
                "requests": [
                    {
                        "method": "setDetectionConfig",
                        "params": {
                            "motion_detection": {
                                "motion_det": {
                                    "enabled": "on" if enabled else "off",
                                    "people_enabled": "on" if people_enabled else "off",
                                    "sensitivity": sensitivity,
                                    "digital_sensitivity": str(max(0, min(100, int(digital_sensitivity)))),
                                }
                            }
                        },
                    }
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def set_record_plan(self, mode: str, confirm_write: bool = False) -> Dict[str, Any]:
        """Set microSD recording plan: 'off', 'event' (:2), or 'continuous' (:1) (verified: setRecordPlan)."""
        if mode not in ("off", "event", "continuous"):
            raise CameraSafetyError("Dozwolone tryby nagrywania: off, event, continuous.")
        enabled = "off" if mode == "off" else "on"
        slot = '["0000-2400:1"]' if mode == "continuous" else '["0000-2400:2"]'
        days = {d: slot for d in ("monday", "tuesday", "wednesday", "thursday", "friday", "saturday", "sunday")}
        days["enabled"] = enabled
        payload = {
            "multipleRequest": {
                "requests": [{"method": "setRecordPlan", "params": {"record_plan": {"chn1_channel": days}}}]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def verify_softap_offline(
        self,
        host: str = "192.168.191.1",
        username: str = "admin",
        candidate_password: str = "TPL075526460603",
    ) -> Dict[str, Any]:
        """Send a single handshake1 and verify device_confirm offline (0 wasted max_time attempts)."""
        import json as _json

        cnonce = os.urandom(8).hex().upper()
        body = _json.dumps(
            {
                "method": "login",
                "params": {"cnonce": cnonce, "encrypt_type": "3", "username": username},
            }
        ).encode("utf-8")

        def _probe() -> Dict[str, Any]:
            ctx = ssl.create_default_context()
            ctx.check_hostname = False
            ctx.verify_mode = ssl.CERT_NONE
            req = urllib.request.Request(
                f"https://{host}:443/",
                data=body,
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            with urllib.request.urlopen(req, timeout=5, context=ctx) as resp:
                raw = _json.loads(resp.read().decode("utf-8", errors="replace"))
            data = raw.get("result", {}).get("data", {})
            nonce = str(data.get("nonce", ""))
            dev_confirm = str(data.get("device_confirm", ""))
            pw_sha = hashlib.sha256(candidate_password.encode("utf-8")).hexdigest().upper()
            expected = hashlib.sha256((cnonce + pw_sha + nonce).encode("utf-8")).hexdigest().upper()
            matched = bool(nonce and dev_confirm and dev_confirm.upper().startswith(expected))
            return {
                "matched": matched,
                "time": data.get("time"),
                "max_time": data.get("max_time"),
                "error_code": raw.get("error_code"),
                "code": data.get("code"),
            }

        res = await asyncio.to_thread(_probe)
        self.logger.log("softap_offline_check", {"host": host, "matched": res["matched"], "time": res["time"], "max_time": res["max_time"]})
        return res

    async def set_timezone(
        self, zone_id: str, timezone_str: str, timing_mode: str = "manual", confirm_write: bool = False
    ) -> Dict[str, Any]:
        """Set camera timezone and timing mode (verified: setTimezone)."""
        payload = {
            "multipleRequest": {
                "requests": [
                    {
                        "method": "setTimezone",
                        "params": {
                            "system": {
                                "basic": {
                                    "timing_mode": timing_mode,
                                    "zone_id": zone_id,
                                    "timezone": timezone_str,
                                }
                            }
                        },
                    }
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def sync_time_onvif(
        self,
        rtsp_user: str,
        rtsp_pass: str,
        confirm_write: bool = False,
        target_utc: Optional[datetime] = None,
    ) -> Dict[str, Any]:
        """Sync camera UTC date/time via ONVIF SetSystemDateAndTime (port 2020)."""
        if not confirm_write:
            raise CameraSafetyError("Synchronizacja czasu ONVIF wymaga potwierdzenia.")
        if self.profile is None:
            raise CameraSafetyError("Najpierw połącz się z kamerą.")
        host = self.profile.host
        now_utc = target_utc.astimezone(timezone.utc) if target_utc is not None else datetime.now(timezone.utc)
        nonce_raw = os.urandom(16)
        nonce_b64 = base64.b64encode(nonce_raw).decode("ascii")
        created = now_utc.strftime("%Y-%m-%dT%H:%M:%SZ")
        digest_raw = hashlib.sha1(nonce_raw + created.encode("utf-8") + rtsp_pass.encode("utf-8")).digest()
        digest_b64 = base64.b64encode(digest_raw).decode("ascii")

        soap = (
            '<?xml version="1.0" encoding="UTF-8"?>'
            '<s:Envelope xmlns:s="http://www.w3.org/2003/05/soap-envelope" '
            'xmlns:wsse="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-secext-1.0.xsd" '
            'xmlns:wsu="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-utility-1.0.xsd" '
            'xmlns:tds="http://www.onvif.org/ver10/device/wsdl" '
            'xmlns:tt="http://www.onvif.org/ver10/schema">'
            "<s:Header>"
            '<wsse:Security s:mustUnderstand="1">'
            "<wsse:UsernameToken>"
            f"<wsse:Username>{rtsp_user}</wsse:Username>"
            '<wsse:Password Type="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-username-token-profile-1.0#PasswordDigest">'
            f"{digest_b64}</wsse:Password>"
            '<wsse:Nonce EncodingType="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-soap-message-security-1.0#Base64Binary">'
            f"{nonce_b64}</wsse:Nonce>"
            f"<wsu:Created>{created}</wsu:Created>"
            "</wsse:UsernameToken>"
            "</wsse:Security>"
            "</s:Header>"
            "<s:Body>"
            "<tds:SetSystemDateAndTime>"
            "<tds:DateTimeType>Manual</tds:DateTimeType>"
            "<tds:DaylightSavings>true</tds:DaylightSavings>"
            "<tds:UTCDateTime>"
            f"<tt:Time><tt:Hour>{now_utc.hour}</tt:Hour><tt:Minute>{now_utc.minute}</tt:Minute><tt:Second>{now_utc.second}</tt:Second></tt:Time>"
            f"<tt:Date><tt:Year>{now_utc.year}</tt:Year><tt:Month>{now_utc.month}</tt:Month><tt:Day>{now_utc.day}</tt:Day></tt:Date>"
            "</tds:UTCDateTime>"
            "</tds:SetSystemDateAndTime>"
            "</s:Body>"
            "</s:Envelope>"
        ).encode("utf-8")

        def _send() -> Dict[str, Any]:
            req = urllib.request.Request(
                f"http://{host}:2020/onvif/service",
                data=soap,
                headers={"Content-Type": "application/soap+xml; charset=utf-8"},
                method="POST",
            )
            with urllib.request.urlopen(req, timeout=8) as resp:
                body = resp.read().decode("utf-8", errors="replace")
                return {"status": resp.status, "ok": "SetSystemDateAndTimeResponse" in body, "body": body[:500]}

        result = await asyncio.to_thread(_send)
        self.logger.log("onvif_set_time", {"host": host, "utc": created, "ok": result["ok"], "status": result["status"]})
        return result

    async def reboot_camera(self, confirm_write: bool = False) -> Dict[str, Any]:
        """Reboot the camera (requires explicit write confirmation)."""
        payload = {"multipleRequest": {"requests": [{"method": "rebootDevice", "params": {"system": {"reboot": "null"}}}]}}
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def set_lens_mask(self, enabled: bool, confirm_write: bool = False) -> Dict[str, Any]:
        """Enable or disable Privacy Mode (LensMask)."""
        payload = {
            "multipleRequest": {
                "requests": [
                    {"method": "setLensMaskConfig", "params": {"lens_mask": {"lens_mask_info": {"enabled": "on" if enabled else "off"}}}}
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def set_day_night_mode(self, mode: str, confirm_write: bool = False) -> Dict[str, Any]:
        """Set Day/Night mode ('auto', 'on' for night/IR, 'off' for day)."""
        if mode not in ("auto", "on", "off"):
            raise CameraSafetyError("Dozwolone tryby dzień/noc: auto, on, off.")
        payload = {
            "multipleRequest": {
                "requests": [
                    {"method": "setDayNightModeConfig", "params": {"image": {"common": {"inf_type": mode}}}}
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def get_osd_and_audio(self) -> Dict[str, Any]:
        """Read OSD settings, audio volumes, PTZ presets, TargetTrack, timezone, and clock."""
        payload = {
            "multipleRequest": {
                "requests": [
                    {"method": "getOsd", "params": {"OSD": {"name": ["date", "week", "label_info_1"]}}},
                    {"method": "getAudioConfig", "params": {"audio_config": {"name": ["microphone", "speaker"]}}},
                    {"method": "getPresetConfig", "params": {"preset": {"name": ["preset"]}}},
                    {"method": "getLensMaskConfig", "params": {"lens_mask": {"name": ["lens_mask_info"]}}},
                    {"method": "getTargetTrackConfig", "params": {"target_track": {"name": ["target_track_info"]}}},
                    {"method": "getTimezone", "params": {"system": {"name": ["basic"]}}},
                    {"method": "getClockStatus", "params": {"system": {"name": ["clock_status"]}}},
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=False)

    async def set_osd_config(
        self,
        show_date: bool,
        show_week: bool,
        label_text: str,
        position: str = "top_left",
        confirm_write: bool = False,
    ) -> Dict[str, Any]:
        """Configure OSD date/week/label text with safe 0..10000 coordinates to prevent right-edge clipping."""
        pos_map = {
            "top_left": (300, 300, 300, 900, 300, 1500),
            "top_right": (5000, 300, 5000, 900, 5000, 1500),
            "bottom_left": (300, 7800, 300, 8400, 300, 9000),
            "bottom_right": (5000, 7800, 5000, 8400, 5000, 9000),
        }
        dx, dy, wx, wy, lx, ly = pos_map.get(position, pos_map["top_left"])
        osd_params: Dict[str, Any] = {
            "date": {
                "enabled": "on" if show_date else "off",
                "x_coor": str(dx),
                "y_coor": str(dy),
                "is_hour12": "off",
                "time_type": "0",
            },
            "week": {
                "enabled": "on" if show_week else "off",
                "x_coor": str(wx),
                "y_coor": str(wy),
                "is_hour12": "off",
                "time_type": "0",
            },
        }
        clean_label = label_text.strip()[:32]
        if clean_label:
            osd_params["label_info_1"] = {
                "enabled": "on",
                "text": clean_label,
                "x_coor": str(lx),
                "y_coor": str(ly),
                "link_chn_to_dev": "off",
                "align_type": "0",
            }
        else:
            osd_params["label_info_1"] = {"enabled": "off", "x_coor": str(lx), "y_coor": str(ly)}
        payload = {"multipleRequest": {"requests": [{"method": "setOsd", "params": {"OSD": osd_params}}]}}
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def set_manual_alarm(self, active: bool, confirm_write: bool = False) -> Dict[str, Any]:
        """Start or stop manual siren/alarm."""
        payload = {
            "multipleRequest": {
                "requests": [
                    {"method": "doManualAlarm", "params": {"msg_alarm": {"manual_alarm": {"action": "start" if active else "stop"}}}}
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def set_audio_volumes(self, mic_vol: int, spk_vol: int, confirm_write: bool = False) -> Dict[str, Any]:
        """Set microphone and speaker volume (0..100)."""
        mic_v = str(max(0, min(100, mic_vol)))
        spk_v = str(max(0, min(100, spk_vol)))
        payload = {
            "multipleRequest": {
                "requests": [
                    {"method": "setMicrophoneVolume", "params": {"audio_config": {"microphone": {"volume": mic_v}}}},
                    {"method": "setSpeakerVolume", "params": {"audio_config": {"speaker": {"volume": spk_v}}}},
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def save_ptz_preset(self, name: str, confirm_write: bool = False) -> Dict[str, Any]:
        """Save current PTZ position as a preset."""
        if not name.strip():
            raise CameraSafetyError("Podaj nazwę presetu PTZ.")
        payload = {
            "multipleRequest": {
                "requests": [
                    {"method": "addMotorPostion", "params": {"preset": {"set_preset": {"name": name.strip()[:32], "save_ptz": "1"}}}}
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def goto_ptz_preset(self, preset_id: str, confirm_write: bool = False) -> Dict[str, Any]:
        """Move PTZ head to saved preset ID."""
        payload = {
            "multipleRequest": {
                "requests": [
                    {"method": "motorMoveToPreset", "params": {"preset": {"goto_preset": {"id": str(preset_id)}}}}
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    async def delete_ptz_preset(self, preset_id: str, confirm_write: bool = False) -> Dict[str, Any]:
        """Delete saved PTZ preset by ID."""
        payload = {
            "multipleRequest": {
                "requests": [
                    {"method": "deletePreset", "params": {"preset": {"remove_preset": {"id": [str(preset_id)]}}}}
                ]
            }
        }
        return await self.raw_query(payload, confirm_write=confirm_write)

    @staticmethod
    def _extract_device_summary(dev: Any) -> Dict[str, Any]:
        """Extract safe read-only JSON-serializable summary from SmartCamDevice."""
        features = {}
        for feat_id, feat in getattr(dev, "features", {}).items():
            features[str(feat_id)] = {
                "name": str(getattr(feat, "name", feat_id)),
                "value": mask_sensitive(getattr(feat, "value", None)),
                "type": str(getattr(feat, "type", "")),
            }
        return {
            "alias": getattr(dev, "alias", None),
            "model": getattr(dev, "model", None),
            "device_id": getattr(dev, "device_id", None),
            "hw_info": mask_sensitive(getattr(dev, "hw_info", {})),
            "modules": [str(k) for k in getattr(dev, "modules", {}).keys()],
            "features": features,
        }
