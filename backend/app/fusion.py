"""Hybrid fusion rules: the part that joins active, passive and network sensing.

* Untagged motion   -> CSI/PIR sees motion in a zone with no registered tag  = physical intrusion
* Man-down          -> a tag has not moved for N seconds                      = safety alert
* Geofence          -> a tag enters a marked danger zone                      = safety alert
"""
from __future__ import annotations

import time
from dataclasses import dataclass, field


@dataclass
class ZoneMotion:
    since: float
    alerted: bool = False


@dataclass
class FusionState:
    motion: dict[str, ZoneMotion] = field(default_factory=dict)


class Fusion:
    def __init__(self, grace_s: float = 5.0):
        self.grace_s = grace_s
        self.state = FusionState()

    def on_presence(self, zone: str, state: str, tags_in_zone: list[str],
                    now: float | None = None) -> dict | None:
        """Returns an alert dict when motion has persisted with no tag in the zone."""
        now = now or time.time()
        if state != "moving" or tags_in_zone:
            self.state.motion.pop(zone, None)
            return None
        zm = self.state.motion.setdefault(zone, ZoneMotion(since=now))
        if not zm.alerted and now - zm.since >= self.grace_s:
            zm.alerted = True
            return {"level": "high", "category": "physical",
                    "title": f"Untagged movement in {zone}",
                    "detail": "Passive sensing detects a person but no registered tag is in this zone.",
                    "subject": zone}
        return None
