"""Risk classification: normal / suspicious / high (proposal 3.5).

Starts with transparent rules so the system works on day one. Once you have
labelled data (tools/attack_sim.sh), train ml/train_risk.py; the saved model is
picked up automatically and the rules become the fallback + sanity check.
"""
from __future__ import annotations

from ..config import ROOT
from .features import FEATURES

LEVELS = ["normal", "suspicious", "high"]


def rule_score(f: dict[str, float]) -> tuple[float, list[str]]:
    """Return a 0-100 score and the reasons that contributed most."""
    contrib = {
        "honeytoken credential used": 100 * min(f["honeytoken_used"], 1),
        "successful login on honeypot": 60 * min(f["success_logins"], 1),
        "brute-force logins": 6 * f["failed_logins"],
        "port scan": 4 * max(f["distinct_dst_ports"] - 3, 0),
        "decoy device contacted": 15 * f["decoy_hits"],
        "MQTT ACL violations": 12 * f["mqtt_denied"],
        "IDS alert severity": 20 * f["ids_max_severity"],
        "shell commands on honeypot": 5 * f["commands"],
    }
    score = min(sum(contrib.values()), 100.0)
    reasons = [k for k, v in sorted(contrib.items(), key=lambda kv: -kv[1]) if v > 0][:3]
    return score, reasons


def level_for(score: float) -> str:
    return "high" if score >= 60 else "suspicious" if score >= 20 else "normal"


class RiskModel:
    def __init__(self, path: str = "ml/models/risk_rf.joblib"):
        p = ROOT / path
        self.model = None
        if p.is_file():
            import joblib
            self.model = joblib.load(p)

    def classify(self, f: dict[str, float]) -> dict:
        score, reasons = rule_score(f)
        level, method = level_for(score), "rules"
        if self.model is not None:
            pred = self.model.predict([[f[k] for k in FEATURES]])[0]
            ml_level = LEVELS[int(pred)] if str(pred).isdigit() else str(pred)
            # Never let the model downgrade a hard rule like a honeytoken hit.
            if LEVELS.index(ml_level) > LEVELS.index(level) or f["honeytoken_used"] == 0:
                level, method = ml_level, "ml"
        return {"score": round(score, 1), "level": level, "reasons": reasons, "method": method}
