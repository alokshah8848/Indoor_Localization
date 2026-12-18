"""Per-tag localization pipeline: filter -> distance -> position -> zone."""
from __future__ import annotations

import time
from collections import deque
from dataclasses import dataclass, field
from pathlib import Path

from ..config import ROOT, site
from .filters import Kalman1D
from .trilateration import geofences_hit, multilaterate, rssi_to_distance, zone_of


@dataclass
class TagState:
    filters: dict[str, Kalman1D] = field(default_factory=dict)
    last_xy: tuple[float, float] | None = None
    last_ts: float | None = None
    zone: str | None = None
    last_motion_ts: float = field(default_factory=time.time)
    history: deque = field(default_factory=lambda: deque(maxlen=64))   # (ts, x, y)


SPEED_BASELINE_S = 2.0   # measure speed over >= 2 s so RSSI jitter is not read as running


@dataclass
class Estimate:
    tag_id: str
    x: float
    y: float
    zone: str | None
    method: str
    anchors_used: int
    filtered: dict[str, float]
    geofences: list[str]
    speed_mps: float | None


class LocalizationEngine:
    def __init__(self, cfg: dict | None = None):
        self.cfg = cfg or site()
        self.loc = self.cfg["localization"]
        self.anchors = self.cfg["anchors"]
        self.zones = self.cfg["zones"]
        self.bounds = (self.cfg["site"]["width_m"], self.cfg["site"]["height_m"])
        self.tags: dict[str, TagState] = {}
        self.model = self._load_model()

    def _load_model(self):
        path = Path(self.loc.get("fingerprint_model") or "")
        if not path.is_absolute():
            path = ROOT / path
        if path.is_file():
            import joblib
            return joblib.load(path)       # dict(model=..., anchors=[...])
        return None

    def update(self, tag_id: str, readings: dict[str, float], ts: float | None = None) -> Estimate | None:
        ts = ts or time.time()
        st = self.tags.setdefault(tag_id, TagState())
        filtered = {}
        for aid, rssi in readings.items():
            if aid not in self.anchors:
                continue
            f = st.filters.setdefault(aid, Kalman1D(self.loc["kalman_q"], self.loc["kalman_r"]))
            filtered[aid] = f.update(rssi)

        if len(filtered) < self.loc["min_anchors"]:
            return None

        # Use the strongest anchors; far anchors add more noise than information.
        best = sorted(filtered.items(), key=lambda kv: kv[1], reverse=True)[:5]
        pts = [(self.anchors[a]["x"], self.anchors[a]["y"]) for a, _ in best]
        dists = [rssi_to_distance(r, self.loc["tx_power_1m"], self.loc["path_loss_n"]) for _, r in best]
        x, y = multilaterate(pts, dists, self.bounds)
        zone, method = zone_of(x, y, self.zones), "trilateration"

        if self.model is not None:
            feats = [[filtered.get(a, -100.0) for a in self.model["anchors"]]]
            zone, method = str(self.model["model"].predict(feats)[0]), "fingerprint"

        speed = self._speed(st, ts, x, y)
        st.last_xy, st.last_ts, st.zone = (x, y), ts, zone
        return Estimate(tag_id, x, y, zone, method, len(best), filtered,
                        geofences_hit(x, y, self.zones), speed)

    @staticmethod
    def _speed(st: TagState, ts: float, x: float, y: float) -> float | None:
        """Speed against the newest estimate that is at least SPEED_BASELINE_S old.

        Single-step speed between two noisy fixes 0.5 s apart easily reads 5+ m/s while
        someone is standing still; over a 2 s baseline the noise averages out but a
        spoofed jump across the floor still shows up clearly.
        """
        while st.history and ts - st.history[0][0] > 4 * SPEED_BASELINE_S:
            st.history.popleft()
        ref = None
        for h in st.history:
            if ts - h[0] >= SPEED_BASELINE_S:
                ref = h
            else:
                break
        st.history.append((ts, x, y))
        if ref is None:
            return None
        return ((x - ref[1]) ** 2 + (y - ref[2]) ** 2) ** 0.5 / (ts - ref[0])

    def tags_in_zone(self, zone: str, max_age_s: float = 10.0) -> list[str]:
        now = time.time()
        return [t for t, s in self.tags.items()
                if s.zone == zone and s.last_ts and now - s.last_ts <= max_age_s]
