"""The simulator must exercise the same code paths real hardware does."""
import asyncio
import importlib.util
import math
import random
import sys

import yaml
from app.config import ROOT
from app.localization.engine import LocalizationEngine
from app.security import logs
from app.security.features import FeatureWindow
from app.security.risk import level_for, rule_score

_spec = importlib.util.spec_from_file_location("simulate", ROOT / "tools" / "simulate.py")
sim = importlib.util.module_from_spec(_spec)
sys.modules["simulate"] = sim
_spec.loader.exec_module(sim)
SITE = yaml.safe_load(open(ROOT / "config" / "site.yaml"))


def test_intruder_shows_up_only_in_passive_sensing():
    w = sim.World(SITE, "intruder")
    assert w.presence(2)["C2"]["state"] == "empty"
    assert w.presence(20)["C2"]["state"] == "moving"
    assert w.presence(20)["C1"]["state"] == "moving"          # rescuers in Room A
    tagged = {p.tag for _, p in w.positions(20).values() if p.tag}
    assert "intruder" in w.positions(20) and tagged == set(SITE["tags"])


def test_geofence_walk_enters_danger_zone():
    w = sim.World(SITE, "geofence")
    xy, _ = w.positions(22)["T2"]
    assert sim.in_rect(xy, SITE["zones"]["danger"]["rect"])


def test_walking_tags_localize_without_false_speed_alerts():
    random.seed(1)
    w = sim.World(SITE, "walk")
    eng = LocalizationEngine(SITE)
    errs, max_speed = [], 0.0
    for i in range(240):                                       # 2 minutes at 2 Hz
        t = i / 2
        for xy, p in w.positions(t).values():
            est = eng.update(p.tag, {r["a"]: r["r"] for r in w.tag_readings(xy)}, ts=1000 + t)
            if est and i > 10:
                errs.append(math.dist((est.x, est.y), xy))
                max_speed = max(max_speed, est.speed_mps or 0)
    assert sum(errs) / len(errs) < 2.0                        # metres, typical for BLE RSSI
    assert max_speed < SITE["localization"]["max_speed_mps"]


def test_spoofed_jump_is_still_flagged():
    eng = LocalizationEngine(SITE)
    near_a1 = {"A1": -50, "A2": -75, "A3": -75, "A4": -80, "A5": -85, "A6": -88}
    near_a6 = {"A1": -88, "A2": -85, "A3": -80, "A4": -75, "A5": -75, "A6": -50}
    for i in range(10):
        eng.update("T1", near_a1, ts=1000 + i * 0.5)
    speeds = [eng.update("T1", near_a6, ts=1005 + i * 0.5).speed_mps for i in range(6)]
    assert max(speeds) > SITE["localization"]["max_speed_mps"]


def test_simulated_attack_logs_score_like_real_ones(tmp_path, monkeypatch):
    monkeypatch.setenv("COWRIE_LOG", str(tmp_path / "cowrie.json"))
    monkeypatch.setenv("SURICATA_LOG", str(tmp_path / "eve.json"))
    monkeypatch.setenv("MOSQUITTO_LOG", str(tmp_path / "mosquitto.log"))

    class FakeCtx:
        def __init__(self):
            self.logs, self.published = sim.LogWriter(), []

        def pub(self, topic, msg):
            self.published.append((topic, msg))

    ctx = FakeCtx()
    for _, _, action in sim.network_timeline(0):
        action(ctx)
    win = FeatureWindow(60)
    for path, parser in [(tmp_path / "cowrie.json", logs.parse_cowrie), (tmp_path / "eve.json", logs.parse_suricata),
                         (tmp_path / "mosquitto.log", logs.parse_mosquitto)]:
        for line in path.read_text().splitlines():
            ev = parser(line)
            assert ev, f"parser rejected simulated line: {line}"
            win.add(ev["src_ip"], ev["kind"], ev.get("port"), ev.get("severity", 0))
            if ev.get("cred") in SITE["security"]["honeytokens"]:
                win.add(ev["src_ip"], "honeytoken")
    level = {ip: level_for(rule_score(win.vector(ip))[0]) for ip in (sim.SCANNER, sim.BRUTER, sim.INSIDER)}
    assert level == {sim.SCANNER: "suspicious", sim.BRUTER: "high", sim.INSIDER: "high"}
    assert ctx.published[0][0] == "secureedge/decoy/D1/access"


def test_tail_reads_file_created_after_start(tmp_path):
    path = tmp_path / "late.json"

    async def run():
        gen = logs.tail(str(path), poll_s=0.01)
        task = asyncio.ensure_future(gen.__anext__())
        await asyncio.sleep(0.05)
        path.write_text('{"first": 1}\n')
        return await asyncio.wait_for(task, 2)

    assert asyncio.run(run()) == '{"first": 1}'
