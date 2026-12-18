#!/usr/bin/env bash
# Laptop dev environment (Linux, macOS or WSL2): Python venv, PlatformIO, ESP-IDF hint.
set -euo pipefail
cd "$(dirname "$0")/.."

echo "==> Python venv (.venv) with backend + ML tooling"
python3 -m venv .venv
. .venv/bin/activate
pip install --upgrade pip
pip install -r backend/requirements-dev.txt

echo "==> PlatformIO Core (also install the 'PlatformIO IDE' extension in VS Code)"
pip install -U platformio
pio --version

echo "==> Dashboard libraries"
./scripts/fetch_vendor.sh

echo "==> Tests"
(cd backend && python -m pytest -q)

cat <<'NEXT'

Done. Next steps:
  * Run the whole system without hardware:   make demo   (no Docker needed) -> http://localhost:8000
  * Build firmware:                   cd firmware && pio run -e anchor
  * CSI node (ESP-IDF v6.0+): install with Espressif's EIM installer or the VS Code
    "ESP-IDF" extension, then:  cd firmware/csi_node && idf.py set-target esp32s3 && idf.py build
NEXT
