#!/usr/bin/env bash
# flash-doom.sh — flash the deck firmware AND the Doom WAD.
#
# The WAD does not fit in the app partition, so it lives in its own 'wad'
# partition (5 MB, type 0x42 / subtype 0x06). See huge_app.csv for the layout.
#
#   ./tools/flash-doom.sh /dev/cu.usbmodemNNN
#
# The WAD is not distributed with the firmware: point WAD at a local copy of
# the shareware DOOM1.WAD. It is freely available from id Software's own
# distribution channels; the commercial IWADs are not, and are not id
# Software's to redistribute.
set -euo pipefail

PORT="${1:-/dev/cu.usbmodem1401}"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WAD="${WAD:-$ROOT/tools/doom1.wad}"

# The 'wad' partition: offset 0xAF0000, size 0x500000 (see huge_app.csv).
WAD_OFFSET=0xAF0000

if [ ! -f "$WAD" ]; then
  echo "flash-doom: WAD not found: $WAD" >&2
  echo "  set WAD=/path/to/doom1.wad" >&2
  exit 1
fi

SIZE=$(wc -c < "$WAD" | tr -d ' ')
if [ "$SIZE" -gt $((0x500000)) ]; then
  echo "flash-doom: WAD is $SIZE bytes, the partition holds $((0x500000))" >&2
  exit 1
fi

echo "flash-doom: flashing firmware + WAD ($SIZE bytes) to $PORT"
cd "$ROOT"
pio run -e rlcd-deck -t upload --upload-port "$PORT"

# The partition table has to be in place before the WAD lands at its offset,
# so it goes in first if the board is new.
pio run -e rlcd-deck -t uploadfs --upload-port "$PORT" || true

esptool.py --chip esp32s3 --port "$PORT" --baud 460800 write_flash "$WAD_OFFSET" "$WAD"

echo "flash-doom: done"
