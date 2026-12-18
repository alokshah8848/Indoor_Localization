#!/usr/bin/env bash
# Creates infra/mosquitto/passwd with one user per device (username = device ID).
# Passwords are written to data/mqtt_credentials.txt so you can paste them into firmware secrets.h.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p data
DEVICES=${DEVICES:-"backend sim A1 A2 A3 A4 A5 A6 T1 T2 C1 C2 CT1 D1 D2 W1"}
CRED=data/mqtt_credentials.txt
: > "$CRED"; : > infra/mosquitto/passwd
for d in $DEVICES; do
  pw=$(head -c 18 /dev/urandom | base64 | tr -dc 'A-Za-z0-9' | head -c 20)
  echo "$d:$pw" >> "$CRED"
  echo "$d:$pw" >> infra/mosquitto/passwd
done
# Hash in place with the broker's own tool (no local mosquitto install needed).
docker run --rm -v "$PWD/infra/mosquitto:/m" eclipse-mosquitto:2.1.4 mosquitto_passwd -U /m/passwd
chmod 600 "$CRED"; chmod 644 infra/mosquitto/passwd
BACKEND_PW=$(grep '^backend:' "$CRED" | cut -d: -f2)
[[ -f .env ]] && sed -i "s/^MQTT_PASSWORD=.*/MQTT_PASSWORD=$BACKEND_PW/" .env
echo "Wrote infra/mosquitto/passwd and $CRED (keep it private)."
