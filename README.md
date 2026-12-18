# Indoor Localization: SecureEdge network intrusion detection

Part of a hybrid active-passive indoor localization system built on a Raspberry Pi 5 edge hub
and ESP32 nodes. This repository currently holds the **network and wireless intrusion
detection** side of the project, plus the early ESP32 and Raspberry Pi hardware tests.
The localization firmware and training code will be added later.

## Architecture

```
                         isolated IoT Wi-Fi  SecureEdge-IoT  10.42.0.0/24
ESP32 decoys (honeypots) ──┐
ESP32 WIDS sniffer ────────┼── MQTT (auth + ACL) ──► Raspberry Pi 5 edge hub ──► dashboard :8000
other ESP32 devices ───────┘                         ├ Mosquitto  (per-device users, ACL)
                                                     ├ Cowrie     (SSH/Telnet honeypot)
attacker laptop ── isolated Wi-Fi ──────────────────►├ Suricata   (network IDS, local rules)
                                                     ├ nftables   (isolation + auto-block)
                                                     └ backend    (FastAPI: risk engine, alerts)
```

Detection layers:

| Layer | Source | What it catches |
| --- | --- | --- |
| Network IDS | Suricata `eve.json` + `infra/suricata/rules/local.rules` | SYN scan bursts, SSH brute force, Telnet attempts, MQTT connect floods, ICMP sweeps, decoy page fetches |
| Honeypot | Cowrie `cowrie.json` | SSH/Telnet logins and commands; use of the planted honeytoken credential |
| Decoy devices | `firmware/src/decoy` (fake IoT device, HTTP + Telnet) | Any contact with a device nobody should touch; stolen credential use |
| Wireless IDS | `firmware/src/wids` (ESP32 in promiscuous mode) | Deauth/disassoc floods and evil-twin APs, which Suricata cannot see |
| MQTT broker | Mosquitto log + ACL | Auth failures and devices publishing outside their own topics |
| Message integrity | `backend/app/security/integrity.py` | Forged (bad HMAC) and replayed telemetry |

The backend (`backend/app/security/`) parses those logs and events into a per-source-IP feature
window (`features.py`), scores it with hard rules plus an optional trained model (`risk.py`,
`ml/train_risk.py`) into low / suspicious / high, raises alerts (`alerts.py`, optional Telegram),
and with `ACTIVE_RESPONSE=1` blocks high-risk IPs in nftables (`response.py`, `scripts/block_ip.sh`).

The backend is one FastAPI app, so it also contains the localization engine and fusion rules that
the dashboard uses; they are kept so the app and its tests run as a whole.

## Repository layout

| Path | What it is |
| --- | --- |
| `backend/` | FastAPI edge server: MQTT ingest, security pipeline, risk scoring, alerts, dashboard, tests |
| `infra/` | Mosquitto, Cowrie, Suricata, hostapd/dnsmasq, nftables configs |
| `docker-compose.yml` | Mosquitto, backend, Cowrie and Suricata on the Pi |
| `config/site.yaml` | Site settings: zones, devices, security thresholds, honeytokens |
| `firmware/` | PlatformIO project; `decoy` and `wids` environments (security roles) |
| `tools/` | `simulate.py` + `sim_broker.py` + `demo.py` (no-hardware demo), `attack_sim.sh` (lab attacks) |
| `ml/train_risk.py` | Trains the risk classifier from collected feature windows |
| `scripts/` | Pi setup, dev setup, MQTT user and TLS cert generators, IP block helper |
| `docs/mqtt-topics.md` | MQTT topic and payload contract |
| `tests/hardware/` | Earlier ESP32 sketches and Raspberry Pi bring-up script (see its README) |

## Run the simulator demo on Windows (no hardware)

Needs Python 3.11+. No Pi, no ESP32s, no Docker.

```powershell
py -3 -m venv .venv
.venv\Scripts\pip install -r backend\requirements-dev.txt
.venv\Scripts\python tools\demo.py
```

This starts a local MQTT broker, the backend and the simulator, then opens
http://localhost:8000. The scripted story repeats every 170 s. The security part of it:

| Time | Simulated attack | Dashboard |
| --- | --- | --- |
| 90 s | Port scan, then a decoy `/config` fetch, from 10.42.0.66 | 10.42.0.66 **suspicious**, then **high** |
| 98 s | SSH brute force on the honeypot from 10.42.0.77 | 10.42.0.77 **high**, marked for auto-block |
| 110 s | Honeytoken `svc_backup` used from 10.42.0.91, then MQTT ACL denials | 10.42.0.91 **high** |
| 125 s | Deauth flood and evil-twin AP | **high / wireless** alerts |
| 135 s | Forged and replayed telemetry | **high / integrity** alerts |

One scenario at a time: `.venv\Scripts\python tools\demo.py --scenario network` (or `wireless`,
`spoof`). On Linux/macOS: `./scripts/setup_dev.sh` then `make demo`.

Simulation output goes to `data/sim/` and is not committed.

## Tests

```powershell
cd backend
..\.venv\Scripts\python -m pytest -q
```

## Raspberry Pi 5 deployment

1. Flash Raspberry Pi OS Lite (64-bit) with SSH enabled.
2. Clone this repo on the Pi and run `sudo ./scripts/setup_pi.sh`.
3. Copy `.env.example` to `.env` and fill it in; set `wpa_passphrase` in `/etc/hostapd/hostapd.conf`.
4. `docker compose up -d --build`, then
   `docker compose --profile ids run --rm suricata suricata-update && docker compose --profile ids up -d`.
5. Open `http://<pi-ip>:8000`. Admin SSH moves to port 2200; Cowrie owns port 22 on the IoT network.

The IoT access point runs on `wlan1`, so the Pi 5 needs a USB Wi-Fi adapter for it.

## Flashing the security ESP32s

```bash
cp firmware/include/secrets.h.example firmware/include/secrets.h   # fill from data/mqtt_credentials.txt
make fw-decoy ID=D1 PORT=/dev/ttyUSB1
make fw-wids        PORT=/dev/ttyUSB2
```

`secrets.h`, `.env`, MQTT password files and certificates are git-ignored. Never commit them.

## Safety

* The honeypot, decoys and `tools/attack_sim.sh` are for the isolated `SecureEdge-IoT` network
  (10.42.0.0/24) only. `attack_sim.sh` refuses to run from any other subnet.
* `infra/nftables/secureedge.nft` stops forwarding from the IoT network to the LAN and internet.
* The honeytoken credentials in `config/site.yaml`, `infra/cowrie/userdb.txt` and the decoy
  firmware are deliberate fake bait, not real passwords.
* Get written permission from your supervisor or lab before running attack tests on shared equipment.
