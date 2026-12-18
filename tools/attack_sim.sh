#!/usr/bin/env bash
# Controlled, LABELLED attack runs for the evaluation dataset (roadmap phase 4).
# ONLY run inside the isolated SecureEdge-IoT network against your own devices.
#   ./tools/attack_sim.sh scan|bruteforce|honeytoken|mqtt_flood|mqtt_spoof|decoy|normal  [target]
# Every run appends start/end time + label to ml/data/attack_runs.csv so
# ml/train_risk.py can label events by time window.
set -euo pipefail
cd "$(dirname "$0")/.."
KIND=${1:?kind}; T=${2:-10.42.0.1}; DECOY=${DECOY_IP:-10.42.0.41}
LOG=ml/data/attack_runs.csv; mkdir -p ml/data
[[ -f $LOG ]] || echo "start,end,label,kind,target" > "$LOG"
ME=$(hostname -I | awk '{print $1}')
case "$ME" in 10.42.0.*) ;; *) echo "Refusing: this machine ($ME) is not on the isolated 10.42.0.0/24 network"; exit 1;; esac
start=$(date +%s)
case "$KIND" in
  normal)      label=normal;     for i in $(seq 30); do mosquitto_pub -h "$T" -u sim -P "${SIM_PASSWORD:?}" -t secureedge/decoy/D1/telemetry -m '{"ok":1}'; sleep 2; done ;;
  scan)        label=suspicious; nmap -sS -T4 -p 1-1024 "$T" ;;
  decoy)       label=suspicious; curl -s "http://$DECOY/" >/dev/null; curl -s "http://$DECOY/config" >/dev/null ;;
  bruteforce)  label=high;       hydra -l root -P tools/wordlist_small.txt -t 4 -f "ssh://$T" || true ;;
  honeytoken)  label=high;       sshpass -p 'Gr33nV4lve!' ssh -o StrictHostKeyChecking=no svc_backup@"$T" 'uname -a; cat /etc/passwd' || true ;;
  mqtt_flood)  label=high;       for i in $(seq 300); do mosquitto_pub -h "$T" -u T1 -P wrong -t x -m x 2>/dev/null & done; wait ;;
  mqtt_spoof)  label=high;       mosquitto_pub -h "$T" -u "${SPOOF_USER:-sim}" -P "${SIM_PASSWORD:?}" -t secureedge/tag/T1/rssi -m '{"seq":1,"readings":[{"a":"A5","r":-40},{"a":"A6","r":-42},{"a":"A2","r":-85}],"sig":"00"}' ;;
  *) echo "unknown kind"; exit 1 ;;
esac
echo "$start,$(date +%s),$label,$KIND,$T" >> "$LOG"
echo "logged $KIND as $label"
