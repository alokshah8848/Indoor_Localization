"""Loads config/site.yaml and environment settings."""
from __future__ import annotations

import os
from dataclasses import dataclass, field
from functools import lru_cache
from pathlib import Path

import yaml

ROOT = Path(os.getenv("SE_ROOT", Path(__file__).resolve().parents[2]))


@dataclass
class Settings:
    mqtt_host: str = os.getenv("MQTT_HOST", "localhost")
    mqtt_port: int = int(os.getenv("MQTT_PORT", "1883"))
    mqtt_user: str = os.getenv("MQTT_USER", "backend")
    mqtt_password: str = os.getenv("MQTT_PASSWORD", "")
    db_url: str = os.getenv("DB_URL", f"sqlite:///{ROOT / 'data' / 'secureedge.db'}")
    cowrie_log: str = os.getenv("COWRIE_LOG", "/logs/cowrie/cowrie.json")
    suricata_log: str = os.getenv("SURICATA_LOG", "/logs/suricata/eve.json")
    mosquitto_log: str = os.getenv("MOSQUITTO_LOG", "/logs/mosquitto/mosquitto.log")
    # Shared secret per tag for HMAC-signed telemetry: "T1:secret1,T2:secret2"
    tag_keys: dict[str, str] = field(default_factory=lambda: _parse_keys(os.getenv("TAG_KEYS", "")))
    require_signed: bool = os.getenv("REQUIRE_SIGNED", "0") == "1"
    active_response: bool = os.getenv("ACTIVE_RESPONSE", "0") == "1"
    telegram_token: str = os.getenv("TELEGRAM_TOKEN", "")
    telegram_chat_id: str = os.getenv("TELEGRAM_CHAT_ID", "")
    site_file: Path = Path(os.getenv("SITE_FILE", ROOT / "config" / "site.yaml"))


def _parse_keys(raw: str) -> dict[str, str]:
    out = {}
    for pair in filter(None, (p.strip() for p in raw.split(","))):
        tag, _, key = pair.partition(":")
        out[tag] = key
    return out


@lru_cache
def settings() -> Settings:
    return Settings()


@lru_cache
def site() -> dict:
    with open(settings().site_file) as f:
        return yaml.safe_load(f)
