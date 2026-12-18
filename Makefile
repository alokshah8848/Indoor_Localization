# Common tasks. Run on your laptop unless noted.
.PHONY: setup test lint demo demo-scenario sim-broker broker dev sim sim-intruder sim-geofence sim-sos sim-spoof \
	sim-network sim-wireless up down logs fw-anchor fw-tag fw-decoy fw-wids csi

setup:            ## laptop: venv, PlatformIO, tests
	./scripts/setup_dev.sh

test:
	cd backend && ../.venv/bin/python -m pytest -q

lint:
	.venv/bin/ruff check --config backend/pyproject.toml backend tools

# ---- No hardware: everything simulated on your laptop (Windows: see README for the python commands) ----
demo:             ## ONE COMMAND: broker + backend + scripted story -> http://localhost:8000
	.venv/bin/python tools/demo.py
demo-scenario:    ## make demo-scenario S=intruder   (walk|intruder|geofence|sos|spoof|network|wireless)
	.venv/bin/python tools/demo.py --scenario $(S)

sim-broker:       ## pure-Python MQTT broker on :1883, no Docker needed
	.venv/bin/python tools/sim_broker.py
broker:           ## or: real Mosquitto in Docker (anonymous, port 1883)
	docker run --rm -d --name se-dev-broker -p 1883:1883 eclipse-mosquitto:2.1.4 mosquitto -c /mosquitto-no-auth.conf

dev:              ## backend with auto-reload against the local broker -> http://localhost:8000
	cd backend && SE_ROOT=.. MQTT_USER= COWRIE_LOG=../data/logs/cowrie/cowrie.json \
	  SURICATA_LOG=../data/logs/suricata/eve.json MOSQUITTO_LOG=../data/logs/mosquitto/mosquitto.log \
	  ../.venv/bin/uvicorn app.main:app --reload --port 8000

sim:              ## simulator only (needs a broker + backend already running): tags + CSI nodes
	.venv/bin/python tools/simulate.py
sim-intruder:
	.venv/bin/python tools/simulate.py --scenario intruder
sim-geofence:
	.venv/bin/python tools/simulate.py --scenario geofence
sim-sos:
	.venv/bin/python tools/simulate.py --scenario sos
sim-spoof:
	.venv/bin/python tools/simulate.py --scenario spoof
sim-network:
	.venv/bin/python tools/simulate.py --scenario network
sim-wireless:
	.venv/bin/python tools/simulate.py --scenario wireless

up:               ## Pi: start the full stack
	docker compose up -d --build
down:
	docker compose --profile ids down
logs:
	docker compose logs -f --tail=50

fw-anchor:        ## make fw-anchor ID=A2 PORT=/dev/ttyUSB0
	cd firmware && PLATFORMIO_BUILD_FLAGS='-DDEVICE_ID=\"$(ID)\"' pio run -e anchor -t upload --upload-port $(PORT)
fw-tag:
	cd firmware && PLATFORMIO_BUILD_FLAGS='-DDEVICE_ID=\"$(ID)\"' pio run -e tag -t upload --upload-port $(PORT)
fw-decoy:
	cd firmware && PLATFORMIO_BUILD_FLAGS='-DDEVICE_ID=\"$(ID)\"' pio run -e decoy -t upload --upload-port $(PORT)
fw-wids:
	cd firmware && pio run -e wids -t upload --upload-port $(PORT)
csi:              ## needs ESP-IDF v6 in your shell (. $$IDF_PATH/export.sh)
	cd firmware/csi_node && idf.py set-target esp32s3 build
