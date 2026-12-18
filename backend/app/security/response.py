"""Active response: block an attacker IP with nftables (IDS -> IPS).

Off by default (ACTIVE_RESPONSE=0). When on, the backend container needs
network_mode: host and cap NET_ADMIN, or run scripts/block_ip.sh on the host.
The table/set is created by infra/nftables/secureedge.nft.
"""
from __future__ import annotations

import asyncio
import ipaddress
import logging

from ..config import settings

log = logging.getLogger("response")
_blocked: set[str] = set()
PROTECTED = {"10.42.0.1"}          # never block the Pi itself


async def block(ip: str, timeout: str = "10m") -> bool:
    try:
        ipaddress.ip_address(ip)
    except ValueError:
        return False
    if ip in _blocked or ip in PROTECTED:
        return False
    _blocked.add(ip)
    if not settings().active_response:
        log.warning("active response disabled; would block %s", ip)
        return False
    proc = await asyncio.create_subprocess_exec(
        "nft", "add", "element", "inet", "secureedge", "blocklist", f"{{ {ip} timeout {timeout} }}")
    await proc.wait()
    return proc.returncode == 0


def blocked() -> list[str]:
    return sorted(_blocked)
