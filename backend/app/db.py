"""SQLite schema (matches proposal section 3.7.3, kept Postgres-compatible)."""
from __future__ import annotations

from datetime import UTC, datetime
from pathlib import Path

from sqlmodel import Field, Session, SQLModel, create_engine, select

from .config import settings


def now() -> datetime:
    return datetime.now(UTC)


class Device(SQLModel, table=True):
    id: str = Field(primary_key=True)          # A1, T1, C1, D1 ...
    kind: str                                   # anchor | tag | csi | decoy | wids
    last_seen: datetime | None = None
    ip: str | None = None
    status: str = "unknown"


class RssiRecord(SQLModel, table=True):
    id: int | None = Field(default=None, primary_key=True)
    ts: datetime = Field(default_factory=now, index=True)
    tag_id: str = Field(index=True)
    anchor_id: str
    rssi: float
    rssi_filtered: float


class Position(SQLModel, table=True):
    id: int | None = Field(default=None, primary_key=True)
    ts: datetime = Field(default_factory=now, index=True)
    tag_id: str = Field(index=True)
    x: float
    y: float
    zone: str | None = None
    method: str = "trilateration"              # trilateration | fingerprint
    anchors_used: int = 0


class Presence(SQLModel, table=True):
    id: int | None = Field(default=None, primary_key=True)
    ts: datetime = Field(default_factory=now, index=True)
    node_id: str
    zone: str
    state: str                                  # empty | static | moving
    score: float = 0.0


class SecurityEvent(SQLModel, table=True):
    id: int | None = Field(default=None, primary_key=True)
    ts: datetime = Field(default_factory=now, index=True)
    source: str                                 # cowrie | suricata | mosquitto | decoy | wids | fusion
    src_ip: str | None = Field(default=None, index=True)
    event_type: str
    detail: str = ""


class Alert(SQLModel, table=True):
    id: int | None = Field(default=None, primary_key=True)
    ts: datetime = Field(default_factory=now, index=True)
    level: str                                  # info | suspicious | high
    category: str                               # physical | network | wireless | integrity | safety
    title: str
    detail: str = ""
    subject: str | None = None                  # tag id, ip, zone ...
    acknowledged: bool = False


_engine = None


def engine():
    global _engine
    if _engine is None:
        url = settings().db_url
        if url.startswith("sqlite:///"):
            Path(url.removeprefix("sqlite:///")).parent.mkdir(parents=True, exist_ok=True)
        _engine = create_engine(url, connect_args={"check_same_thread": False})
        SQLModel.metadata.create_all(_engine)
        if url.startswith("sqlite"):
            with _engine.connect() as c:
                c.exec_driver_sql("PRAGMA journal_mode=WAL")
    return _engine


def add(obj):
    with Session(engine()) as s:
        s.add(obj)
        s.commit()
        s.refresh(obj)
        return obj


def recent(model, limit: int = 100, **filters):
    with Session(engine()) as s:
        q = select(model)
        for k, v in filters.items():
            q = q.where(getattr(model, k) == v)
        return list(s.exec(q.order_by(model.ts.desc()).limit(limit)))
