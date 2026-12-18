#!/usr/bin/env python3
"""Train the network risk classifier (proposal 3.5) from the backend database.

Labels come from tools/attack_sim.sh (ml/data/attack_runs.csv): each security event is
labelled by the attack window it falls in, everything else is "normal". Features are the
same 60 s per-IP window the backend computes live (app/security/features.py).

Compares Decision Tree, Random Forest, Logistic Regression and Isolation Forest, prints
precision/recall/F1 (proposal 1.3.2), and saves the Random Forest to ml/models/risk_rf.joblib.
"""
import sqlite3
import sys
from pathlib import Path

import joblib
import pandas as pd
from sklearn.ensemble import IsolationForest, RandomForestClassifier
from sklearn.linear_model import LogisticRegression
from sklearn.metrics import classification_report
from sklearn.model_selection import train_test_split
from sklearn.tree import DecisionTreeClassifier, export_text

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "backend"))
from app.security.features import FEATURES, FeatureWindow  # noqa: E402

LEVELS = ["normal", "suspicious", "high"]
ev = pd.read_sql("select ts, src_ip, event_type, detail from securityevent order by ts",
                 sqlite3.connect(ROOT / "data/secureedge.db"), parse_dates=["ts"])
runs = pd.read_csv(ROOT / "ml/data/attack_runs.csv")


def label(t: float) -> str:
    hit = runs[(runs.start <= t) & (t <= runs.end + 5)]
    return hit.label.iloc[-1] if len(hit) else "normal"


w, rows = FeatureWindow(60), []
for r in ev.itertuples():
    t = r.ts.timestamp()
    w.add(r.src_ip, r.event_type, ts=t)
    rows.append({**w.vector(r.src_ip, now=t), "y": LEVELS.index(label(t))})
d = pd.DataFrame(rows)
X, y = d[FEATURES].to_numpy(), d["y"].to_numpy()
Xtr, Xte, ytr, yte = train_test_split(X, y, test_size=0.3, random_state=0, stratify=y)

for name, m in {"Decision Tree": DecisionTreeClassifier(max_depth=4, random_state=0),
                "Random Forest": RandomForestClassifier(300, random_state=0),
                "Logistic Regression": LogisticRegression(max_iter=2000)}.items():
    m.fit(Xtr, ytr)
    print(f"\n== {name}\n{classification_report(yte, m.predict(Xte), target_names=LEVELS, zero_division=0)}")
    if name == "Decision Tree":
        print(export_text(m, feature_names=FEATURES))
    if name == "Random Forest":
        rf = m
        imp = sorted(zip(FEATURES, m.feature_importances_, strict=True), key=lambda kv: -kv[1])
        print("feature importance:", ", ".join(f"{k}={v:.2f}" for k, v in imp[:5]))

iso = IsolationForest(random_state=0).fit(Xtr[ytr == 0])          # trained on normal only
pred = (iso.predict(Xte) == -1).astype(int)
print("\n== Isolation Forest (anomaly = not normal)\n",
      classification_report((yte > 0).astype(int), pred, target_names=["normal", "anomaly"], zero_division=0))

(ROOT / "ml/models").mkdir(exist_ok=True)
joblib.dump(rf, ROOT / "ml/models/risk_rf.joblib")
print("saved ml/models/risk_rf.joblib (restart the backend to load it)")
