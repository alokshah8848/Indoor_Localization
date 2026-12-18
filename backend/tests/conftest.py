import os
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
os.environ.setdefault("SE_ROOT", str(ROOT))
os.environ.setdefault("DB_URL", "sqlite:///" + str(ROOT / "data" / "test.db"))
