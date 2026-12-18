import math

from app.localization.filters import Kalman1D
from app.localization.trilateration import fit_path_loss, multilaterate, rssi_to_distance, zone_of


def rssi_at(d, tx=-59, n=2.2):
    return tx - 10 * n * math.log10(d)


def test_distance_roundtrip():
    for d in (1, 2.5, 6):
        assert abs(rssi_to_distance(rssi_at(d)) - d) < 1e-6


def test_multilaterate_exact():
    anchors = [(0, 0), (6, 0), (0, 8), (6, 8)]
    true = (2.0, 3.0)
    dists = [math.dist(a, true) for a in anchors]
    x, y = multilaterate(anchors, dists)
    assert abs(x - 2) < 1e-6 and abs(y - 3) < 1e-6


def test_multilaterate_clamps_to_bounds():
    x, y = multilaterate([(0, 0), (6, 0), (0, 8)], [20, 20, 20], bounds=(6, 8))
    assert 0 <= x <= 6 and 0 <= y <= 8


def test_fit_path_loss_recovers_exponent():
    samples = [(d, rssi_at(d, n=2.7)) for d in (1.5, 3, 5, 8)]
    assert abs(fit_path_loss(samples) - 2.7) < 1e-6


def test_kalman_smooths_noise():
    k = Kalman1D(q=0.05, r=4)
    out = [k.update(v) for v in [-60, -70, -60, -70, -60, -70, -60, -70]]
    assert -68 < out[-1] < -62


def test_zone_of_skips_geofence():
    zones = {"danger": {"rect": [0, 0, 10, 10], "geofence": True}, "room": {"rect": [0, 0, 5, 5]}}
    assert zone_of(1, 1, zones) == "room"
