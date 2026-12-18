"""Tail Cowrie / Suricata / Mosquitto logs and turn lines into normalized events."""
from __future__ import annotations

import asyncio
import json
import os
import re
from collections.abc import AsyncIterator


async def tail(path: str, poll_s: float = 0.5) -> AsyncIterator[str]:
    """Follow a file like `tail -F`, surviving rotation and late creation."""
    # Skip history only for a file that already exists at startup. A file created later
    # (first attack after boot, or a simulator run) is read from its first line.
    f, inode, first = None, None, os.path.exists(path)
    while True:
        try:
            st = os.stat(path)
            if f is None or st.st_ino != inode or st.st_size < f.tell():
                if f:
                    f.close()
                f, inode = open(path, errors="replace"), st.st_ino
                if first:
                    f.seek(0, os.SEEK_END)   # skip history on startup, read rotated files fully
                first = False
            line = f.readline()
            if line:
                yield line.rstrip("\n")
                continue
        except FileNotFoundError:
            pass
        await asyncio.sleep(poll_s)


def parse_cowrie(line: str) -> dict | None:
    try:
        e = json.loads(line)
    except json.JSONDecodeError:
        return None
    eid = e.get("eventid", "")
    kind = {
        "cowrie.session.connect": "connect",
        "cowrie.login.failed": "login_failed",
        "cowrie.login.success": "login_success",
        "cowrie.command.input": "command",
    }.get(eid)
    if not kind:
        return None
    cred = f"{e.get('username', '')}:{e.get('password', '')}" if "login" in eid else ""
    return {"source": "cowrie", "src_ip": e.get("src_ip"), "kind": kind,
            "port": e.get("dst_port"), "cred": cred,
            "detail": e.get("input") or cred or e.get("protocol", "")}


def parse_suricata(line: str) -> dict | None:
    try:
        e = json.loads(line)
    except json.JSONDecodeError:
        return None
    if e.get("event_type") != "alert":
        return None
    a = e.get("alert", {})
    return {"source": "suricata", "src_ip": e.get("src_ip"), "kind": "ids_alert",
            "port": e.get("dest_port"), "severity": int(a.get("severity", 3)),
            "detail": a.get("signature", "")}


_DENIED = re.compile(r"Denied (PUBLISH|SUBSCRIBE) .*?from (\S+)|Client (\S+) .*not authori[sz]ed", re.IGNORECASE)
_AUTHFAIL = re.compile(r"Client (\S+) disconnected, not authorised|Bad username or password", re.IGNORECASE)


def parse_mosquitto(line: str) -> dict | None:
    if _DENIED.search(line) or _AUTHFAIL.search(line):
        ip = re.search(r"(\d+\.\d+\.\d+\.\d+)", line)
        return {"source": "mosquitto", "src_ip": ip.group(1) if ip else None,
                "kind": "mqtt_denied", "detail": line[-200:]}
    return None
