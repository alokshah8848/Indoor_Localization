"""Message handlers. Kept free of MQTT/HTTP plumbing so they are easy to unit test."""
from __future__ import annotations

import time

from . import db
from .alerts import bus
from .config import settings, site
from .fusion import Fusion
from .localization.engine import LocalizationEngine
from .localization.trilateration import fit_path_loss
from .security import integrity, response
from .security.features import FeatureWindow
from .security.risk import RiskModel


class Pipeline:
    def __init__(self):
        cfg = site()
        self.cfg = cfg
        self.loc = LocalizationEngine(cfg)
        self.fusion = Fusion(cfg["security"]["untagged_motion_grace_s"])
        self.replay = integrity.ReplayGuard()
        self.window = FeatureWindow(cfg["security"]["window_s"])
        self.risk = RiskModel()
        self.honeytokens = set(cfg["security"].get("honeytokens", []))
        self.last_risk: dict[str, dict] = {}
        self.presence: dict[str, dict] = {}
        self.devices: dict[str, dict] = {}
        self.calib: list[tuple[float, float]] = []

    # ---------- device heartbeats ----------
    async def on_status(self, kind: str, dev_id: str, msg: dict) -> None:
        self.devices[dev_id] = {"kind": kind, "ts": time.time(), **msg}
        await bus.broadcast("device", {"id": dev_id, "kind": kind, **msg})

    # ---------- anchor auto-calibration ----------
    async def on_anchor_peer(self, anchor_id: str, msg: dict) -> None:
        """Anchors report RSSI from the other anchors; their distances are known, so fit n."""
        me = self.cfg["anchors"].get(anchor_id)
        if not me:
            return
        for p in msg.get("peers", []):
            other = self.cfg["anchors"].get(p["a"])
            if other and p.get("n", 0) >= 5:
                d = ((me["x"] - other["x"]) ** 2 + (me["y"] - other["y"]) ** 2) ** 0.5
                self.calib.append((d, float(p["r"])))
        self.calib = self.calib[-200:]
        if len(self.calib) >= 6:
            n = fit_path_loss(self.calib, self.cfg["localization"]["tx_power_1m"])
            if 1.5 <= n <= 4.5:     # ignore nonsense fits
                old = self.loc.loc["path_loss_n"]
                self.loc.loc["path_loss_n"] = round(0.8 * old + 0.2 * n, 3)
                await bus.broadcast("calibration", {"path_loss_n": self.loc.loc["path_loss_n"],
                                                    "samples": len(self.calib)})

    # ---------- active localization ----------
    async def on_tag_rssi(self, tag_id: str, msg: dict) -> None:
        s = settings()
        if tag_id not in self.cfg["tags"]:
            await bus.raise_alert("suspicious", "integrity", f"Unknown tag {tag_id} publishing",
                                  "A device is sending position data for an unregistered tag.", tag_id)
            return
        if s.tag_keys:
            ok, why = integrity.verify(tag_id, msg, s.tag_keys)
            if not ok and (s.require_signed or msg.get("sig")):
                await bus.raise_alert("high", "integrity", f"Rejected telemetry from {tag_id}", why, tag_id)
                return
        if not self.replay.check(tag_id, int(msg.get("seq", 0)), bool(msg.get("boot"))):
            await bus.raise_alert("high", "integrity", f"Replayed message for {tag_id}",
                                  f"seq {msg.get('seq')} is not newer than the last accepted one", tag_id)
            return

        readings = {r["a"]: float(r["r"]) for r in msg.get("readings", [])}
        est = self.loc.update(tag_id, readings)
        if est is None:
            return
        for aid, rssi in readings.items():
            if aid in est.filtered:
                db.add(db.RssiRecord(tag_id=tag_id, anchor_id=aid, rssi=rssi, rssi_filtered=est.filtered[aid]))
        db.add(db.Position(tag_id=tag_id, x=est.x, y=est.y, zone=est.zone, method=est.method,
                           anchors_used=est.anchors_used))
        await bus.broadcast("position", {"tag": tag_id, "x": est.x, "y": est.y, "zone": est.zone,
                                         "method": est.method, "speed": est.speed_mps})

        if integrity.implausible_speed(est.speed_mps, self.cfg["localization"]["max_speed_mps"]):
            await bus.raise_alert("suspicious", "integrity", f"Implausible jump for {tag_id}",
                                  f"{est.speed_mps:.1f} m/s exceeds human walking speed", tag_id)
        for g in est.geofences:
            await bus.raise_alert("high", "safety", f"{tag_id} entered {self.cfg['zones'][g]['name']}",
                                  "Tag is inside a marked danger zone.", tag_id)

    async def on_tag_event(self, tag_id: str, msg: dict) -> None:
        kind = msg.get("type")
        zone = self.loc.tags.get(tag_id).zone if tag_id in self.loc.tags else None
        if kind == "sos":
            await bus.raise_alert("high", "safety", f"SOS from {tag_id}", f"Last zone: {zone}", tag_id, 5)
        elif kind == "mandown":
            await bus.raise_alert("high", "safety", f"Man-down: {tag_id}",
                                  f"No movement detected. Last zone: {zone}", tag_id)

    # ---------- passive sensing ----------
    async def on_presence(self, node_id: str, msg: dict) -> None:
        zone = msg.get("zone") or self.cfg["csi_nodes"].get(node_id, {}).get("zone", "unknown")
        state = msg.get("state", "empty")
        self.presence[zone] = {"state": state, "score": msg.get("score", 0), "node": node_id, "ts": time.time()}
        db.add(db.Presence(node_id=node_id, zone=zone, state=state, score=float(msg.get("score", 0))))
        await bus.broadcast("presence", {"zone": zone, **self.presence[zone]})
        alert = self.fusion.on_presence(zone, state, self.loc.tags_in_zone(zone))
        if alert:
            await bus.raise_alert(**alert)

    # ---------- network / wireless security ----------
    async def on_security_event(self, ev: dict) -> None:
        ip = ev.get("src_ip") or "unknown"
        db.add(db.SecurityEvent(source=ev["source"], src_ip=ip, event_type=ev["kind"],
                                detail=str(ev.get("detail", ""))[:500]))
        self.window.add(ip, ev["kind"], ev.get("port"), ev.get("severity", 0))
        if ev.get("cred") and ev["cred"] in self.honeytokens:
            self.window.add(ip, "honeytoken")
        await bus.broadcast("security_event", ev)

        f = self.window.vector(ip)
        r = self.risk.classify(f)
        self.last_risk[ip] = {**r, "features": f, "ts": time.time()}
        await bus.broadcast("risk", {"ip": ip, **r})
        if r["level"] != "normal":
            await bus.raise_alert(r["level"], "network", f"{r['level'].title()} activity from {ip}",
                                  "Top factors: " + ", ".join(r["reasons"]), ip)
        if r["level"] == "high":
            await response.block(ip)

    async def on_decoy_access(self, decoy_id: str, msg: dict) -> None:
        await self.on_security_event({"source": "decoy", "src_ip": msg.get("src"), "kind": "decoy_access",
                                      "port": msg.get("port"), "cred": msg.get("cred", ""),
                                      "detail": f"{decoy_id} {msg.get('service')} {msg.get('path', '')}"})

    async def on_wids(self, node_id: str, msg: dict) -> None:
        t = msg.get("type")
        if t == "deauth_flood":
            await bus.raise_alert("high", "wireless", "Deauthentication flood",
                                  f"{msg.get('count')} deauth frames in {msg.get('window_s')} s", node_id)
        elif t == "rogue_ap":
            await bus.raise_alert("high", "wireless", "Evil-twin access point",
                                  f"SSID {msg.get('ssid')} seen from unknown BSSID {msg.get('bssid')}",
                                  msg.get("bssid"))
