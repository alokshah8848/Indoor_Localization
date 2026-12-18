from app.fusion import Fusion
from app.security import integrity
from app.security.features import FeatureWindow
from app.security.logs import parse_cowrie, parse_suricata
from app.security.risk import level_for, rule_score


def test_hmac_roundtrip_and_tamper():
    readings = [{"a": "A1", "r": -61}, {"a": "A2", "r": -70}]
    sig = integrity.sign("k1", integrity.canonical("T1", 7, readings))
    msg = {"seq": 7, "readings": readings, "sig": sig}
    assert integrity.verify("T1", msg, {"T1": "k1"})[0]
    msg["readings"][0]["r"] = -40
    assert not integrity.verify("T1", msg, {"T1": "k1"})[0]


def test_replay_guard():
    g = integrity.ReplayGuard()
    assert g.check("T1", 1) and g.check("T1", 2)
    assert not g.check("T1", 2)
    assert g.check("T1", 0, boot=True)


def test_untagged_motion_needs_grace_period():
    f = Fusion(grace_s=5)
    assert f.on_presence("room_a", "moving", [], now=100) is None
    assert f.on_presence("room_a", "moving", [], now=106)["category"] == "physical"
    assert f.on_presence("room_a", "moving", [], now=107) is None          # alert once


def test_tag_in_zone_suppresses_alert():
    f = Fusion(grace_s=0)
    assert f.on_presence("room_a", "moving", ["T1"], now=1) is None


def test_bruteforce_becomes_high_risk():
    w = FeatureWindow(60)
    for i in range(12):
        w.add("10.42.0.66", "login_failed", 22, ts=1000 + i)
    score, reasons = rule_score(w.vector("10.42.0.66", now=1015))
    assert level_for(score) == "high" and "brute-force logins" in reasons


def test_parsers():
    c = parse_cowrie('{"eventid":"cowrie.login.failed","src_ip":"1.2.3.4","username":"root","password":"x"}')
    assert c["kind"] == "login_failed" and c["cred"] == "root:x"
    s = parse_suricata('{"event_type":"alert","src_ip":"1.2.3.4","dest_port":22,'
                       '"alert":{"severity":2,"signature":"ET SCAN"}}')
    assert s["kind"] == "ids_alert" and s["severity"] == 2


def test_anchor_calibration_moves_exponent(tmp_path):
    import asyncio
    import math

    from app.pipeline import Pipeline

    p = Pipeline()
    anchors = p.cfg["anchors"]
    true_n, tx = 3.0, p.cfg["localization"]["tx_power_1m"]
    for _ in range(10):
        for a, pa in anchors.items():
            peers = []
            for b, pb in anchors.items():
                if a != b:
                    d = math.dist((pa["x"], pa["y"]), (pb["x"], pb["y"]))
                    peers.append({"a": b, "r": tx - 10 * true_n * math.log10(d), "n": 10})
            asyncio.run(p.on_anchor_peer(a, {"peers": peers}))
    assert abs(p.loc.loc["path_loss_n"] - true_n) < 0.1
