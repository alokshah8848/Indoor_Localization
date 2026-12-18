#!/usr/bin/env python3
"""One command, whole system, no hardware:  MQTT broker + backend + simulator.

    python tools/demo.py                       # scripted demo story, loops forever
    python tools/demo.py --scenario intruder   # any simulate.py scenario
    python tools/demo.py --no-browser --port 8080

Then open http://localhost:8000. Ctrl+C stops everything.

Uses an existing broker on localhost:1883 if one is running (e.g. `make broker`),
otherwise starts tools/sim_broker.py. Works on Linux, macOS and Windows; run it with the
project venv's Python (`make demo` does that for you).

Simulation data lives in data/sim/ and is wiped on each start (pass --keep to keep it),
so it never mixes with data from real hardware in data/secureedge.db.
"""
from __future__ import annotations

import argparse
import os
import shutil
import socket
import subprocess
import sys
import time
import urllib.request
import webbrowser
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PY = sys.executable
DEMO_KEYS = "T1:sim-demo-key-T1-0123456789abcdef,T2:sim-demo-key-T2-0123456789abcdef"


def port_open(host: str, port: int) -> bool:
    with socket.socket() as s:
        s.settimeout(0.3)
        return s.connect_ex((host, port)) == 0


def wait_http(url: str, timeout: float = 30) -> bool:
    end = time.time() + timeout
    while time.time() < end:
        try:
            with urllib.request.urlopen(url, timeout=1):
                return True
        except OSError:
            time.sleep(0.4)
    return False


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--scenario", default="demo")
    ap.add_argument("--port", type=int, default=8000, help="dashboard port")
    ap.add_argument("--mqtt-port", type=int, default=1883)
    ap.add_argument("--no-browser", action="store_true")
    ap.add_argument("--keep", action="store_true", help="keep data/sim from the previous run")
    ap.add_argument("--unsigned", action="store_true", help="tags send unsigned telemetry")
    args, sim_extra = ap.parse_known_args()

    data = ROOT / "data" / "sim"
    if data.exists() and not args.keep:
        shutil.rmtree(data)
    (data / "logs").mkdir(parents=True, exist_ok=True)

    env = {**os.environ,
           "SE_ROOT": str(ROOT), "MQTT_HOST": "127.0.0.1", "MQTT_PORT": str(args.mqtt_port),
           "MQTT_USER": "", "MQTT_PASSWORD": "",
           "DB_URL": f"sqlite:///{(data / 'secureedge.db').as_posix()}",
           "COWRIE_LOG": str(data / "logs" / "cowrie.json"),
           "SURICATA_LOG": str(data / "logs" / "eve.json"),
           "MOSQUITTO_LOG": str(data / "logs" / "mosquitto.log"),
           "ACTIVE_RESPONSE": "0", "PYTHONUNBUFFERED": "1"}
    if args.unsigned:
        env["TAG_KEYS"] = ""
    else:
        env["TAG_KEYS"] = os.environ.get("TAG_KEYS") or DEMO_KEYS   # backend and tags share these

    procs: list[subprocess.Popen] = []

    def start(name: str, cmd: list[str], cwd: Path = ROOT) -> subprocess.Popen:
        print(f"==> starting {name}", flush=True)
        p = subprocess.Popen(cmd, cwd=cwd, env=env)
        procs.append(p)
        return p

    try:
        if port_open("127.0.0.1", args.mqtt_port):
            print(f"==> using the MQTT broker already running on port {args.mqtt_port}")
        else:
            start("MQTT broker", [PY, str(ROOT / "tools" / "sim_broker.py"), "--port", str(args.mqtt_port)])
            for _ in range(50):
                if port_open("127.0.0.1", args.mqtt_port):
                    break
                time.sleep(0.2)
            else:
                raise SystemExit("broker did not start; is amqtt installed? "
                                 "(pip install -r backend/requirements-dev.txt)")

        if port_open("127.0.0.1", args.port):
            raise SystemExit(f"port {args.port} is busy (another backend running?). Use --port 8080")
        start("backend", [PY, "-m", "uvicorn", "app.main:app", "--host", "127.0.0.1", "--port", str(args.port),
                          "--log-level", "warning",
                          # aiomqtt needs add_reader(), which Windows' default Proactor loop lacks
                          *(["--loop", "asyncio:SelectorEventLoop"] if sys.platform == "win32" else [])],
              cwd=ROOT / "backend")
        url = f"http://localhost:{args.port}"
        if not wait_http(url + "/api/site"):
            raise SystemExit("backend did not come up; see the error above")
        time.sleep(1.0)   # let the backend subscribe before the first message

        start("simulator", [PY, str(ROOT / "tools" / "simulate.py"), "--scenario", args.scenario,
                            "--port", str(args.mqtt_port), "--host", "127.0.0.1", *sim_extra])
        print(f"\n    Dashboard: {url}    (Ctrl+C to stop)\n", flush=True)
        if not args.no_browser:
            webbrowser.open(url)

        while all(p.poll() is None for p in procs):
            time.sleep(0.5)
        bad = [p for p in procs if p.poll() not in (None, 0)]
        if bad:
            print("a component exited with an error; stopping", flush=True)
    except KeyboardInterrupt:
        print("\nstopping...", flush=True)
    finally:
        for p in reversed(procs):
            if p.poll() is None:
                p.terminate()
        for p in procs:
            try:
                p.wait(5)
            except subprocess.TimeoutExpired:
                p.kill()


if __name__ == "__main__":
    main()
