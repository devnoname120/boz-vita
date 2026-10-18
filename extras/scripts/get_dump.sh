#!/usr/bin/env bash
set -euo pipefail

host=${1:?usage: get_dump.sh <vita-ip>}
listing=$(curl -q --silent --show-error "ftp://${host}:1337/ux0:/data/")
dump=$(printf '%s\n' "$listing" | awk '/psp2core/ {name=$NF} END {print name}')
test -n "$dump"
curl -q --fail --show-error "ftp://${host}:1337/ux0:/data/${dump}" --output coredump
