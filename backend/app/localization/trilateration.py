"""Path-loss distance model and least-squares multilateration (proposal 3.3.3)."""
from __future__ import annotations

import math

import numpy as np


def rssi_to_distance(rssi: float, tx_power_1m: float = -59, n: float = 2.2) -> float:
    """Log-distance path loss: rssi = tx_power_1m - 10 n log10(d)."""
    return 10 ** ((tx_power_1m - rssi) / (10 * n))


def fit_path_loss(samples: list[tuple[float, float]], tx_power_1m: float = -59) -> float:
    """Fit exponent n from (distance_m, rssi) pairs, e.g. anchor-to-anchor measurements.

    Used for anchor auto-calibration: anchors sit at known distances from each other.
    """
    num = den = 0.0
    for d, rssi in samples:
        if d <= 0.1:
            continue
        x = 10 * math.log10(d)
        num += x * (tx_power_1m - rssi)
        den += x * x
    return num / den if den else 2.0


def multilaterate(anchors: list[tuple[float, float]], dists: list[float],
                  bounds: tuple[float, float] | None = None) -> tuple[float, float]:
    """Weighted linear least squares. Needs >= 3 anchors.

    Subtracting the last anchor's circle equation from the others gives a linear
    system A [x y]^T = b. Closer anchors (smaller d) are more reliable, so rows are
    weighted by 1/d.
    """
    if len(anchors) < 3:
        raise ValueError("need at least 3 anchors")
    p = np.asarray(anchors, dtype=float)
    d = np.asarray(dists, dtype=float)
    xn, yn = p[-1, 0], p[-1, 1]
    a = 2 * (p[:-1] - p[-1])
    b = (d[-1] ** 2 - d[:-1] ** 2) + (p[:-1, 0] ** 2 - xn ** 2) + (p[:-1, 1] ** 2 - yn ** 2)
    w = 1.0 / np.maximum(d[:-1], 0.5)
    sol, *_ = np.linalg.lstsq(a * w[:, None], b * w, rcond=None)
    x, y = float(sol[0]), float(sol[1])
    if bounds:
        x = min(max(x, 0.0), bounds[0])
        y = min(max(y, 0.0), bounds[1])
    return x, y


def zone_of(x: float, y: float, zones: dict) -> str | None:
    """First non-geofence zone containing the point."""
    for zid, z in zones.items():
        if z.get("geofence"):
            continue
        x0, y0, x1, y1 = z["rect"]
        if x0 <= x <= x1 and y0 <= y <= y1:
            return zid
    return None


def geofences_hit(x: float, y: float, zones: dict) -> list[str]:
    hits = []
    for zid, z in zones.items():
        if z.get("geofence"):
            x0, y0, x1, y1 = z["rect"]
            if x0 <= x <= x1 and y0 <= y <= y1:
                hits.append(zid)
    return hits
