"""Alert fan-out: database, dashboard WebSocket, MQTT (buzzer/LED nodes), Telegram."""
from __future__ import annotations

import asyncio
import json
import logging
import time

import httpx

from . import db
from .config import settings

log = logging.getLogger("alerts")


class AlertBus:
    def __init__(self):
        self.clients: set = set()          # WebSocket connections
        self.mqtt = None                   # set by mqtt_ingest once connected
        self._dedupe: dict[str, float] = {}

    async def broadcast(self, kind: str, data: dict) -> None:
        msg = json.dumps({"type": kind, "data": data}, default=str)
        for ws in list(self.clients):
            try:
                await ws.send_text(msg)
            except Exception:
                self.clients.discard(ws)

    async def raise_alert(self, level: str, category: str, title: str, detail: str = "",
                          subject: str | None = None, dedupe_s: float = 30) -> None:
        key = f"{category}:{title}:{subject}"
        if time.time() - self._dedupe.get(key, 0) < dedupe_s:
            return
        self._dedupe[key] = time.time()
        a = db.add(db.Alert(level=level, category=category, title=title, detail=detail, subject=subject))
        log.warning("ALERT [%s/%s] %s %s", level, category, title, detail)
        await self.broadcast("alert", a.model_dump())
        if self.mqtt is not None:
            await self.mqtt.publish("secureedge/alert", json.dumps(
                {"level": level, "category": category, "title": title}), qos=1)
        if level == "high":
            asyncio.create_task(self._telegram(f"[{category.upper()}] {title}\n{detail}"))

    async def _telegram(self, text: str) -> None:
        s = settings()
        if not (s.telegram_token and s.telegram_chat_id):
            return
        try:
            async with httpx.AsyncClient(timeout=5) as c:
                await c.post(f"https://api.telegram.org/bot{s.telegram_token}/sendMessage",
                             data={"chat_id": s.telegram_chat_id, "text": text})
        except Exception as e:   # offline networks are normal in this project
            log.info("telegram skipped: %s", e)


bus = AlertBus()
