"""SecureEdge Rescue edge server: MQTT ingest + log tailers + REST/WebSocket dashboard."""
from __future__ import annotations

import asyncio
import json
import logging
from contextlib import asynccontextmanager
from pathlib import Path

import aiomqtt
from fastapi import FastAPI, WebSocket, WebSocketDisconnect
from fastapi.responses import FileResponse
from fastapi.staticfiles import StaticFiles

from . import db
from .alerts import bus
from .config import settings, site
from .pipeline import Pipeline
from .security import logs, response

logging.basicConfig(level=logging.INFO, format="%(asctime)s %(name)s %(levelname)s %(message)s")
log = logging.getLogger("main")
STATIC = Path(__file__).parent / "static"
pipe: Pipeline | None = None


async def mqtt_loop() -> None:
    s = settings()
    while True:
        try:
            async with aiomqtt.Client(s.mqtt_host, s.mqtt_port, identifier="se-backend",
                                      username=s.mqtt_user or None,
                                      password=s.mqtt_password or None) as client:
                bus.mqtt = client
                await client.subscribe("secureedge/#", qos=1)
                log.info("MQTT connected to %s:%s", s.mqtt_host, s.mqtt_port)
                async for m in client.messages:
                    await dispatch(str(m.topic), m.payload)
        except aiomqtt.MqttError as e:
            bus.mqtt = None
            log.warning("MQTT error: %s; retrying in 3 s", e)
            await asyncio.sleep(3)


async def dispatch(topic: str, payload: bytes) -> None:
    """Topic map: see docs/mqtt-topics.md."""
    parts = topic.split("/")
    if len(parts) < 4 or parts[0] != "secureedge":
        return
    _, kind, dev_id, leaf = parts[:4]
    try:
        msg = json.loads(payload or b"{}")
    except json.JSONDecodeError:
        await bus.raise_alert("suspicious", "integrity", f"Malformed payload on {topic}", subject=dev_id)
        return
    try:
        match (kind, leaf):
            case (_, "status"):
                await pipe.on_status(kind, dev_id, msg)
            case ("anchor", "peer"):
                await pipe.on_anchor_peer(dev_id, msg)
            case ("tag", "rssi"):
                await pipe.on_tag_rssi(dev_id, msg)
            case ("tag", "event"):
                await pipe.on_tag_event(dev_id, msg)
            case ("csi", "presence"):
                await pipe.on_presence(dev_id, msg)
            case ("decoy", "access"):
                await pipe.on_decoy_access(dev_id, msg)
            case ("wids", "event"):
                await pipe.on_wids(dev_id, msg)
            case ("sim", "truth"):        # simulator ground truth only; real devices never send it
                await bus.broadcast("truth", msg)
    except Exception:
        log.exception("handler failed for %s", topic)


async def log_loop(path: str, parser) -> None:
    async for line in logs.tail(path):
        ev = parser(line)
        if ev:
            await pipe.on_security_event(ev)


@asynccontextmanager
async def lifespan(app: FastAPI):
    global pipe
    db.engine()
    pipe = Pipeline()
    s = settings()
    tasks = [asyncio.create_task(mqtt_loop()),
             asyncio.create_task(log_loop(s.cowrie_log, logs.parse_cowrie)),
             asyncio.create_task(log_loop(s.suricata_log, logs.parse_suricata)),
             asyncio.create_task(log_loop(s.mosquitto_log, logs.parse_mosquitto))]
    yield
    for t in tasks:
        t.cancel()


app = FastAPI(title="SecureEdge Rescue", lifespan=lifespan)
app.mount("/static", StaticFiles(directory=STATIC), name="static")


@app.get("/")
def index():
    return FileResponse(STATIC / "index.html")


@app.get("/api/site")
def get_site():
    return site()


@app.get("/api/state")
def get_state():
    return {
        "tags": {t: {"x": s.last_xy[0], "y": s.last_xy[1], "zone": s.zone, "ts": s.last_ts}
                 for t, s in pipe.loc.tags.items() if s.last_xy},
        "presence": pipe.presence,
        "devices": pipe.devices,
        "risk": pipe.last_risk,
        "blocked": response.blocked(),
    }


@app.get("/api/alerts")
def get_alerts(limit: int = 50):
    return db.recent(db.Alert, limit)


@app.get("/api/positions/{tag_id}")
def get_positions(tag_id: str, limit: int = 500):
    return db.recent(db.Position, limit, tag_id=tag_id)


@app.get("/api/events")
def get_events(limit: int = 100):
    return db.recent(db.SecurityEvent, limit)


@app.websocket("/ws")
async def ws(websocket: WebSocket):
    await websocket.accept()
    bus.clients.add(websocket)
    try:
        while True:
            await websocket.receive_text()
    except WebSocketDisconnect:
        bus.clients.discard(websocket)
