#!/usr/bin/env bash
# Self-signed CA + broker certificate for MQTT over TLS (phase 5).
# The CA certificate (ca.crt) goes into the firmware as MQTT_CA_CERT.
set -euo pipefail
cd "$(dirname "$0")/../infra/mosquitto/certs"
CN=${1:-10.42.0.1}
openssl req -x509 -newkey rsa:2048 -nodes -days 825 -keyout ca.key -out ca.crt -subj "/CN=SecureEdge CA"
openssl req -newkey rsa:2048 -nodes -keyout server.key -out server.csr -subj "/CN=$CN"
printf "subjectAltName=IP:%s,DNS:secureedge.local\n" "$CN" > san.ext
openssl x509 -req -in server.csr -CA ca.crt -CAkey ca.key -CAcreateserial -days 825 -out server.crt -extfile san.ext
rm -f server.csr san.ext
chmod 644 server.key   # mosquitto container user must read it; folder stays out of git
echo "Created ca.crt, server.crt, server.key in infra/mosquitto/certs"
