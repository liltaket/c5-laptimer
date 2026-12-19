#!/bin/sh
# Send a firmware image to a board over Ethernet.
#   ./eth-upload.sh <board address> [firmware.bin]
# The board must already run this firmware or the board test firmware
# (flashed once over USB).
set -e
[ -n "$1" ] || { echo "usage: $0 <board address> [firmware.bin]" >&2; exit 2; }
bin=${2:-"$(dirname "$0")/.pio/build/c5laptimer/firmware.bin"}
[ -f "$bin" ] || { echo "no $bin: build first with pio run" >&2; exit 1; }
curl --fail-with-body --show-error --silent --max-time 120 \
    -H 'Content-Type: application/octet-stream' --data-binary @"$bin" "http://$1/update"
