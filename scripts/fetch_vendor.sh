#!/usr/bin/env bash
# Downloads dashboard JS/CSS once so the dashboard works on the offline IoT network.
set -euo pipefail
cd "$(dirname "$0")/../backend/app/static"
mkdir -p vendor && cd vendor
get() { curl -fsSL "$1" -o "$2" && echo "  $2"; }
get https://cdn.jsdelivr.net/npm/leaflet@1.9.4/dist/leaflet.js leaflet.js
get https://cdn.jsdelivr.net/npm/leaflet@1.9.4/dist/leaflet.css leaflet.css
get https://cdn.jsdelivr.net/npm/chart.js@4.6.2/dist/chart.umd.min.js chart.umd.min.js
get https://cdn.jsdelivr.net/npm/htmx.org@2.0.11/dist/htmx.min.js htmx.min.js
