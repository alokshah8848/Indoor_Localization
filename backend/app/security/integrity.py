"""Telemetry integrity: HMAC signatures, replay protection, plausibility.

Tags sign the canonical string  "<tag>|<seq>|<A1>:<rssi>,<A2>:<rssi>,..."
(readings in the order they appear in the message, rssi as integer) with
HMAC-SHA256 using the tag's shared key. See firmware/src/tag/main.cpp.
"""
from __future__ import annotations

import hashlib
import hmac


def canonical(tag_id: str, seq: int, readings: list[dict]) -> str:
    body = ",".join(f"{r['a']}:{int(r['r'])}" for r in readings)
    return f"{tag_id}|{seq}|{body}"


def sign(key: str, msg: str) -> str:
    return hmac.new(key.encode(), msg.encode(), hashlib.sha256).hexdigest()


class ReplayGuard:
    """Rejects a sequence number that is not newer than the last accepted one.

    A tag reboot restarts seq at 0; the firmware sends boot=true on its first
    message so the guard can reset that tag instead of flagging it.
    """

    def __init__(self):
        self.last: dict[str, int] = {}

    def check(self, tag_id: str, seq: int, boot: bool = False) -> bool:
        if boot:
            self.last[tag_id] = seq
            return True
        prev = self.last.get(tag_id)
        if prev is not None and seq <= prev:
            return False
        self.last[tag_id] = seq
        return True


def verify(tag_id: str, msg: dict, keys: dict[str, str]) -> tuple[bool, str]:
    key = keys.get(tag_id)
    if not key:
        return False, "no key for tag"
    sig = msg.get("sig")
    if not sig:
        return False, "unsigned message"
    expected = sign(key, canonical(tag_id, int(msg["seq"]), msg["readings"]))
    if not hmac.compare_digest(expected, sig):
        return False, "bad signature"
    return True, "ok"


def implausible_speed(speed_mps: float | None, max_speed: float) -> bool:
    return speed_mps is not None and speed_mps > max_speed
