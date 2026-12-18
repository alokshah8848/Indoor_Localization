#!/usr/bin/env bash
# Manual active response: sudo ./scripts/block_ip.sh 10.42.0.66 [10m]
set -euo pipefail
nft add element inet secureedge blocklist "{ $1 timeout ${2:-10m} }"
nft list set inet secureedge blocklist
