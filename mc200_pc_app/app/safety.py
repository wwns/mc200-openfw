"""Safety guards: max_time=10 auth circuit-breaker and read/write/blocked classification."""

from __future__ import annotations

from dataclasses import dataclass
from typing import Any, Dict, List, Literal, Optional, Tuple

RequestRisk = Literal["read", "write", "blocked"]

# Methods blocked by default to prevent bricking or unintended device state loss.
BLOCKED_KEYWORDS = (
    "firmware",
    "upgrade",
    "fw_upgrade",
    "factory_reset",
    "reset_all",
)

# Prefixes/keywords known to mutate device state.
WRITE_PREFIXES = (
    "set",
    "add",
    "del",
    "delete",
    "remove",
    "change",
    "modify",
    "reset",
    "connect",
    "disconnect",
    "motor",
    "ptz",
    "move",
    "stop",
    "format",
    "calibrate",
    "reboot",
    "unpair",
    "bind",
    "unbind",
    "start",
    "do",
)

READ_PREFIXES = (
    "get",
    "scan",
    "check",
    "is",
    "list",
)


@dataclass
class SessionGuard:
    """Protects the camera against max_time=10 auth lockout."""

    max_time: int = 10
    remaining_time: Optional[int] = None
    low_attempts_threshold: int = 3
    auth_locked: bool = False
    lock_reason: Optional[str] = None
    ever_authenticated: bool = False
    reauth_used: bool = False

    def can_attempt_login(self, force_low_attempts: bool = False) -> Tuple[bool, str]:
        """Check whether a login/handshake attempt is safe to proceed."""
        if self.auth_locked:
            return False, self.lock_reason or (
                "Autoryzacja zablokowana po poprzednim błędzie hasła. "
                "Zweryfikuj hasło i odblokuj ręcznie."
            )
        if (
            self.remaining_time is not None
            and self.remaining_time <= self.low_attempts_threshold
            and not force_low_attempts
        ):
            return False, (
                f"Pozostało tylko {self.remaining_time}/{self.max_time} prób logowania. "
                "Wymagane ręczne potwierdzenie przed kolejną próbą."
            )
        return True, "OK"

    def record_handshake_counts(self, remaining: Optional[int], max_time: Optional[int]) -> None:
        """Update observed attempt counters from handshake1 response."""
        if max_time is not None:
            self.max_time = max_time
        if remaining is not None:
            self.remaining_time = remaining

    def record_auth_success(self) -> None:
        """Reset lock state after a successful handshake2."""
        self.auth_locked = False
        self.lock_reason = None
        self.ever_authenticated = True
        self.reauth_used = False

    def record_auth_failure(self, reason: str, remaining: Optional[int] = None) -> None:
        """Trip circuit-breaker immediately on first auth failure (no auto-retry)."""
        if remaining is not None:
            self.remaining_time = remaining
        self.auth_locked = True
        self.ever_authenticated = False
        self.lock_reason = f"Blokada bezpieczeństwa (stop po błędzie auth): {reason}"

    def reset_manual_lock(self) -> None:
        """Allow user to clear the lock after verifying credentials."""
        self.auth_locked = False
        self.lock_reason = None
        self.reauth_used = False

    def can_single_reauth(self) -> bool:
        """Allow at most one automatic stok refresh if session was previously valid."""
        if self.auth_locked or not self.ever_authenticated or self.reauth_used:
            return False
        self.reauth_used = True
        return True


def _classify_method_name(method: str) -> RequestRisk:
    lowered = method.strip().lower()
    if any(kw in lowered for kw in BLOCKED_KEYWORDS):
        return "blocked"
    if lowered.startswith(READ_PREFIXES):
        return "read"
    if lowered.startswith(WRITE_PREFIXES):
        return "write"
    # Safe default: unknown methods require explicit write confirmation.
    return "write"


def extract_methods(payload: Dict[str, Any]) -> List[str]:
    """Extract all method names from {"method": ...} or python-kasa {method: params}."""
    if "method" in payload and isinstance(payload.get("method"), str):
        method = payload["method"].strip()
        if method != "multipleRequest":
            return [method] if method else []
        params = payload.get("params", {})
    elif len(payload) == 1:
        method = str(next(iter(payload.keys()))).strip()
        if method != "multipleRequest":
            return [method] if method else []
        params = payload[method] if isinstance(payload[method], dict) else {}
    else:
        return [str(k).strip() for k in payload.keys()]

    methods: List[str] = []
    requests = params.get("requests", []) if isinstance(params, dict) else []
    if isinstance(requests, list):
        for item in requests:
            if isinstance(item, dict) and item.get("method"):
                methods.append(str(item["method"]).strip())
    return methods


def classify_request(payload: Dict[str, Any]) -> Tuple[RequestRisk, List[str]]:
    """Classify a raw JSON payload as read, write, or blocked."""
    methods = extract_methods(payload)
    if not methods:
        return "write", []

    risks = [_classify_method_name(m) for m in methods]
    if "blocked" in risks:
        return "blocked", methods
    if "write" in risks:
        return "write", methods
    return "read", methods
