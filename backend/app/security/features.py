"""Sliding-window features per source IP (proposal 3.5).

Every security event (Cowrie login, Suricata alert, decoy access, MQTT ACL denial)
is folded into a per-IP window. The feature vector feeds the risk model.
"""
from __future__ import annotations

import time
from collections import defaultdict, deque
from dataclasses import dataclass

FEATURES = [
    "failed_logins", "success_logins", "commands", "distinct_dst_ports", "conn_count",
    "decoy_hits", "mqtt_denied", "honeytoken_used", "ids_max_severity", "ids_alerts",
]


@dataclass
class Ev:
    ts: float
    kind: str
    port: int | None = None
    severity: int = 0


class FeatureWindow:
    def __init__(self, window_s: float = 60):
        self.window_s = window_s
        self.events: dict[str, deque[Ev]] = defaultdict(deque)

    def add(self, ip: str, kind: str, port: int | None = None, severity: int = 0,
            ts: float | None = None) -> None:
        self.events[ip].append(Ev(ts or time.time(), kind, port, severity))

    def _trim(self, ip: str, now: float) -> deque[Ev]:
        q = self.events[ip]
        while q and now - q[0].ts > self.window_s:
            q.popleft()
        return q

    def vector(self, ip: str, now: float | None = None) -> dict[str, float]:
        q = self._trim(ip, now or time.time())
        f = dict.fromkeys(FEATURES, 0.0)
        ports = set()
        for e in q:
            if e.kind == "login_failed":
                f["failed_logins"] += 1
            elif e.kind == "login_success":
                f["success_logins"] += 1
            elif e.kind == "command":
                f["commands"] += 1
            elif e.kind == "connect":
                f["conn_count"] += 1
            elif e.kind == "decoy_access":
                f["decoy_hits"] += 1
            elif e.kind == "mqtt_denied":
                f["mqtt_denied"] += 1
            elif e.kind == "honeytoken":
                f["honeytoken_used"] += 1
            elif e.kind == "ids_alert":
                f["ids_alerts"] += 1
                # Suricata severity: 1 = high, 3 = low. Store as 3 = high.
                f["ids_max_severity"] = max(f["ids_max_severity"], 4 - e.severity if e.severity else 0)
            if e.port:
                ports.add(e.port)
        f["distinct_dst_ports"] = float(len(ports))
        return f
