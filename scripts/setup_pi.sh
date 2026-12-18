#!/usr/bin/env bash
# One-time setup of the Raspberry Pi 5 edge server (Raspberry Pi OS Lite 64-bit, Trixie).
# Run from the repo root on the Pi:  sudo ./scripts/setup_pi.sh
# Idempotent: safe to re-run. Read each step before running it on a machine you care about.
set -euo pipefail
cd "$(dirname "$0")/.."
REPO=$PWD
IOT_IFACE=${IOT_IFACE:-wlan1}
[[ $EUID -eq 0 ]] || { echo "run with sudo"; exit 1; }
USER_NAME=${SUDO_USER:-pi}

echo "==> 1/7 System packages"
apt-get update
apt-get install -y git curl ca-certificates python3-venv python3-pip \
  hostapd dnsmasq nftables tcpdump mosquitto-clients nmap iw jq

echo "==> 2/7 Docker Engine + Compose plugin"
if ! command -v docker >/dev/null; then
  curl -fsSL https://get.docker.com | sh
fi
usermod -aG docker "$USER_NAME"

echo "==> 3/7 Move the Pi's real SSH to port 2200 (Cowrie takes 22 on the IoT network)"
mkdir -p /etc/ssh/sshd_config.d
echo "Port 2200" > /etc/ssh/sshd_config.d/10-secureedge.conf
systemctl restart ssh || systemctl restart sshd || true
echo "    From now on: ssh -p 2200 $USER_NAME@<pi-ip>"

echo "==> 4/7 IoT access point on $IOT_IFACE (10.42.0.1/24)"
if ip link show "$IOT_IFACE" >/dev/null 2>&1; then
  nmcli dev set "$IOT_IFACE" managed no 2>/dev/null || true
  cat > /etc/systemd/network/10-secureedge-iot.network <<NET
[Match]
Name=$IOT_IFACE
[Network]
Address=10.42.0.1/24
NET
  systemctl enable --now systemd-networkd
  install -m 600 infra/hostapd/hostapd.conf /etc/hostapd/hostapd.conf
  sed -i "s/^interface=.*/interface=$IOT_IFACE/" /etc/hostapd/hostapd.conf
  install -m 644 infra/hostapd/dnsmasq.conf /etc/dnsmasq.d/secureedge.conf
  sed -i "s/^interface=.*/interface=$IOT_IFACE/" /etc/dnsmasq.d/secureedge.conf
  systemctl unmask hostapd
  systemctl enable --now hostapd dnsmasq
  echo "    EDIT /etc/hostapd/hostapd.conf to set wpa_passphrase, then: sudo systemctl restart hostapd"
else
  echo "    $IOT_IFACE not found. Plug in the USB Wi-Fi adapter and re-run (or set IOT_IFACE=wlan0)."
fi

echo "==> 5/7 Firewall: isolate IoT network, create active-response blocklist"
install -m 644 infra/nftables/secureedge.nft /etc/nftables.d/secureedge.nft 2>/dev/null || {
  mkdir -p /etc/nftables.d && install -m 644 infra/nftables/secureedge.nft /etc/nftables.d/secureedge.nft; }
grep -q nftables.d /etc/nftables.conf || echo 'include "/etc/nftables.d/*.nft"' >> /etc/nftables.conf
systemctl enable --now nftables
nft -f /etc/nftables.d/secureedge.nft

echo "==> 6/7 Data folders, secrets, MQTT users"
mkdir -p data/logs/{cowrie,suricata,mosquitto}
chmod -R 777 data/logs          # containers run as different UIDs
[[ -f .env ]] || { cp .env.example .env; echo "    created .env: edit passwords and TAG_KEYS"; }
sudo -u "$USER_NAME" ./scripts/gen_mqtt_users.sh || true
sudo -u "$USER_NAME" ./scripts/fetch_vendor.sh || echo "    (no internet? copy backend/app/static/vendor from your laptop)"

echo "==> 7/7 Pull images"
docker compose pull mosquitto cowrie || true
docker compose --profile ids pull suricata || true

cat <<DONE

Done. Next:
  1. Edit .env and /etc/hostapd/hostapd.conf
  2. docker compose up -d --build
  3. docker compose --profile ids run --rm suricata suricata-update && docker compose --profile ids up -d
  4. Dashboard: http://10.42.0.1:8000  (or http://<pi-lan-ip>:8000)
Log out and back in so the docker group applies to $USER_NAME.
DONE
