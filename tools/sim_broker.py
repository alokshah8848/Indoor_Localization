#!/usr/bin/env python3
"""Tiny MQTT broker for laptop simulation (pure Python, no Docker, works on Windows).

    python tools/sim_broker.py [--port 1883]

Anonymous and unencrypted, so it is ONLY for local development. On the Raspberry Pi the
real Mosquitto from docker-compose.yml (password auth + ACL + TLS) replaces it.
"""
from __future__ import annotations

import argparse
import asyncio
import logging

from amqtt.broker import Broker


async def run(host: str, port: int) -> None:
    broker = Broker({
        "listeners": {"default": {"type": "tcp", "bind": f"{host}:{port}"}},
        "plugins": {"amqtt.plugins.authentication.AnonymousAuthPlugin": {"allow_anonymous": True}},
    })
    await broker.start()
    print(f"sim broker: listening on {host}:{port} (anonymous, dev only)", flush=True)
    try:
        await asyncio.Event().wait()
    finally:
        await broker.shutdown()


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=1883)
    args = ap.parse_args()
    logging.basicConfig(level=logging.WARNING)
    for name in ("amqtt", "transitions"):
        logging.getLogger(name).setLevel(logging.CRITICAL)
    try:
        asyncio.run(run(args.host, args.port))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
