"""RSSI smoothing filters (proposal 3.3.2)."""
from __future__ import annotations

from collections import deque


class Kalman1D:
    """Scalar Kalman filter for a slowly varying RSSI value."""

    def __init__(self, q: float = 0.05, r: float = 4.0):
        self.q, self.r = q, r
        self.x: float | None = None
        self.p = 1.0

    def update(self, z: float) -> float:
        if self.x is None:
            self.x = z
            return z
        self.p += self.q
        k = self.p / (self.p + self.r)
        self.x += k * (z - self.x)
        self.p *= 1 - k
        return self.x


class MovingAverage:
    def __init__(self, n: int = 5):
        self.buf: deque[float] = deque(maxlen=n)

    def update(self, z: float) -> float:
        self.buf.append(z)
        return sum(self.buf) / len(self.buf)
